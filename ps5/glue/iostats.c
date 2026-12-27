/* Where the time goes: the file calls of the whole title are counted and timed (linked with --wrap), and main.c prints
 * them with the frame count every ten seconds. */
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "host.h"

enum { OPEN, STAT, DIRS, READ, WRITE, CLOSE, KINDS };
static struct { unsigned long calls, us; } now_[KINDS];
static unsigned long long clock_us(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (unsigned long long)t.tv_sec * 1000000 + t.tv_nsec / 1000; }
#define TIMED(kind, type, call) do { const unsigned long long a_ = clock_us(); type r_ = call; \
    __atomic_add_fetch(&now_[kind].calls, 1, __ATOMIC_RELAXED); __atomic_add_fetch(&now_[kind].us, clock_us() - a_, __ATOMIC_RELAXED); return r_; } while (0)

/* moves when a name appears or changes: remembered folder listings are read again for names they lack (dircache.h) */
unsigned long ps5_fs_generation;
#define CHANGED() __atomic_add_fetch(&ps5_fs_generation, 1, __ATOMIC_RELAXED)
int __real_mkdir(const char *, mode_t);
int __real_rename(const char *, const char *);
int __wrap_mkdir(const char *path, mode_t mode) { const int r = __real_mkdir(path, mode); CHANGED(); return r; }
int __wrap_rename(const char *from, const char *to) { const int r = __real_rename(from, to); CHANGED(); return r; }
/* what is open: each descriptor's path, for ps5_file_state, and the failures a missing file does not explain */
#define FDS 4096
static char fd_path[FDS][96];
static unsigned long opens_failed;
static void fd_note(int fd, const char *path)
{
    if (fd < 0 || fd >= FDS) return;
    const size_t n = strlen(path);
    snprintf(fd_path[fd], sizeof fd_path[fd], "%s", n < sizeof fd_path[fd] ? path : path + n - (sizeof fd_path[fd] - 1));
}
int __real_open(const char *, int, ...);
int __real_stat(const char *, struct stat *);
ssize_t __real_pread(int, void *, size_t, off_t);
ssize_t __real_pwrite(int, const void *, size_t, off_t);
int __real_close(int);
ssize_t __real_write(int, const void *, size_t);
int __wrap_open(const char *path, int flags, ...)
{
    int mode = 0;
    if (flags & O_CREAT) { va_list a; va_start(a, flags); mode = va_arg(a, int); va_end(a); }
    const unsigned long long a_ = clock_us();
    const int r = __real_open(path, flags, mode);
    const int err = errno;
    if (flags & O_CREAT) CHANGED();
    if (r >= 0) fd_note(r, path);
    else if (err != ENOENT && __atomic_add_fetch(&opens_failed, 1, __ATOMIC_RELAXED) <= 60)
        fprintf(stderr, "[fs] open %s flags %x failed: errno %d (%s)\n", path, flags, err, strerror(err));
    __atomic_add_fetch(&now_[OPEN].calls, 1, __ATOMIC_RELAXED); __atomic_add_fetch(&now_[OPEN].us, clock_us() - a_, __ATOMIC_RELAXED);
    errno = err;
    return r;
}
int __wrap_stat(const char *path, struct stat *st) { TIMED(STAT, int, __real_stat(path, st)); }
ssize_t __wrap_pread(int fd, void *p, size_t n, off_t at) { TIMED(READ, ssize_t, __real_pread(fd, p, n, at)); }
ssize_t __wrap_pwrite(int fd, const void *p, size_t n, off_t at) { TIMED(WRITE, ssize_t, __real_pwrite(fd, p, n, at)); }
int __wrap_close(int fd) { if (fd >= 0 && fd < FDS) fd_path[fd][0] = 0; TIMED(CLOSE, int, __real_close(fd)); }
ssize_t __wrap_write(int fd, const void *p, size_t n) { TIMED(WRITE, ssize_t, __real_write(fd, p, n)); }

void iostats_report(void)
{
    static const char *const names[KINDS] = {"open", "stat", "folder", "read", "write", "close"};
    static unsigned long last_cpu;
    char line[320]; int k = 0;
    for (int i = 0; i < KINDS; i++) {
        const unsigned long calls = __atomic_exchange_n(&now_[i].calls, 0, __ATOMIC_RELAXED), us = __atomic_exchange_n(&now_[i].us, 0, __ATOMIC_RELAXED);
        k += snprintf(line + k, sizeof line - k, " %s %lu/%lu ms,", names[i], calls, us / 1000);
    }
    struct rusage u;
    unsigned long cpu = 0;
    if (!getrusage(RUSAGE_SELF, &u)) cpu = (unsigned long)(u.ru_utime.tv_sec + u.ru_stime.tv_sec) * 1000 + (u.ru_utime.tv_usec + u.ru_stime.tv_usec) / 1000;
    fprintf(stderr, "[io]%s processor %lu ms\n", line, cpu - last_cpu);
    last_cpu = cpu;
}

/* files opened through open() and not closed (the console's fcntl() does not count them) */
static int descriptors_open(void) { int n = 0; for (int fd = 0; fd < FDS; fd++) if (fd_path[fd][0]) n++; return n; }
void ps5_files_init(void)    /* the descriptor limit as given, and raised as far as the system allows */
{
    struct rlimit l;
    if (getrlimit(RLIMIT_NOFILE, &l)) { fprintf(stderr, "[fs] no descriptor limit to read: errno %d\n", errno); return; }
    fprintf(stderr, "[fs] descriptor limit %lld, at most %lld; %d open\n", (long long)l.rlim_cur, (long long)l.rlim_max, descriptors_open());
    static int fds[1024];   /* what the console really allows, which has been far less */
    int n = 0;
    while (n < 1024 && (fds[n] = __real_open("/app0/sce_sys/param.json", O_RDONLY)) >= 0) n++;
    fprintf(stderr, "[fs] %d files opened at once before \"%s\"\n", n, n < 1024 ? strerror(errno) : "giving up");
    while (n) __real_close(fds[--n]);
    if (l.rlim_cur < l.rlim_max) {
        l.rlim_cur = l.rlim_max < FDS ? l.rlim_max : FDS;
        const int r = setrlimit(RLIMIT_NOFILE, &l);
        fprintf(stderr, "[fs] raised to %lld: %s\n", (long long)l.rlim_cur, r ? strerror(errno) : "ok");
    }
}
int ps5_descriptors(void) { return descriptors_open(); }
void ps5_file_state(void)    /* everything about open files, when something that should open does not */
{
    struct rlimit l = {0, 0};
    getrlimit(RLIMIT_NOFILE, &l);
    fprintf(stderr, "[diag] descriptors: %d open, limit %lld of %lld, %lu failed opens\n", descriptors_open(), (long long)l.rlim_cur,
            (long long)l.rlim_max, opens_failed);
    int shown = 0;
    for (int fd = 0; fd < FDS && shown < 60; fd++) if (fd_path[fd][0]) { fprintf(stderr, "[diag]   fd %d %s\n", fd, fd_path[fd]); shown++; }
    static const char *const probes[] = {"/app0/game/GameData/Live.iff", "/app0/game/GameData/UIText.iff", "/app0/data/settings.txt"};
    for (int k = 0; k < 3; k++) {
        const int fd = __real_open(probes[k], O_RDONLY);
        fprintf(stderr, "[diag] probe open %s: fd %d errno %d\n", probes[k], fd, fd < 0 ? errno : 0);
        if (fd >= 0) __real_close(fd);
    }
    void *m = malloc(8u << 20);
    fprintf(stderr, "[diag] 8 MiB from the host heap: %s\n", m ? "ok" : "failed");
    free(m);
}
