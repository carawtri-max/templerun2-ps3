#include <sysmodule/sysmodule.h>
#include "tr2.h"
#include <audio/audio.h>
#include <sys/thread.h>
#include <sys/event_queue.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_VOICES 16
typedef struct {
    const T2Snd *s;
    u32 pos;
    u32 step;
    int vol;
} Voice;

static Voice g_voices[MAX_VOICES];
static volatile int g_started = 0;
static volatile int g_quit = 0;
static u32 g_port = 0;
static audioPortConfig g_cfg;
static sys_event_queue_t g_q;
static u64 g_key = 0;
static sys_ppu_thread_t g_thr;

static void audio_thread(void *arg) {
    (void)arg;
    sys_event_t ev;
    float *buf_base = (float *)(uintptr_t)g_cfg.audioDataStart;
    if (!buf_base) sysThreadExit(0);
    volatile u32 *ri32 = (volatile u32 *)(uintptr_t)g_cfg.readIndex;

    while (!g_quit) {
        if (sysEventQueueReceive(g_q, &ev, 20000) != 0) continue;
        if (g_quit) break;
        u32 ridx = ri32 ? (ri32[0] ? ri32[0] : ri32[1]) : 0;
        u32 blk = (ridx + 2) % AUDIO_BLOCK_8;
        float *dst = buf_base + blk * AUDIO_BLOCK_SAMPLES * 2;

        for (int i = 0; i < AUDIO_BLOCK_SAMPLES; i++) {
            float mix = 0.0f;
            for (int v = 0; v < MAX_VOICES; v++) {
                const T2Snd *s = g_voices[v].s;
                if (!s) continue;
                u32 idx = g_voices[v].pos >> 16;
                if (idx >= s->frames) {
                    g_voices[v].s = NULL;
                    continue;
                }
                mix += ((float)s->pcm[idx] * (1.0f / 32768.0f)) * ((float)g_voices[v].vol * (1.0f / 256.0f));
                g_voices[v].pos += g_voices[v].step;
            }
            if (mix > 1.0f) mix = 1.0f;
            if (mix < -1.0f) mix = -1.0f;
            dst[i * 2 + 0] = mix;
            dst[i * 2 + 1] = mix;
        }
        __asm__ volatile("eieio" ::: "memory");
    }
    sysThreadExit(0);
}

void audio_init(void) {
    if (g_started) return;
    sysModuleLoad(SYSMODULE_AUDIO);
    if (audioInit() != 0) return;
    audioPortParam p;
    memset(&p, 0, sizeof p);
    p.numChannels = AUDIO_PORT_2CH;
    p.numBlocks = AUDIO_BLOCK_8;
    p.attrib = 0x1000; /* AUDIO_PORT_INITLEVEL */
    p.level = 1.0f;
    if (audioPortOpen(&p, &g_port) != 0) return;
    audioGetPortConfig(g_port, &g_cfg);
    if (audioCreateNotifyEventQueue(&g_q, &g_key) != 0) return;
    audioSetNotifyEventQueue(g_key);
    audioPortStart(g_port);
    g_quit = 0;
    g_started = 1;
    sysThreadCreate(&g_thr, audio_thread, NULL, 1000, 0x10000, THREAD_JOINABLE, "tr2_audio");
}

void audio_term(void) {
    if (!g_started) return;
    g_quit = 1;
    u64 ret = 0;
    sysThreadJoin(g_thr, &ret);
    audioPortStop(g_port);
    audioRemoveNotifyEventQueue(g_key);
    audioPortClose(g_port);
    sysEventQueueDestroy(g_q, 0);
    audioQuit();
    g_started = 0;
}

int snd_load(T2Snd *out, const char *rel_path) {
    memset(out, 0, sizeof *out);
    char path[256];
    snprintf(path, sizeof path, "%s/%s", DATA_ROOT, rel_path);
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    u32 hdr[3];
    if (fread(hdr, 4, 3, f) != 3 || memcmp(&hdr[0], "T2SN", 4) != 0) {
        fclose(f);
        return 0;
    }
    u32 rate = hdr[1], frames = hdr[2];
    if (!frames || frames > 48000 * 30) { fclose(f); return 0; }
    out->pcm = (int16_t *)malloc((size_t)frames * 2);
    if (!out->pcm) { fclose(f); return 0; }
    if (fread(out->pcm, 2, frames, f) != frames) {
        free(out->pcm); out->pcm = NULL; fclose(f); return 0;
    }
    fclose(f);
    out->rate = rate;
    out->frames = frames;
    out->ok = 1;
    return 1;
}

void audio_play(const T2Snd *s, float vol, float pitch) {
    if (!g_started || !s || !s->ok) return;
    if (pitch < 0.25f) pitch = 0.25f;
    if (pitch > 3.0f) pitch = 3.0f;
    u32 step = (u32)(((double)s->rate / 48000.0) * (double)pitch * 65536.0);
    int iv = (int)(vol * 256.0f);
    if (iv < 1) iv = 1;
    if (iv > 256) iv = 256;
    for (int i = 0; i < MAX_VOICES; i++) {
        if (!g_voices[i].s) {
            g_voices[i].pos = 0;
            g_voices[i].step = step;
            g_voices[i].vol = iv;
            g_voices[i].s = s;
            return;
        }
    }
    g_voices[0].pos = 0;
    g_voices[0].step = step;
    g_voices[0].vol = iv;
    g_voices[0].s = s;
}
