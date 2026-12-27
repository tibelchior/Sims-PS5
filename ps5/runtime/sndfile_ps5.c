/* See shim/sndfile.h. The whole sound is decoded when it is opened. */
#include <stdlib.h>
#include <string.h>
#include "sndfile.h"
#include "minimp3.h"   /* the implementation is in runtime/win32/dshow.c */

struct SNDFILE_tag { float *data; sf_count_t frames, at; int channels; };

static unsigned u16(const uint8_t *p) { return p[0] | p[1] << 8; }
static uint32_t u32(const uint8_t *p) { return u16(p) | (uint32_t)u16(p + 2) << 16; }
static int clamp16(int v) { return v < -32768 ? -32768 : v > 32767 ? 32767 : v; }

static const int kImaStep[89] = {7,8,9,10,11,12,13,14,16,17,19,21,23,25,28,31,34,37,41,45,50,55,60,66,73,80,88,97,107,118,130,143,157,
    173,190,209,230,253,279,307,337,371,408,449,494,544,598,658,724,796,876,963,1060,1166,1282,1411,1552,1707,1878,2066,2272,2499,
    2749,3024,3327,3660,4026,4428,4871,5358,5894,6484,7132,7845,8630,9493,10442,11487,12635,13899,15289,16818,18500,20350,22385,
    24623,27086,29794,32767};
static const int kImaIndex[8] = {-1,-1,-1,-1,2,4,6,8};
static int ima_nibble(int *pred, int *index, int n)
{
    const int step = kImaStep[*index];
    int d = step >> 3;
    if (n & 1) d += step >> 2;
    if (n & 2) d += step >> 1;
    if (n & 4) d += step;
    *pred = clamp16(*pred + (n & 8 ? -d : d));
    *index += kImaIndex[n & 7];
    if (*index < 0) *index = 0;
    if (*index > 88) *index = 88;
    return *pred;
}
/* one block to float; returns the frames written (at most cap) */
static sf_count_t ima_block(const uint8_t *p, size_t n, int ch, float *out, sf_count_t cap)
{
    if (n < 4u * ch || cap < 1) return 0;
    int pred[2], index[2];
    for (int c = 0; c < ch; c++) {
        pred[c] = (int16_t)u16(p + 4 * c); index[c] = p[4 * c + 2] > 88 ? 88 : p[4 * c + 2];
        out[c] = pred[c] / 32768.f;
    }
    sf_count_t frames = 1;
    for (size_t at = 4u * ch; at + 4u * ch <= n && frames < cap; at += 4u * ch, frames += 8)
        for (int c = 0; c < ch; c++)
            for (int k = 0; k < 8; k++) {
                const int v = ima_nibble(&pred[c], &index[c], p[at + 4 * c + k / 2] >> (k & 1) * 4 & 15);
                if (frames + k < cap) out[(frames + k) * ch + c] = v / 32768.f;
            }
    return frames < cap ? frames : cap;
}
static sf_count_t ms_block(const uint8_t *p, size_t n, int ch, float *out, sf_count_t cap)
{
    static const int kAdapt[16] = {230,230,230,230,307,409,512,614,768,614,512,409,307,230,230,230};
    static const int k1[7] = {256,512,0,192,240,460,392}, k2[7] = {0,-256,0,64,0,-208,-232};
    if (n < 7u * ch || cap < 2) return 0;
    int pr[2], delta[2], s1[2], s2[2];
    for (int c = 0; c < ch; c++) pr[c] = p[c] > 6 ? 6 : p[c];
    size_t at = ch;
    for (int c = 0; c < ch; c++, at += 2) delta[c] = (int16_t)u16(p + at);
    for (int c = 0; c < ch; c++, at += 2) s1[c] = (int16_t)u16(p + at);
    for (int c = 0; c < ch; c++, at += 2) s2[c] = (int16_t)u16(p + at);
    for (int c = 0; c < ch; c++) { out[c] = s2[c] / 32768.f; out[ch + c] = s1[c] / 32768.f; }
    sf_count_t samples = 2 * ch;
    for (; at < n; at++)
        for (int half = 0; half < 2 && samples < cap * ch; half++, samples++) {
            const int c = (int)(samples % ch), u = half ? p[at] & 15 : p[at] >> 4, s = u >= 8 ? u - 16 : u;
            const int v = clamp16((s1[c] * k1[pr[c]] + s2[c] * k2[pr[c]]) / 256 + s * delta[c]);
            s2[c] = s1[c]; s1[c] = v;
            delta[c] = kAdapt[u] * delta[c] / 256;
            if (delta[c] < 16) delta[c] = 16;
            out[samples] = v / 32768.f;
        }
    return samples / ch;
}

static int wav(SNDFILE *f, SF_INFO *info, const uint8_t *d, size_t n)
{
    const uint8_t *fmt = NULL, *data = NULL; size_t data_n = 0, fmt_n = 0;
    for (size_t at = 12; at + 8 <= n;) {
        size_t len = u32(d + at + 4);
        if (len > n - at - 8) len = n - at - 8;
        if (!memcmp(d + at, "fmt ", 4)) { fmt = d + at + 8; fmt_n = len; }
        if (!memcmp(d + at, "data", 4)) { data = d + at + 8; data_n = len; }
        at += 8 + len + (len & 1);
    }
    if (!fmt || !data || fmt_n < 16) return 0;
    int tag = u16(fmt), ch = u16(fmt + 2), bits = u16(fmt + 14);
    const unsigned align = u16(fmt + 12);
    if (tag == 0xfffe && fmt_n >= 26) tag = u16(fmt + 24);
    if (ch < 1 || ch > 2 || !align) return 0;
    info->channels = ch; info->samplerate = (int)u32(fmt + 4);
    if (tag == 1 || tag == 3) {
        const int bytes = bits / 8;
        if (bytes < 1 || bytes > 4 || (tag == 3 && bytes != 4)) return 0;
        const sf_count_t frames = data_n / (bytes * ch);
        f->data = malloc((size_t)frames * ch * sizeof(float) + 1);
        if (!f->data) return 0;
        for (sf_count_t i = 0; i < frames * ch; i++) {
            const uint8_t *p = data + i * bytes;
            float v;
            if (tag == 3) memcpy(&v, p, 4);
            else if (bytes == 1) v = (p[0] - 128) / 128.f;
            else {
                uint32_t x = 0;
                for (int k = 0; k < bytes; k++) x |= (uint32_t)p[k] << (32 - 8 * bytes + 8 * k);
                v = (int32_t)x / 2147483648.f;
            }
            f->data[i] = v;
        }
        f->frames = frames;
        return 1;
    }
    if (tag != 2 && tag != 0x11) return 0;
    const sf_count_t per = tag == 0x11 ? ((sf_count_t)align - 4 * ch) * 2 / ch + 1 : ((sf_count_t)align - 7 * ch) * 2 / ch + 2;
    if (per < 2) return 0;
    const sf_count_t cap = (sf_count_t)(data_n / align + 1) * per;
    f->data = malloc((size_t)cap * ch * sizeof(float));
    if (!f->data) return 0;
    for (size_t at = 0; at < data_n; at += align) {
        const size_t len = data_n - at < align ? data_n - at : align;
        float *out = f->data + f->frames * ch;
        f->frames += tag == 0x11 ? ima_block(data + at, len, ch, out, cap - f->frames) : ms_block(data + at, len, ch, out, cap - f->frames);
    }
    return f->frames > 0;
}

static int mp3(SNDFILE *f, SF_INFO *info, const uint8_t *d, size_t n)
{
    mp3dec_t dec; mp3dec_init(&dec);
    mp3dec_frame_info_t fi;
    int16_t pcm[MINIMP3_MAX_SAMPLES_PER_FRAME];
    size_t cap = 0;
    for (size_t at = 0; at < n; at += fi.frame_bytes) {
        const int got = mp3dec_decode_frame(&dec, d + at, (int)(n - at), pcm, &fi);
        if (!fi.frame_bytes) break;
        if (got <= 0) continue;
        if (!info->channels) { info->channels = fi.channels; info->samplerate = fi.hz; }
        if (fi.channels != info->channels) continue;
        if ((size_t)(f->frames + got) > cap) {
            cap = (cap ? cap * 2 : 65536) + got;
            float *bigger = realloc(f->data, cap * info->channels * sizeof(float));
            if (!bigger) return 0;
            f->data = bigger;
        }
        for (int i = 0; i < got * info->channels; i++) f->data[f->frames * info->channels + i] = pcm[i] / 32768.f;
        f->frames += got;
    }
    return f->frames > 0;
}

SNDFILE *sf_open_virtual(SF_VIRTUAL_IO *io, int mode, SF_INFO *info, void *user)
{
    (void)mode;
    const sf_count_t n = io->get_filelen(user);
    if (n < 12) return NULL;
    uint8_t *d = malloc((size_t)n);
    if (!d) return NULL;
    io->seek(0, SEEK_SET, user);
    SNDFILE *f = calloc(1, sizeof *f);
    memset(info, 0, sizeof *info);
    int ok = f && io->read(d, n, user) == n;
    if (ok) ok = !memcmp(d, "RIFF", 4) && !memcmp(d + 8, "WAVE", 4) ? wav(f, info, d, (size_t)n) : mp3(f, info, d, (size_t)n);
    free(d);
    if (!ok) { if (f) free(f->data); free(f); return NULL; }
    info->frames = f->frames; f->channels = info->channels;
    return f;
}
sf_count_t sf_readf_float(SNDFILE *f, float *out, sf_count_t frames)
{
    if (frames > f->frames - f->at) frames = f->frames - f->at;
    memcpy(out, f->data + f->at * f->channels, (size_t)frames * f->channels * sizeof(float));
    f->at += frames;
    return frames;
}
int sf_close(SNDFILE *f) { free(f->data); free(f); return 0; }
