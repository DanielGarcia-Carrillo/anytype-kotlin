// Host test for app/src/main/cpp/sigsys_emulation.c.
//
// Runs on any x86_64 Linux machine, no Android needed: it installs a seccomp filter that traps
// the same legacy system calls Android's app filter blocks on x86_64 (SECCOMP_RET_TRAP, so the
// kernel skips the call and sends SIGSYS), installs a SIGSYS handler that does what the app's
// does, then makes each legacy call raw and checks the result. Every check also asserts that
// the call really trapped, so a test can't pass because the host simply ran the real syscall.
//
// Build and run: app/src/test/cpp/run.sh
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <poll.h>
#include <signal.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <ucontext.h>
#include <unistd.h>

#include "../../main/cpp/sigsys_emulation.h"

// Blocked for apps on x86_64 (bionic SYSCALLS.TXT + SECCOMP_*_APP.TXT): the calls the handler
// emulates, plus alarm, which it does not, to check the ENOSYS fallback.
static const int trapped[] = {
    __NR_lstat, __NR_access, __NR_unlink, __NR_rmdir, __NR_mkdir, __NR_rename, __NR_link,
    __NR_symlink, __NR_chmod, __NR_chown, __NR_lchown, __NR_creat, __NR_utimes, __NR_futimesat,
    __NR_pipe, __NR_dup2, __NR_poll, __NR_epoll_create, __NR_epoll_wait, __NR_alarm,
};
#define TRAPPED_COUNT (sizeof(trapped) / sizeof(trapped[0]))

static volatile int traps;
static int failures;

// Same as the app's handler, minus the Android log.
static void handler(int signum, siginfo_t *info, void *context) {
    (void) signum;
    ucontext_t *uc = (ucontext_t *) context;
    int saved_errno = errno;
    long result;
    traps++;
    if (!sigsys_emulate(info->si_syscall, uc->uc_mcontext.gregs, &result)) result = -ENOSYS;
    uc->uc_mcontext.gregs[REG_RAX] = result;
    errno = saved_errno;
}

static void install_filter(void) {
    // Kills anything that is not x86_64, traps the listed calls, allows the rest.
    struct sock_filter filter[4 + 2 * TRAPPED_COUNT + 1];
    size_t n = 0;
    filter[n++] = (struct sock_filter) BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, arch));
    filter[n++] = (struct sock_filter) BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, AUDIT_ARCH_X86_64, 1, 0);
    filter[n++] = (struct sock_filter) BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS);
    filter[n++] = (struct sock_filter) BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr));
    for (size_t i = 0; i < TRAPPED_COUNT; i++) {
        filter[n++] = (struct sock_filter) BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, trapped[i], 0, 1);
        filter[n++] = (struct sock_filter) BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_TRAP);
    }
    filter[n++] = (struct sock_filter) BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW);
    struct sock_fprog prog = {.len = (unsigned short) n, .filter = filter};
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0 ||
        syscall(__NR_seccomp, SECCOMP_SET_MODE_FILTER, 0, &prog) != 0) {
        perror("install seccomp filter");
        exit(2);
    }
}

// A raw system call: the kernel's value, or -errno.
static long sys(long nr, long a, long b, long c, long d) {
    long r = syscall(nr, a, b, c, d, 0, 0);
    return r == -1 ? -errno : r;
}

#define CHECK(name, call, expect)                                                         \
    do {                                                                                  \
        int before = traps;                                                               \
        long got = (call);                                                                \
        int trapped_now = traps - before;                                                 \
        if (!(expect) || trapped_now != 1) {                                              \
            printf("FAIL %s: result %ld, trapped %d time(s)\n", name, got, trapped_now); \
            failures++;                                                                   \
        } else {                                                                          \
            printf("ok   %s\n", name);                                                    \
        }                                                                                 \
    } while (0)

static struct stat stat_of(const char *path, int flags) {
    struct stat st;
    memset(&st, 0, sizeof(st));
    fstatat(AT_FDCWD, path, &st, flags); // newfstatat: not trapped
    return st;
}

int main(void) {
    char dir[] = "/tmp/sigsys-test-XXXXXX";
    if (!mkdtemp(dir)) { perror("mkdtemp"); return 2; }
    char sub[64], file[64], sym[64], hard[64], moved[64], missing[64];
    snprintf(sub, sizeof sub, "%s/sub", dir);
    snprintf(file, sizeof file, "%s/file", dir);
    snprintf(sym, sizeof sym, "%s/sym", dir);
    snprintf(hard, sizeof hard, "%s/hard", dir);
    snprintf(moved, sizeof moved, "%s/moved", dir);
    snprintf(missing, sizeof missing, "%s/missing", dir);

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_flags = SA_SIGINFO;
    sa.sa_sigaction = handler;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGSYS, &sa, NULL);
    install_filter();

    long r;
    struct stat st;

    CHECK("mkdir", r = sys(__NR_mkdir, (long) sub, 0700, 0, 0), r == 0 && S_ISDIR(stat_of(sub, 0).st_mode));
    CHECK("mkdir existing", r = sys(__NR_mkdir, (long) sub, 0700, 0, 0), r == -EEXIST);
    CHECK("access", r = sys(__NR_access, (long) sub, F_OK, 0, 0), r == 0);
    CHECK("access missing", r = sys(__NR_access, (long) missing, F_OK, 0, 0), r == -ENOENT);
    CHECK("creat", r = sys(__NR_creat, (long) file, 0600, 0, 0), r >= 0 && close((int) r) == 0);
    CHECK("lstat", (r = sys(__NR_lstat, (long) file, (long) &st, 0, 0), r), r == 0 && S_ISREG(st.st_mode));
    CHECK("lstat missing", r = sys(__NR_lstat, (long) missing, (long) &st, 0, 0), r == -ENOENT);
    CHECK("symlink", r = sys(__NR_symlink, (long) file, (long) sym, 0, 0), r == 0);
    CHECK("lstat symlink", (r = sys(__NR_lstat, (long) sym, (long) &st, 0, 0), r), r == 0 && S_ISLNK(st.st_mode));
    CHECK("link", r = sys(__NR_link, (long) file, (long) hard, 0, 0), r == 0 && stat_of(file, 0).st_nlink == 2);
    CHECK("rename", r = sys(__NR_rename, (long) hard, (long) moved, 0, 0), r == 0 && stat_of(moved, 0).st_nlink == 2);
    CHECK("chmod", r = sys(__NR_chmod, (long) file, 0640, 0, 0), r == 0 && (stat_of(file, 0).st_mode & 0777) == 0640);
    CHECK("chown", r = sys(__NR_chown, (long) file, getuid(), getgid(), 0), r == 0);
    CHECK("lchown", r = sys(__NR_lchown, (long) sym, getuid(), getgid(), 0), r == 0);
    struct timeval tv[2] = {{1000, 5}, {2000, 7}};
    CHECK("utimes", r = sys(__NR_utimes, (long) file, (long) tv, 0, 0),
          r == 0 && stat_of(file, 0).st_mtim.tv_sec == 2000 && stat_of(file, 0).st_mtim.tv_nsec == 7000);
    CHECK("futimesat now", r = sys(__NR_futimesat, AT_FDCWD, (long) file, 0, 0), r == 0 && stat_of(file, 0).st_mtim.tv_sec > 2000);
    struct timeval bad[2] = {{0, 1000000}, {0, 0}};
    CHECK("utimes invalid", r = sys(__NR_utimes, (long) file, (long) bad, 0, 0), r == -EINVAL);
    CHECK("unlink", r = sys(__NR_unlink, (long) moved, 0, 0, 0), r == 0 && stat_of(file, 0).st_nlink == 1);
    CHECK("unlink missing", r = sys(__NR_unlink, (long) missing, 0, 0, 0), r == -ENOENT);
    CHECK("rmdir", r = sys(__NR_rmdir, (long) sub, 0, 0, 0), r == 0);
    CHECK("rmdir file", r = sys(__NR_rmdir, (long) file, 0, 0, 0), r == -ENOTDIR);

    int fds[2] = {-1, -1};
    CHECK("pipe", r = sys(__NR_pipe, (long) fds, 0, 0, 0), r == 0 && fds[0] >= 0 && fds[1] >= 0);
    struct pollfd pfd = {.fd = fds[0], .events = POLLIN};
    CHECK("poll empty pipe", r = sys(__NR_poll, (long) &pfd, 1, 0, 0), r == 0);
    if (fds[0] < 0 || write(fds[1], "x", 1) != 1) {
        // The checks below wait on the pipe without a timeout.
        printf("FAIL pipe setup: can't continue\n");
        return 1;
    }
    CHECK("poll readable pipe", r = sys(__NR_poll, (long) &pfd, 1, -1, 0), r == 1 && (pfd.revents & POLLIN));
    int target = dup(fds[1]); // a free descriptor below RLIMIT_NOFILE, for dup2 to replace
    CHECK("dup2", r = sys(__NR_dup2, fds[0], target, 0, 0), r == target && close(target) == 0);
    CHECK("dup2 same fd", r = sys(__NR_dup2, fds[0], fds[0], 0, 0), r == fds[0]);
    CHECK("dup2 bad fd", r = sys(__NR_dup2, 999, 999, 0, 0), r == -EBADF);
    int ep = -1;
    CHECK("epoll_create", r = ep = (int) sys(__NR_epoll_create, 1, 0, 0, 0), r >= 0);
    struct epoll_event ev = {.events = EPOLLIN, .data.fd = fds[0]};
    epoll_ctl(ep, EPOLL_CTL_ADD, fds[0], &ev);
    struct epoll_event out;
    CHECK("epoll_wait", r = sys(__NR_epoll_wait, ep, (long) &out, 1, 0), r == 1 && out.data.fd == fds[0]);
    CHECK("epoll_create size 0", r = sys(__NR_epoll_create, 0, 0, 0, 0), r == -EINVAL);
    CHECK("no emulation -> ENOSYS", r = sys(__NR_alarm, 0, 0, 0, 0), r == -ENOSYS);

    unlink(sym); // unlinkat: not trapped
    unlink(file);
    rmdir(dir);
    printf("%s: %d failure(s)\n", failures ? "FAILED" : "PASSED", failures);
    return failures ? 1 : 0;
}
