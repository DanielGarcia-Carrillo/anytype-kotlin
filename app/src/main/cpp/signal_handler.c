// signal_handler.c
//
// SIGSYS handler: makes the middleware's file system calls work on x86_64 devices and emulators.
//
// What goes wrong without it
//   Since Android 8, every app process runs under a seccomp filter that allows only the system
//   calls bionic (Android's libc) needs. Any other call does not run: the kernel sends SIGSYS
//   to the thread instead. bionic only uses the "*at" calls (openat, newfstatat, unlinkat, ...),
//   so on x86_64 the filter blocks the older path calls that x86_64 Linux still offers:
//   lstat, access, unlink, rmdir, mkdir, rename, link, symlink, chmod, chown, lchown, creat,
//   pipe, dup2, poll, epoll_create and epoll_wait. (open, stat and readlink stay allowed.)
//
//   The middleware (anytype-heart) uses a pure-Go SQLite: modernc.org/sqlite, which is SQLite
//   and the musl libc translated to Go. musl calls the old syscalls wherever the CPU has them,
//   so on x86_64 SQLite's lstat, access and unlink hit the filter. Before, this handler only
//   swallowed the signal. The skipped call then "returned" whatever was in RAX, which is its
//   own syscall number (lstat = 6), so SQLite read it as a failure. Opening the object store
//   failed with SQLITE_CANTOPEN and sign-up ended with "Account was created but failed to
//   start the node".
//
// Why arm64 is fine
//   The arm64 Linux ABI was designed without the old calls: it only has the "*at" versions.
//   musl therefore already uses newfstatat, faccessat, unlinkat, ... on arm64, nothing is
//   blocked, and this handler never runs. Phones and Apple Silicon emulators are arm64; x86_64
//   means the emulator on Intel/AMD machines (and CI) and x86_64 Chromebooks.
//
// What the handler does
//   For each blocked call, it runs the "*at" call with the same meaning (for example
//   lstat(path, buf) == newfstatat(AT_FDCWD, path, buf, AT_SYMLINK_NOFOLLOW)) and writes the
//   result into the interrupted thread's RAX. When the handler returns, the thread continues
//   after its syscall instruction and sees a normal result. A blocked call that has no
//   emulation fails with ENOSYS (and is logged), instead of returning a bogus value.
//
// How stable this is
//   The pieces are stable kernel and platform ABI: seccomp's SIGSYS delivery (the syscall is
//   skipped and its result comes from the restored RAX) is documented in seccomp(2) and is how
//   sandboxes such as Chromium's emulate calls; the "*at" calls have identical semantics; the
//   app filter has only ever been widened since Android 8. If Android allows a call later, or
//   modernc switches to the "*at" calls (the real fix, upstream), the handler just stops being
//   called. If modernc starts using another blocked call, it fails with ENOSYS and logs
//   "has no emulation" under the SignalHandler tag: add a case below. One thing could break
//   it: a library that later installs its own SIGSYS handler without forwarding to this one.
//   Today the process gets one more SIGSYS handler after this one, and SIGSYS still reaches
//   this handler (checked with strace on an API 34 x86_64 emulator).
#include <jni.h>
#include <signal.h>
#include <android/log.h>

#if defined(__x86_64__)
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stddef.h>
#include <sys/syscall.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>
#endif

#define LOG_TAG "SignalHandler"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)

#if defined(__x86_64__)

// Runs a system call and returns the raw kernel result: the value, or -errno.
static long raw_syscall(long nr, long a, long b, long c, long d, long e, long f) {
    long ret = syscall(nr, a, b, c, d, e, f);
    return ret == -1 ? -errno : ret;
}

// Emulates a blocked legacy call with its *at equivalent. Returns 0 if the call is unknown.
static int emulate_syscall(int nr, const greg_t *regs, long *result) {
    long a = regs[REG_RDI], b = regs[REG_RSI], c = regs[REG_RDX];
    switch (nr) {
        case __NR_lstat:
            *result = raw_syscall(__NR_newfstatat, AT_FDCWD, a, b, AT_SYMLINK_NOFOLLOW, 0, 0);
            return 1;
        case __NR_access:
            *result = raw_syscall(__NR_faccessat, AT_FDCWD, a, b, 0, 0, 0);
            return 1;
        case __NR_unlink:
            *result = raw_syscall(__NR_unlinkat, AT_FDCWD, a, 0, 0, 0, 0);
            return 1;
        case __NR_rmdir:
            *result = raw_syscall(__NR_unlinkat, AT_FDCWD, a, AT_REMOVEDIR, 0, 0, 0);
            return 1;
        case __NR_mkdir:
            *result = raw_syscall(__NR_mkdirat, AT_FDCWD, a, b, 0, 0, 0);
            return 1;
        case __NR_rename:
            *result = raw_syscall(__NR_renameat, AT_FDCWD, a, AT_FDCWD, b, 0, 0);
            return 1;
        case __NR_link:
            *result = raw_syscall(__NR_linkat, AT_FDCWD, a, AT_FDCWD, b, 0, 0);
            return 1;
        case __NR_symlink:
            *result = raw_syscall(__NR_symlinkat, a, AT_FDCWD, b, 0, 0, 0);
            return 1;
        case __NR_chmod:
            *result = raw_syscall(__NR_fchmodat, AT_FDCWD, a, b, 0, 0, 0);
            return 1;
        case __NR_chown:
            *result = raw_syscall(__NR_fchownat, AT_FDCWD, a, b, c, 0, 0);
            return 1;
        case __NR_lchown:
            *result = raw_syscall(__NR_fchownat, AT_FDCWD, a, b, c, AT_SYMLINK_NOFOLLOW, 0);
            return 1;
        case __NR_creat:
            *result = raw_syscall(__NR_openat, AT_FDCWD, a, O_CREAT | O_WRONLY | O_TRUNC, b, 0, 0);
            return 1;
        case __NR_pipe:
            *result = raw_syscall(__NR_pipe2, a, 0, 0, 0, 0, 0);
            return 1;
        case __NR_dup2:
            if (a == b) {
                // dup3 rejects equal descriptors; dup2 returns the descriptor if it is open.
                long flags = raw_syscall(__NR_fcntl, a, F_GETFD, 0, 0, 0, 0);
                *result = flags < 0 ? flags : b;
            } else {
                *result = raw_syscall(__NR_dup3, a, b, 0, 0, 0, 0);
            }
            return 1;
        case __NR_poll: {
            struct timespec timeout;
            struct timespec *timeout_ptr = NULL;
            if ((int) c >= 0) {
                timeout.tv_sec = (int) c / 1000;
                timeout.tv_nsec = ((int) c % 1000) * 1000000L;
                timeout_ptr = &timeout;
            }
            *result = raw_syscall(__NR_ppoll, a, b, (long) timeout_ptr, 0, 0, 0);
            return 1;
        }
        case __NR_epoll_create:
            *result = raw_syscall(__NR_epoll_create1, 0, 0, 0, 0, 0, 0);
            return 1;
        case __NR_epoll_wait:
            *result = raw_syscall(__NR_epoll_pwait, a, b, c, regs[REG_R10], 0, 0);
            return 1;
        default:
            return 0;
    }
}

void sigsys_handler(int signum, siginfo_t *info, void *context) {
    ucontext_t *uc = (ucontext_t *) context;
    int saved_errno = errno;
    long result;
    if (!emulate_syscall(info->si_syscall, uc->uc_mcontext.gregs, &result)) {
        LOGI("SIGSYS: system call %d is blocked and has no emulation, failing it with ENOSYS",
             info->si_syscall);
        result = -ENOSYS;
    }
    uc->uc_mcontext.gregs[REG_RAX] = result;
    errno = saved_errno;
}

#else

void sigsys_handler(int signum, siginfo_t *info, void *context) {
    LOGI("SIGSYS signal received and ignored.");
    // Ignore the signal to prevent the app from crashing
}

#endif

void setup_sigsys_handler() {
    struct sigaction sa;
    sa.sa_flags = SA_SIGINFO;
    sa.sa_sigaction = sigsys_handler;
    sigemptyset(&sa.sa_mask);
    if (sigaction(SIGSYS, &sa, NULL) == -1) {
        LOGI("Failed to set up SIGSYS handler");
    } else {
        LOGI("SIGSYS handler set up successfully");
    }
}

// Correctly named JNI function
JNIEXPORT void JNICALL
Java_com_anytypeio_anytype_app_AndroidApplication_00024SignalHandler_initSignalHandlerNative(JNIEnv *env, jobject thiz) {
    LOGI("Native signal handler method called - library loaded successfully");
    setup_sigsys_handler();
}
