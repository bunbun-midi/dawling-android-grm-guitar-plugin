/*
 * Waiting on a word of the shared memory across processes (Linux and Android: a futex that isn't
 * process-private), and making / mapping the shared memory.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 the DAWLing Phone authors
 */
#ifndef DPL_FUTEX_H
#define DPL_FUTEX_H

#include <errno.h>
#include <linux/futex.h>
#include <stdint.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

/* wait while *addr == expected, at most timeout_ms (it may also wake for nothing: check again) */
static inline void dpl_futex_wait(uint32_t* addr, uint32_t expected, int timeout_ms) {
    struct timespec ts;
    ts.tv_sec = timeout_ms / 1000;
    ts.tv_nsec = (long)(timeout_ms % 1000) * 1000000L;
    syscall(SYS_futex, addr, FUTEX_WAIT, expected, &ts, NULL, 0);
}
static inline void dpl_futex_wake(uint32_t* addr) {
    syscall(SYS_futex, addr, FUTEX_WAKE, 0x7fffffff, NULL, NULL, 0);
}

/* the shared memory's mapping from its file descriptor (NULL: it can't be mapped) */
static inline void* dpl_map(int fd, size_t size) {
    void* p = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    return p == MAP_FAILED ? NULL : p;
}

#endif /* DPL_FUTEX_H */
