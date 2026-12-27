/* The guest window on the console (adapted from UT3-PS5/host/ps5_window.c, the I76/GNM approach): the 4 GiB window is
 * a reserved virtual range, and the parts the game commits are backed by direct memory in 64 KiB units mapped over it
 * (a title's anonymous mappings are charged to a small flexible budget). Backing stays mapped for the life of the
 * process; decommit zeroes. Guest page protections are not enforced: only never-committed addresses fault. */
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ps5platform/shm.h>
#include "guestmem.h"

#define CHUNK 0x10000u
#define SPAN 0x100000000ull
#define MAX_RUN (64u * 1024 * 1024)

static uint8_t *base;
static uint8_t mapped[SPAN / CHUNK];
static uint64_t backed;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

extern int sceKernelReserveVirtualRange(void **addr, size_t len, int flags, size_t alignment);
extern int sceKernelMunmap(void *addr, size_t len);

uint8_t *ps5_guest_reserve(void)
{
    static const uint64_t hints[] = {0x1000000000ull, 0x1800000000ull, 0x2400000000ull, 0x3000000000ull, 0x4000000000ull};
    for (unsigned h = 0; h < sizeof hints / sizeof *hints; ++h) {
        void *at = (void *)(uintptr_t)hints[h];
        int rc = sceKernelReserveVirtualRange(&at, SPAN, 0, CHUNK);
        fprintf(stderr, "[mem] reserve 4 GiB at %llx: 0x%x -> %p\n", (unsigned long long)hints[h], (unsigned)rc, rc ? NULL : at);
        if (!rc && at == (void *)(uintptr_t)hints[h]) return base = at;
        if (!rc) sceKernelMunmap(at, SPAN);
    }
    return NULL;
}

int ps5_guest_commit(uint32_t addr, uint64_t len)
{
    if (!len) return 0;
    uint64_t c = addr / CHUNK, last = ((uint64_t)addr + len + CHUNK - 1) / CHUNK;
    if (last > SPAN / CHUNK) last = SPAN / CHUNK;
    pthread_mutex_lock(&lock);
    while (c < last) {
        if (mapped[c]) { ++c; continue; }
        uint64_t e = c;
        while (e < last && !mapped[e] && (e - c) * CHUNK < MAX_RUN) ++e;
        uint8_t *at = base + c * CHUNK;
        size_t n = (size_t)(e - c) * CHUNK;
        struct ps5_shm shm;
        void *view = NULL;
        int rc = ps5_shm_create(n, &shm);
        if (!rc) {
            rc = ps5_shm_map(&shm, 0, n, at, PS5_SHM_READ | PS5_SHM_WRITE, PS5_SHM_FIXED, &view);
            if (!rc && view != (void *)at) rc = PS5_SHM_NO_PLACE;
        }
        if (rc) {
            fprintf(stderr, "[mem] commit %08llx+%zx failed: 0x%x (%llu MiB backed)\n", (unsigned long long)(c * CHUNK), n,
                    (unsigned)rc, (unsigned long long)(backed >> 20));
            pthread_mutex_unlock(&lock);
            return -1;
        }
        memset(at, 0, n);   /* direct memory is handed out as it was released */
        for (uint64_t k = c; k < e; ++k) mapped[k] = 1;
        backed += n;
        c = e;
    }
    pthread_mutex_unlock(&lock);
    return 0;
}

/* Zeroes the backed parts of the range; unbacked chunks are zero when backed later. */
void ps5_guest_zero(uint32_t addr, uint64_t len)
{
    uint64_t p = addr, end = (uint64_t)addr + len;
    while (p < end) {
        uint64_t c = p / CHUNK, next = (c + 1) * CHUNK;
        if (next > end) next = end;
        if (mapped[c]) memset(base + p, 0, (size_t)(next - p));
        p = next;
    }
}

/* The range was mapped over by something else (a placed Vulkan mapping) and is now only reserved. */
void ps5_guest_forget(uint32_t addr, uint64_t len)
{
    pthread_mutex_lock(&lock);
    for (uint64_t c = addr / CHUNK; c < ((uint64_t)addr + len + CHUNK - 1) / CHUNK && c < SPAN / CHUNK; ++c) mapped[c] = 0;
    pthread_mutex_unlock(&lock);
}

/* A fault in the window on a chunk nothing backs: back it, say so (the first times), and let the access run again. */
int ps5_guest_fault(uint32_t addr)
{
    static unsigned count;
    if (addr < CHUNK || mapped[addr / CHUNK] || ps5_guest_commit(addr & ~(CHUNK - 1), CHUNK)) return 0;
    if (++count <= 64) fprintf(stderr, "[mem] backed on first use: x86 %08x\n", addr);
    return 1;
}

unsigned ps5_guest_backed_mib(void) { return (unsigned)(backed >> 20); }
