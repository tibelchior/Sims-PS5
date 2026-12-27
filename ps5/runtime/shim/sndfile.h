/* The small part of libsndfile's interface that runtime/win32/miles.c uses (decode a sound held in memory to float),
 * implemented in ps5/runtime/sndfile_ps5.c: WAV (PCM, float, IMA and Microsoft ADPCM) and MP3. */
#ifndef SIMS_PS5_SNDFILE_H
#define SIMS_PS5_SNDFILE_H
#include <stdint.h>
#include <stdio.h>
typedef int64_t sf_count_t;
typedef struct SNDFILE_tag SNDFILE;
typedef struct { sf_count_t frames; int samplerate, channels, format, sections, seekable; } SF_INFO;
typedef struct {
    sf_count_t (*get_filelen)(void *);
    sf_count_t (*seek)(sf_count_t, int, void *);
    sf_count_t (*read)(void *, sf_count_t, void *);
    sf_count_t (*write)(const void *, sf_count_t, void *);
    sf_count_t (*tell)(void *);
} SF_VIRTUAL_IO;
#define SFM_READ 0x10
SNDFILE *sf_open_virtual(SF_VIRTUAL_IO *io, int mode, SF_INFO *info, void *user);
sf_count_t sf_readf_float(SNDFILE *sf, float *out, sf_count_t frames);
int sf_close(SNDFILE *sf);
#endif
