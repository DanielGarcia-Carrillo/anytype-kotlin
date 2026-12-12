// sigsys_emulation.c: see sigsys_emulation.h and signal_handler.c.
#if defined(__x86_64__)
#define _GNU_SOURCE
#include "sigsys_emulation.h"

#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

// Runs a system call and returns the raw kernel result: the value, or -errno.
static long raw_syscall(long nr, long a, long b, long c, long d, long e, long f) {
    long ret = syscall(nr, a, b, c, d, e, f);
    return ret == -1 ? -errno : ret;
}

// utimes and futimesat take microseconds; utimensat takes nanoseconds. NULL means "now".
static long utimes_at(long dirfd, long path, long times) {
    const struct timeval *tv = (const struct timeval *) times;
    struct timespec ts[2];
    if (tv == NULL) {
        return raw_syscall(__NR_utimensat, dirfd, path, 0, 0, 0, 0);
    }
    for (int i = 0; i < 2; i++) {
        if (tv[i].tv_usec < 0 || tv[i].tv_usec >= 1000000) return -EINVAL;
        ts[i].tv_sec = tv[i].tv_sec;
        ts[i].tv_nsec = tv[i].tv_usec * 1000;
    }
    return raw_syscall(__NR_utimensat, dirfd, path, (long) ts, 0, 0, 0);
}

// Emulates a blocked legacy call with its *at equivalent. Returns 0 if the call is unknown.
int sigsys_emulate(int nr, const greg_t *regs, long *result) {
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
        case __NR_utimes:
            *result = utimes_at(AT_FDCWD, a, b);
            return 1;
        case __NR_futimesat:
            *result = utimes_at(a, b, c);
            return 1;
        case __NR_epoll_create:
            // epoll_create ignores its size but still rejects one that is not positive.
            *result = (int) a <= 0 ? -EINVAL : raw_syscall(__NR_epoll_create1, 0, 0, 0, 0, 0, 0);
            return 1;
        case __NR_epoll_wait:
            *result = raw_syscall(__NR_epoll_pwait, a, b, c, regs[REG_R10], 0, 0);
            return 1;
        default:
            return 0;
    }
}
#endif
