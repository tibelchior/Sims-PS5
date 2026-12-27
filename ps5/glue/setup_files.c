/* The files part of the first start: the Steam wrapper off Sims.exe (the C form of the upstream tools/steamstub.py)
 * and the neighbourhoods copied into the player's folder. The game does that copy itself, but silently and for
 * minutes; with the files already there it skips it. */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include "setup.h"

#define SAVES "drive_c/Users/player/Saved Games/Electronic Arts/The Sims 25"
#define DONE "setup-done.txt"
#define COPYING "setup-copying.txt"   /* there while the copy runs: the game has not started yet */
#define THREADS 8

/* ---- AES-256 decryption (the wrapper's cipher) ---- */
static uint8_t sbox[256], inv[256], mul9[256], mul11[256], mul13[256], mul14[256];
static uint8_t xt(uint8_t x) { return (uint8_t)((x << 1) ^ ((x >> 7) * 0x1b)); }
static void aes_tables(void)
{
    uint8_t p = 1, q = 1;
    do {                                                   /* p runs through the field, q is its inverse */
        p = (uint8_t)(p ^ xt(p));
        q ^= (uint8_t)(q << 1); q ^= (uint8_t)(q << 2); q ^= (uint8_t)(q << 4); if (q & 0x80) q ^= 0x09;
#define ROT(v, n) (uint8_t)(((v) << (n)) | ((v) >> (8 - (n))))
        sbox[p] = (uint8_t)(q ^ ROT(q, 1) ^ ROT(q, 2) ^ ROT(q, 3) ^ ROT(q, 4) ^ 0x63);
    } while (p != 1);
    sbox[0] = 0x63;
    for (int i = 0; i < 256; i++) {
        inv[sbox[i]] = (uint8_t)i;
        const uint8_t x = (uint8_t)i, x2 = xt(x), x4 = xt(x2), x8 = xt(x4);
        mul9[i] = x8 ^ x; mul11[i] = x8 ^ x2 ^ x; mul13[i] = x8 ^ x4 ^ x; mul14[i] = x8 ^ x4 ^ x2;
    }
}
static void aes_expand(const uint8_t key[32], uint8_t rk[240])
{
    memcpy(rk, key, 32);
    uint8_t rcon = 1;
    for (int i = 32; i < 240; i += 4) {
        uint8_t t[4]; memcpy(t, rk + i - 4, 4);
        if (i % 32 == 0) {
            const uint8_t first = t[0];
            t[0] = sbox[t[1]] ^ rcon; t[1] = sbox[t[2]]; t[2] = sbox[t[3]]; t[3] = sbox[first];
            rcon = xt(rcon);
        } else if (i % 32 == 16) for (int k = 0; k < 4; k++) t[k] = sbox[t[k]];
        for (int k = 0; k < 4; k++) rk[i + k] = rk[i - 32 + k] ^ t[k];
    }
}
static void aes_decrypt(const uint8_t rk[240], const uint8_t in[16], uint8_t out[16])
{
    uint8_t s[16], t[16];
    for (int i = 0; i < 16; i++) s[i] = in[i] ^ rk[224 + i];
    for (int round = 13; round >= 0; round--) {
        for (int c = 0; c < 4; c++)                        /* inverse ShiftRows and SubBytes */
            for (int r = 0; r < 4; r++) t[((c + r) % 4) * 4 + r] = inv[s[c * 4 + r]];
        for (int i = 0; i < 16; i++) t[i] ^= rk[round * 16 + i];
        if (!round) break;
        for (int c = 0; c < 4; c++) {                      /* inverse MixColumns */
            const uint8_t *a = t + c * 4; uint8_t *b = s + c * 4;
            b[0] = mul14[a[0]] ^ mul11[a[1]] ^ mul13[a[2]] ^ mul9[a[3]];
            b[1] = mul9[a[0]] ^ mul14[a[1]] ^ mul11[a[2]] ^ mul13[a[3]];
            b[2] = mul13[a[0]] ^ mul9[a[1]] ^ mul14[a[2]] ^ mul11[a[3]];
            b[3] = mul11[a[0]] ^ mul13[a[1]] ^ mul9[a[2]] ^ mul14[a[3]];
        }
    }
    memcpy(out, t, 16);
}

/* ---- the wrapper (SteamStub 3.1, x86) ---- */
static uint32_t rd32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static void wr32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }

typedef struct { uint32_t va, vsize, raw, raw_size; } Section;
static int sections(const uint8_t *d, size_t n, Section *s, int cap, uint32_t *entry)
{
    if (n < 0x40) return 0;
    const uint32_t pe = rd32(d + 0x3c);
    if (pe > n - 0x100 || memcmp(d + pe, "PE\0\0", 4)) return 0;
    const uint32_t opt = pe + 24, table = opt + (d[pe + 20] | d[pe + 21] << 8);
    int count = d[pe + 6] | d[pe + 7] << 8;
    if (count > cap) count = cap;
    if (table + 40u * (unsigned)count > n) return 0;
    *entry = rd32(d + opt + 16);
    for (int i = 0; i < count; i++) {
        const uint8_t *h = d + table + 40 * i;
        s[i] = (Section){rd32(h + 12), rd32(h + 8), rd32(h + 20), rd32(h + 16)};
    }
    return count;
}
/* 1 if the file carries the wrapper; its decoded header in h */
static int stub_header(const uint8_t *d, size_t n, uint8_t h[0xF0])
{
    Section s[32]; uint32_t entry;
    const int count = sections(d, n, s, 32, &entry);
    for (int i = 0; i < count; i++) {
        if (entry < s[i].va || entry - s[i].va >= s[i].raw_size || entry - s[i].va < 0xF0) continue;
        const size_t at = (size_t)s[i].raw + (entry - s[i].va) - 0xF0;
        if (at + 0xF0 > n) return 0;
        memcpy(h, d + at, 0xF0);
        uint32_t key = rd32(h);
        for (int k = 4; k < 0xF0; k += 4) { const uint32_t v = rd32(h + k); wr32(h + k, v ^ key); key = v; }
        return rd32(h + 4) == 0xC0DEC0DFu;
    }
    return 0;
}
static int unwrap(uint8_t *d, size_t n, const uint8_t h[0xF0])
{
    if (!(rd32(h + 0x3C) & 4)) {                           /* 4: the code is not encrypted */
        Section s[32]; uint32_t entry;
        const int count = sections(d, n, s, 32, &entry);
        const uint32_t rva = rd32(h + 0x48), size = rd32(h + 0x50);
        int i = 0; while (i < count && s[i].va != rva) i++;
        if (i == count || s[i].raw_size != size || (size & 15) || (size_t)s[i].raw + size > n) return -1;
        uint8_t rk[240], iv[16];
        aes_tables(); aes_expand(h + 0x58, rk);
        aes_decrypt(rk, h + 0x78, iv);                     /* the IV is stored ECB-encrypted */
        /* CBC over the 16 bytes kept in the header followed by the section; the result is cut to the section */
        uint8_t prev[16], block[16], plain[16];
        memcpy(prev, iv, 16); memcpy(block, h + 0x88, 16);
        uint8_t *code = d + s[i].raw;
        for (uint32_t at = 0; at < size; at += 16) {
            aes_decrypt(rk, block, plain);
            for (int k = 0; k < 16; k++) plain[k] ^= prev[k];
            memcpy(prev, block, 16);
            memcpy(block, code + at, 16);
            memcpy(code + at, plain, 16);
        }
    }
    const uint32_t pe = rd32(d + 0x3c);
    wr32(d + pe + 24 + 16, rd32(h + 0x20));                /* the game's own entry point */
    wr32(d + pe + 24 + 64, 0);                             /* the checksum is no longer the file's */
    return 0;
}
static uint8_t *read_file(const char *path, size_t *n)
{
    struct stat st;
    const int fd = open(path, O_RDONLY);
    if (fd < 0) return NULL;
    uint8_t *d = fstat(fd, &st) || st.st_size <= 0 || st.st_size > (64 << 20) ? NULL : malloc((size_t)st.st_size);
    size_t done = 0;
    while (d && done < (size_t)st.st_size) {
        const ssize_t r = read(fd, d + done, (size_t)st.st_size - done);
        if (r <= 0) { free(d); d = NULL; break; }
        done += (size_t)r;
    }
    close(fd);
    *n = done;
    return d;
}

/* ---- files ---- */
static void make_dirs(const char *path)
{
    char s[2048]; snprintf(s, sizeof s, "%s", path);
    for (char *p = s + 1; *p; p++) if (*p == '/') { *p = 0; mkdir(s, 0755); *p = '/'; }
    mkdir(s, 0755);
}
static int write_all(int fd, const uint8_t *p, size_t n)
{
    while (n) { const ssize_t w = write(fd, p, n); if (w <= 0) return -1; p += w; n -= (size_t)w; }
    return 0;
}
/* Written under another name and renamed, so that a file found here later is a whole one. */
static int write_whole(const char *path, const uint8_t *data, size_t n, int from)
{
    static uint8_t buf[256 * 1024];
    char part[2100]; snprintf(part, sizeof part, "%s.part", path);
    const int fd = open(part, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return -1;
    int bad = 0;
    if (from < 0) bad = write_all(fd, data, n);
    else for (;;) {
        const ssize_t r = read(from, buf, sizeof buf);
        if (r < 0) { bad = 1; break; }
        if (!r) break;
        if (write_all(fd, buf, (size_t)r)) { bad = 1; break; }
    }
    if (close(fd)) bad = 1;
    if (!bad && rename(part, path)) bad = 1;
    if (bad) { const int e = errno; unlink(part); errno = e; }
    return bad ? -1 : 0;
}

typedef struct { char **rel; unsigned n, cap; } List;
/* every file below root/rel, as paths relative to root; the folders are made under out as they are met */
static void walk(const char *root, const char *rel, const char *out, List *l)
{
    char path[2048]; snprintf(path, sizeof path, "%s/%s", root, rel);
    DIR *d = opendir(path);
    if (!d) return;
    snprintf(path, sizeof path, "%s/%s", out, rel);
    make_dirs(path);
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        char sub[1024]; snprintf(sub, sizeof sub, "%s/%s", rel, e->d_name);
        int is_dir = e->d_type == DT_DIR;
        if (e->d_type == DT_UNKNOWN) { struct stat st; snprintf(path, sizeof path, "%s/%s", root, sub); is_dir = !stat(path, &st) && S_ISDIR(st.st_mode); }
        if (is_dir) { walk(root, sub, out, l); continue; }
        if (l->n == l->cap) { l->cap = l->cap ? l->cap * 2 : 1024; l->rel = realloc(l->rel, l->cap * sizeof *l->rel); }
        l->rel[l->n++] = strdup(sub);
    }
    closedir(d);
}

static int exists(const char *a, const char *b)
{
    char path[2048]; struct stat st;
    snprintf(path, sizeof path, "%s/%s", a, b);
    return !stat(path, &st);
}
void setup_exe_path(const char *game, const char *data, char *out, size_t cap)
{
    snprintf(out, cap, "%s/game/Sims.exe", data);
    struct stat st;
    if (stat(out, &st)) snprintf(out, cap, "%s/Sims.exe", game);
}
static int wrapped(const char *path)
{
    size_t n; uint8_t h[0xF0];
    uint8_t *d = read_file(path, &n);
    const int yes = d && stub_header(d, n, h);
    free(d);
    return yes;
}
int setup_needed(const char *game, const char *data)
{
    if (!exists(data, DONE)) return 1;
    char exe[2048]; setup_exe_path(game, data, exe, sizeof exe);
    return wrapped(exe);                                   /* game files copied in again, data/game removed */
}

typedef struct { const char *game, *data; List *list; int resumed, error; unsigned next, done; } Copy;
/* one file in place: a new one, or on a resumed copy one that is not the source's size */
static int copy_one(const Copy *job, const char *rel, uint8_t *buf, size_t cap)
{
    char from[2048], to[2048]; struct stat a, b;
    snprintf(from, sizeof from, "%s/%s", job->game, rel);
    snprintf(to, sizeof to, "%s/%s/%s", job->data, SAVES, rel);
    int out = open(to, O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (out < 0) {
        if (errno != EEXIST) return errno;
        if (!job->resumed || (!stat(from, &a) && !stat(to, &b) && a.st_size == b.st_size)) return 0;
        out = open(to, O_WRONLY | O_TRUNC, 0644);
        if (out < 0) return errno;
    }
    const int in = open(from, O_RDONLY);
    int bad = in < 0 ? errno : 0;
    while (!bad) {
        const ssize_t r = read(in, buf, cap);
        if (r < 0) bad = errno;
        if (r <= 0) break;
        if (write_all(out, buf, (size_t)r)) bad = errno;
    }
    if (in >= 0) close(in);
    if (close(out) && !bad) bad = errno;
    if (bad) unlink(to);
    return bad;
}
static void *copier(void *arg)
{
    Copy *job = arg;
    const size_t cap = 256 * 1024;
    uint8_t *buf = malloc(cap);
    for (;;) {
        const unsigned i = __atomic_fetch_add(&job->next, 1, __ATOMIC_RELAXED);
        if (i >= job->list->n) break;
        const int bad = !buf ? ENOMEM : __atomic_load_n(&job->error, __ATOMIC_RELAXED) ? 0 : copy_one(job, job->list->rel[i], buf, cap);
        if (bad) {
            __atomic_store_n(&job->error, bad, __ATOMIC_RELAXED);
            fprintf(stderr, "[setup] copying %s failed: %d\n", job->list->rel[i], bad);
        }
        __atomic_add_fetch(&job->done, 1, __ATOMIC_RELAXED);
    }
    free(buf);
    return NULL;
}

int setup_run(const char *game, const char *data, setup_progress_fn progress, char *err, size_t cap)
{
    char path[2048], out[2048];
    progress("PREPARING THE GAME PROGRAM", 0, 0);
    setup_exe_path(game, data, path, sizeof path);
    size_t n; uint8_t h[0xF0];
    uint8_t *d = read_file(path, &n);
    if (!d) { snprintf(err, cap, "CANNOT READ SIMS.EXE"); return -1; }
    if (stub_header(d, n, h)) {
        snprintf(out, sizeof out, "%s/game", data);
        make_dirs(out);
        snprintf(out, sizeof out, "%s/game/Sims.exe", data);
        if (unwrap(d, n, h) || write_whole(out, d, n, -1)) { free(d); snprintf(err, cap, "CANNOT UNPACK SIMS.EXE (ERROR %d)", errno); return -1; }
        fprintf(stderr, "[setup] Steam wrapper removed: %s\n", out);
    }
    free(d);
    if (exists(data, DONE)) return 0;                      /* never bring back what the player has removed */

    snprintf(out, sizeof out, "%s/%s", data, SAVES);
    make_dirs(out);
    List l = {0};
    DIR *top = opendir(game);
    if (!top) { snprintf(err, cap, "CANNOT READ THE GAME FOLDER"); return -1; }
    struct dirent *e;
    while ((e = readdir(top))) if (!strncasecmp(e->d_name, "UserData", 8)) walk(game, e->d_name, out, &l);
    closedir(top);
    if (!l.n) { snprintf(err, cap, "NO USERDATA FOLDERS IN THE GAME FOLDER"); return -1; }
    fprintf(stderr, "[setup] %u files to copy\n", l.n);
    /* the marker of a copy under way: if it was already there, a file may have been left half written */
    char mark[2048]; snprintf(mark, sizeof mark, "%s/%s", data, COPYING);
    struct stat st;
    Copy job = {.game = game, .data = data, .list = &l, .resumed = !stat(mark, &st)};
    if (!job.resumed && write_whole(mark, (const uint8_t *)"copying\n", 8, -1)) { snprintf(err, cap, "CANNOT WRITE TO THE DATA FOLDER"); return -1; }
    /* creating a file takes the console tens of milliseconds, nearly all of it waiting: several at once */
    pthread_t threads[THREADS];
    int started = 0;
    while (started < THREADS && !pthread_create(&threads[started], NULL, copier, &job)) started++;
    if (!started) copier(&job);
    while (__atomic_load_n(&job.done, __ATOMIC_RELAXED) < l.n) {
        progress("COPYING THE NEIGHBOURHOODS", __atomic_load_n(&job.done, __ATOMIC_RELAXED), l.n);
        usleep(100 * 1000);
    }
    for (int i = 0; i < started; i++) pthread_join(threads[i], NULL);
    for (unsigned i = 0; i < l.n; i++) free(l.rel[i]);
    free(l.rel);
    if (job.error) { snprintf(err, cap, "COPY FAILED (ERROR %d)", job.error); return -1; }
    progress("COPYING THE NEIGHBOURHOODS", l.n, l.n);
    snprintf(path, sizeof path, "%s/%s", data, DONE);
    const char *note = "The first-start copy is complete. Delete this file to copy missing files again.\n";
    if (write_whole(path, (const uint8_t *)note, strlen(note), -1)) { snprintf(err, cap, "CANNOT WRITE TO THE DATA FOLDER"); return -1; }
    unlink(mark);
    return 0;
}
