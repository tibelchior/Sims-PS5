/* Keeps the PS5 ELF to the relocation types every loader handles.
 *
 * libvorbisfile holds a table of pointers to libc's fread and ftell (ov_open's default
 * callbacks). A pointer to an imported function stored in data becomes an R_X86_64_64
 * relocation against the import, which the console's ELF loader rejects ("not a valid
 * ELF payload"); the runtime and lifted code only produce RELATIVE and GLOB_DAT.
 * Linked with --wrap=fread --wrap=ftell, every reference goes to these local functions
 * instead, so the table holds addresses inside the ELF (RELATIVE). */
#include <stdio.h>

size_t __real_fread(void *ptr, size_t size, size_t count, FILE *stream);
long __real_ftell(FILE *stream);

size_t __wrap_fread(void *ptr, size_t size, size_t count, FILE *stream) { return __real_fread(ptr, size, count, stream); }
long __wrap_ftell(FILE *stream) { return __real_ftell(stream); }

/* SDL's GTK helper asks whether the process runs set-uid before it would load GTK, which
 * the console never does. The console's libc modules do not export these two; a payload's
 * static libc does, and its copy is used there instead (these are weak). */
#include <sys/types.h>

__attribute__((weak)) int getresuid(uid_t *real, uid_t *effective, uid_t *saved) {
    if (real) *real = 0;
    if (effective) *effective = 0;
    if (saved) *saved = 0;
    return 0;
}

__attribute__((weak)) int getresgid(gid_t *real, gid_t *effective, gid_t *saved) {
    if (real) *real = 0;
    if (effective) *effective = 0;
    if (saved) *saved = 0;
    return 0;
}

/* timegm is not in the console's C library: days since 1970 by the civil-calendar formula */
#include <time.h>
time_t timegm(struct tm *t)
{
    long long y = t->tm_year + 1900LL, m = t->tm_mon;
    y += m / 12; m %= 12;
    if (m < 0) { m += 12; --y; }
    ++m;
    y -= m <= 2;
    const long long era = (y >= 0 ? y : y - 399) / 400, yoe = y - era * 400;
    const long long doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + t->tm_mday - 1;
    const long long days = era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
    return (time_t)(((days * 24 + t->tm_hour) * 60 + t->tm_min) * 60 + t->tm_sec);
}
