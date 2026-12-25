// Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
// Two guest sound outputs on one device, through the entry points a game uses.
//
// Unity opens an OpenSL ES player for its own mixer and Wwise opens an AAudio
// stream for the game's sound; Pistol Whip runs both at once. The device here is
// a thread that calls the render callback in real time, so nothing is audible
// and the output can be checked sample by sample.
#include <AudioToolbox/AudioToolbox.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "kl_aaudio.h"
#include "kl_opensl.h"

// ---- what the sound files need from the rest of the runtime ----
void kl_thread_init(void) {}
void kl_fatal_prepare(void) {}
void *kl_named_stub(const char *name, void *fn) { (void)name; return fn; }
int kl_env_on(const char *n, int d) { const char *v = getenv(n); return v ? atoi(v) : d; }
int kl_env_int(const char *n, int d) { const char *v = getenv(n); return v ? atoi(v) : d; }
const char *kl_env_str(const char *n, const char *d) { const char *v = getenv(n); return v ? v : d; }

// ---- the device: kl_audio.c is compiled with these names in place of Apple's ----
enum { RATE = 48000, PERIOD = 512, SECONDS = 30 };
static AURenderCallbackStruct g_cb;
static unsigned g_ch;
static _Atomic int g_run;
static pthread_t g_dev;
static float g_out[RATE * SECONDS];          // left channel of everything played
static _Atomic size_t g_n;

static uint64_t now(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
static void *device(void *x) {
    (void)x;
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
    uint64_t next = now();
    float buf[PERIOD * 2];
    while (g_run) {
        AudioBufferList io = {1, {{g_ch, (UInt32)(PERIOD * g_ch * 4), buf}}};
        AudioUnitRenderActionFlags f = 0;
        AudioTimeStamp ts = {0};
        g_cb.inputProc(g_cb.inputProcRefCon, &f, &ts, 0, PERIOD, &io);
        size_t n = g_n;
        for (int i = 0; i < PERIOD && n < sizeof g_out / 4; i++) g_out[n++] = buf[i * g_ch];
        g_n = n;
        next += 1000000000ull * PERIOD / RATE;
        uint64_t t = now();
        if (next > t) usleep((useconds_t)((next - t) / 1000));
    }
    return NULL;
}
AudioComponent fake_FindNext(AudioComponent c, const AudioComponentDescription *d) { (void)c; (void)d; return (AudioComponent)&g_cb; }
OSStatus fake_New(AudioComponent c, AudioComponentInstance *u) { (void)c; *u = (AudioComponentInstance)&g_cb; return noErr; }
OSStatus fake_Dispose(AudioComponentInstance u) { (void)u; return noErr; }
OSStatus fake_Init(AudioUnit u) { (void)u; return noErr; }
OSStatus fake_Uninit(AudioUnit u) { (void)u; return noErr; }
OSStatus fake_Render(AudioUnit u, AudioUnitRenderActionFlags *f, const AudioTimeStamp *t, UInt32 b, UInt32 n, AudioBufferList *l) {
    (void)u; (void)f; (void)t; (void)b; (void)n; (void)l; return -1; }
OSStatus fake_Get(AudioUnit u, AudioUnitPropertyID id, AudioUnitScope s, AudioUnitElement e, void *out, UInt32 *sz) {
    (void)u; (void)s; (void)e; (void)sz;
    if (id != kAudioUnitProperty_StreamFormat) return -1;
    ((AudioStreamBasicDescription *)out)->mSampleRate = RATE;
    return noErr;
}
OSStatus fake_Set(AudioUnit u, AudioUnitPropertyID id, AudioUnitScope s, AudioUnitElement e, const void *in, UInt32 sz) {
    (void)u; (void)s; (void)e; (void)sz;
    if (id == kAudioUnitProperty_StreamFormat) g_ch = ((const AudioStreamBasicDescription *)in)->mChannelsPerFrame;
    if (id == kAudioUnitProperty_SetRenderCallback) g_cb = *(const AURenderCallbackStruct *)in;
    return noErr;
}
OSStatus fake_Start(AudioUnit u) { (void)u; if (!g_run) { g_run = 1; pthread_create(&g_dev, NULL, device, NULL); } return noErr; }
OSStatus fake_Stop(AudioUnit u) { (void)u; if (g_run) { g_run = 0; pthread_join(g_dev, NULL); } return noErr; }

// ---- a guest's AAudio output ----
typedef struct { double hz, amp; uint64_t n; _Atomic unsigned long calls; } tone;
static int32_t aa_cb(void *s, void *user, void *data, int32_t frames) {
    (void)s;
    tone *t = user; int16_t *o = data;
    for (int i = 0; i < frames; i++, t->n++)
        o[2 * i] = o[2 * i + 1] = (int16_t)lrint(t->amp * 32767 * sin(2 * M_PI * t->hz * (double)t->n / RATE));
    t->calls++;
    return 0;
}
#define AA(ret, name, ...) ((ret (*)(__VA_ARGS__))kl_aaudio_lookup(#name))
static void *aa_open(tone *t) {
    void *b = NULL, *s = NULL;
    AA(int32_t, AAudio_createStreamBuilder, void **)(&b);
    AA(void, AAudioStreamBuilder_setFormat, void *, int32_t)(b, 1);
    AA(void, AAudioStreamBuilder_setChannelCount, void *, int32_t)(b, 2);
    AA(void, AAudioStreamBuilder_setSampleRate, void *, int32_t)(b, RATE);
    AA(void, AAudioStreamBuilder_setDataCallback, void *, void *, void *)(b, aa_cb, t);
    if (AA(int32_t, AAudioStreamBuilder_openStream, void *, void **)(b, &s)) abort();
    AA(int32_t, AAudioStreamBuilder_delete, void *)(b);
    AA(int32_t, AAudioStream_requestStart, void *)(s);
    return s;
}
static void aa_close(void *s) {
    AA(int32_t, AAudioStream_requestStop, void *)(s);
    AA(int32_t, AAudioStream_close, void *)(s);
}

// ---- a guest's OpenSL ES output: mono, 256-frame buffers, as Unity opens it ----
typedef void *const *const *itf;             // slot n of the vtable is (*o)[n]
#define SL(o, slot, ...) ((uint32_t (*)(__VA_ARGS__))(*(void **const *)(o))[slot])
typedef struct { void *obj, *play, *bq; tone t; unsigned rate; int16_t buf[4][256]; int k; } sl_out;
static void sl_fill(sl_out *p) {
    int16_t *b = p->buf[p->k++ & 3];
    for (int i = 0; i < 256; i++, p->t.n++)
        b[i] = (int16_t)lrint(p->t.amp * 32767 * sin(2 * M_PI * p->t.hz * (double)p->t.n / p->rate));
    SL(p->bq, 0, void *, const void *, uint32_t)(p->bq, b, sizeof p->buf[0]);
}
static void sl_cb(void *bq, void *ctx) { (void)bq; sl_out *p = ctx; p->t.calls++; sl_fill(p); }
static void sl_open(sl_out *p) {
    static void *engine, *itf_engine;
    void *id;
    if (!engine) {
        ((uint32_t (*)(void **, uint32_t, void *, uint32_t, void *, void *))kl_opensl_sym("slCreateEngine"))(&engine, 0, 0, 0, 0, 0);
        id = *(void **)kl_opensl_sym("SL_IID_ENGINE");
        SL(engine, 3, void *, void *, void *)(engine, id, &itf_engine);
    }
    uint32_t pcm[7] = {2, 1, p->rate * 1000, 16, 16, 4, 2};
    void *src[2] = {NULL, pcm};
    SL(itf_engine, 2, void *, void **, void *, void *, uint32_t, void *, void *)(itf_engine, &p->obj, src, NULL, 0, NULL, NULL);
    SL(p->obj, 0, void *, uint32_t)(p->obj, 0);
    id = *(void **)kl_opensl_sym("SL_IID_PLAY");
    SL(p->obj, 3, void *, void *, void *)(p->obj, id, &p->play);
    id = *(void **)kl_opensl_sym("SL_IID_ANDROIDSIMPLEBUFFERQUEUE");
    SL(p->obj, 3, void *, void *, void *)(p->obj, id, &p->bq);
    SL(p->bq, 3, void *, void *, void *)(p->bq, sl_cb, p);
    sl_fill(p); sl_fill(p);
    SL(p->play, 0, void *, uint32_t)(p->play, 3);
}
static void sl_close(sl_out *p) {
    SL(p->play, 0, void *, uint32_t)(p->play, 1);
    ((void (*)(void *))(*(void **const *)p->obj)[6])(p->obj);
}

// ---- measuring ----
static int g_fail;
static void expect(int ok, const char *what, double got) {
    printf("%s  %s (%.3f)\n", ok ? "ok  " : "FAIL", what, got);
    if (!ok) g_fail = 1;
}
static double level(size_t from, size_t to, double hz) {     // amplitude of one tone
    double s = 0, c = 0;
    for (size_t i = from; i < to; i++) {
        double w = 0.5 - 0.5 * cos(2 * M_PI * (double)(i - from) / (double)(to - from));
        s += w * g_out[i] * sin(2 * M_PI * hz * (double)i / RATE);
        c += w * g_out[i] * cos(2 * M_PI * hz * (double)i / RATE);
    }
    return 4 * sqrt(s * s + c * c) / (double)(to - from);
}
// A sine obeys x[n+1] = 2cos(w)x[n] - x[n-1]; a break in it does not.
static int breaks(size_t from, size_t to, double hz) {
    double k = 2 * cos(2 * M_PI * hz / RATE);
    int n = 0;
    size_t last = 0;
    for (size_t i = from + 1; i + 1 < to; i++)
        if (fabs(g_out[i + 1] - k * g_out[i] + g_out[i - 1]) > 0.002 && (!last || i - last > 64)) { n++; last = i; }
    return n;
}
static size_t settle(void) { usleep(400000); return g_n; }

int main(void) {
    sl_out unity = {.rate = RATE};                           // silent, as in Pistol Whip
    tone wwise = {.hz = 500, .amp = 0.4};
    sl_open(&unity);
    usleep(200000);

    void *s = aa_open(&wwise);
    size_t a = settle();
    unsigned long c0 = wwise.calls, u0 = unity.t.calls;
    uint64_t t0 = now();
    usleep(3000000);
    double secs = (double)(now() - t0) / 1e9;
    size_t b = g_n;
    double wr = (double)(wwise.calls - c0) * 240 / secs / RATE, ur = (double)(unity.t.calls - u0) * 256 / secs / RATE;
    expect(wr > 0.97 && wr < 1.03, "the game's sound is asked for at playing speed", wr);
    expect(ur > 0.97 && ur < 1.03, "a mono output runs at playing speed", ur);
    int br = breaks(a, b, 500);
    expect(br == 0, "no breaks in the game's sound", br);

    // Closing and reopening one output must not take the other's device away.
    sl_out other = {.rate = 44100, .t = {.hz = 900, .amp = 0.2}};
    sl_open(&other);
    a = settle(); usleep(1000000); b = g_n;
    double l1 = level(a, b, 500), l2 = level(a, b, 900);
    expect(fabs(l1 - 0.4) < 0.01, "both outputs are heard: the first", l1);
    expect(fabs(l2 - 0.2) < 0.01, "both outputs are heard: the second, at another rate", l2);
    aa_close(s);
    a = settle(); usleep(1000000); b = g_n;
    expect(b - a > RATE * 9 / 10, "the device stays open when one output closes", (double)(b - a) / RATE);
    expect(breaks(a, b, 900) == 0, "the other output plays on without breaks", breaks(a, b, 900));
    expect(level(a, b, 500) < 0.001, "a closed output is no longer heard", level(a, b, 500));

    // More opens than there are places for outputs, had closed ones kept theirs.
    for (int i = 0; i < 12; i++) { s = aa_open(&wwise); usleep(20000); if (i < 11) aa_close(s); }
    sl_close(&other);
    a = settle(); usleep(1000000); b = g_n;
    expect(breaks(a, b, 500) == 0 && fabs(level(a, b, 500) - 0.4) < 0.01, "sound survives repeated reopening", breaks(a, b, 500));
    aa_close(s);
    sl_close(&unity);
    expect(!g_run, "the device closes with the last output", g_run);
    puts(g_fail ? "audio streams: FAILED" : "audio streams: OK");
    return g_fail;
}
