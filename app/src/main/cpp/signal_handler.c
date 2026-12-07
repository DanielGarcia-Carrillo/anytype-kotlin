// signal_handler.c
//
// Android's seccomp filter for apps sends SIGSYS for system calls that bionic does not use.
// On x86_64 those include the legacy path calls (lstat, access, unlink, mkdir, rename, ...),
// which arm64 does not have at all. The middleware's SQLite (pure Go, musl transpiled for
// linux/amd64) still makes them, so on an x86_64 device or emulator opening a database
// failed: lstat "returned" its own syscall number and SQLite reported SQLITE_CANTOPEN.
//
// The handler emulates each blocked legacy call with its *at equivalent, which the filter
// allows, and writes the real result into the interrupted thread's registers. A call it does
// not know fails with ENOSYS instead of returning a bogus value.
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
