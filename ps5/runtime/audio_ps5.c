/* Sound output on the console (replaces runtime/win32/host_audio.c): each stream the runtime opens gets a thread that
 * pulls from its renderer and resamples to sceAudioOut's 48 kHz 16-bit stereo. The mixing itself stays in the runtime. */
#include "host_audio.h"
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int sceAudioOutInit(void);
int sceAudioOutOpen(int32_t user, int32_t type, int32_t index, uint32_t grain, uint32_t rate, uint32_t format);
int sceAudioOutOutput(int32_t port, const void *samples);
int sceAudioOutClose(int32_t port);
int sceKernelUsleep(uint32_t microseconds);

#define GRAIN 256
struct DsAudio {
    pthread_t thread;
    DsAudioRender render;
    void *user;
    int rate, channels, bits, floating, port;
    volatile int stop;
};

static float sample(const DsAudio *a, const uint8_t *buf, int frame, int ch)
{
    const int i = frame * a->channels + (a->channels > 1 ? ch : 0);
    if (a->floating) return ((const float *)buf)[i];
    if (a->bits == 16) return ((const int16_t *)buf)[i] / 32768.0f;
    return (buf[i] - 128) / 128.0f;
}

static void *run(void *arg)
{
    DsAudio *a = arg;
    const int bytes = a->channels * a->bits / 8;
    static __thread uint8_t in[GRAIN * 8 * 4];
    static __thread int16_t out[GRAIN * 2] __attribute__((aligned(32)));
    int have = 0;
    double pos = 0;
    const double step = a->rate / 48000.0;
    while (!a->stop) {
        for (int i = 0; i < GRAIN; i++) {
            if ((int)pos + 1 >= have) {                 /* keep the last frame for interpolation */
                const int keep = have > 0 ? 1 : 0;
                if (keep) memmove(in, in + (size_t)(have - 1) * bytes, (size_t)bytes);
                pos -= have - keep;
                if (pos < 0) pos = 0;
                a->render(a->user, in + (size_t)keep * bytes, GRAIN);
                have = keep + GRAIN;
            }
            const int k = (int)pos;
            const float f = (float)(pos - k);
            for (int ch = 0; ch < 2; ch++) {
                float v = (sample(a, in, k, ch) * (1 - f) + sample(a, in, k + 1, ch) * f) * 32767.0f;
                out[i * 2 + ch] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
            }
            pos += step;
        }
        if (sceAudioOutOutput(a->port, out) < 0) sceKernelUsleep(5000);
    }
    return 0;
}

DsAudio *ds_audio_open(int rate, int channels, int bits, int floating, DsAudioRender render, void *user)
{
    DsAudio *a = calloc(1, sizeof *a);
    if (!a || channels < 1 || channels > 8 || bits > 32 || rate < 4000 || rate > 192000) { free(a); return NULL; }
    a->render = render; a->user = user; a->rate = rate; a->channels = channels; a->bits = bits; a->floating = floating;
    sceAudioOutInit();                                   /* already initialised is fine */
    a->port = sceAudioOutOpen(0xff, 0, 0, GRAIN, 48000, 1);
    fprintf(stderr, "[audio] %d Hz %d ch %d bit: port 0x%x\n", rate, channels, bits, (unsigned)a->port);
    if (a->port < 0 || pthread_create(&a->thread, NULL, run, a)) { free(a); return NULL; }
    return a;
}
void ds_audio_stop(DsAudio *a) { if (a && !a->stop) { a->stop = 1; pthread_join(a->thread, NULL); } }
void ds_audio_close(DsAudio *a) { if (a) { ds_audio_stop(a); sceAudioOutClose(a->port); free(a); } }
