// sigsys_emulation.h
//
// Emulation of the legacy x86_64 system calls that Android's app seccomp filter blocks.
// See signal_handler.c for why. Kept free of Android and JNI headers so that a host test
// (app/src/test/cpp) can build and run it on any x86_64 Linux machine.
#ifndef ANYTYPE_SIGSYS_EMULATION_H
#define ANYTYPE_SIGSYS_EMULATION_H

#if defined(__x86_64__)
#include <ucontext.h>

// Runs the allowed equivalent of blocked system call `nr`, whose arguments are in `regs`
// (the interrupted thread's registers), and stores the raw kernel result (value or -errno) in
// `*result`. Returns 0, leaving `*result` untouched, if `nr` has no emulation.
int sigsys_emulate(int nr, const greg_t *regs, long *result);
#endif

#endif
