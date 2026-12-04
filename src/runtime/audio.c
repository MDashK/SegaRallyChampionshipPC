/* audio.c - the mixer behind DirectSound and the CD-audio (MP3) emulation.
 * (After the Daytona USA Deluxe port's mixer.) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#define DR_MP3_IMPLEMENTATION
#include "dr_mp3.h"
#include "audio.h"
#include "rally.h"

#define OUT_RATE 44100
#define MUSIC_GAIN 200   /* /256: headroom for the effects (the rips are mastered loud) */
int g_bgm_volume = 100, g_sfx_volume = 100;   /* % (the port menu) */
static int s_bgm_gain, s_sfx_gain;           /* /256, set per mix */

static AVoice *s_voices;
static drmp3 s_mp3;
static int s_mp3_open;
static int s_fade_total, s_fade_left;   /* frames: a fade-out in progress (audio_music_fade_out) */
static int s_music_paused;               /* stopped where it was (audio_music_pause) */
static uint8_t *s_mp3_mem;
static volatile int s_mp3_ended;
static void (*s_on_end)(void);

void audio_lock(void) { plat_audio_lock(); }
void audio_unlock(void) { plat_audio_unlock(); }

void audio_voice_add(AVoice *v)
{
    AVoice *p;
    audio_lock();
    for (p = s_voices; p; p = p->next) if (p == v) break;
    if (!p) { v->next = s_voices; s_voices = v; }
    audio_unlock();
}

void audio_voice_remove(AVoice *v)
{
    AVoice **pp;
    audio_lock();
    for (pp = &s_voices; *pp; pp = &(*pp)->next)
        if (*pp == v) { *pp = v->next; break; }
    audio_unlock();
}

static int clamp16(int x) { return x < -32768 ? -32768 : x > 32767 ? 32767 : x; }

/* above the knee the sum is rounded off towards full scale instead of clipped */
#define LIM_KNEE 22000
static int soft_limit(int x)
{
    int a = x < 0 ? -x : x;
    double t, y;
    if (a <= LIM_KNEE) return x;
    t = (double)(a - LIM_KNEE) / (32767 - LIM_KNEE);
    y = t < 3.0 ? t * (27.0 + t * t) / (27.0 + 9.0 * t * t) : 1.0;   /* tanh */
    a = LIM_KNEE + (int)(y * (32767 - LIM_KNEE));
    return x < 0 ? -a : a;
}

static void mix_voice(AVoice *v, int *acc, int frames)
{
    uint32_t step = (uint32_t)(((uint64_t)v->freq << 16) / OUT_RATE);
    uint32_t bpf = (uint32_t)(v->bits / 8 * v->channels);
    uint32_t nframes = bpf ? v->len / bpf : 0;
    int i;
    if (!nframes || !v->data) { v->playing = 0; return; }
    for (i = 0; i < frames; i++) {
        uint32_t f = (uint32_t)(v->pos >> 16), f2;
        int l, r, l2, r2, t;
        if (f >= nframes) {
            if (!v->looping) { v->playing = 0; v->pos = 0; return; }
            v->pos -= (uint64_t)nframes << 16;
            f = (uint32_t)(v->pos >> 16);
            if (f >= nframes) { v->pos = 0; f = 0; }
        }
        f2 = f + 1 < nframes ? f + 1 : (v->looping ? 0 : f);
        t = (int)((v->pos >> 4) & 0xFFF);
        if (v->bits == 16) {
            const int16_t *s = (const int16_t *)(v->data + f * bpf), *s2 = (const int16_t *)(v->data + f2 * bpf);
            l = s[0]; l2 = s2[0];
            r = v->channels > 1 ? s[1] : l;
            r2 = v->channels > 1 ? s2[1] : l2;
        } else {
            const uint8_t *s = v->data + f * bpf, *s2 = v->data + f2 * bpf;
            l = ((int)s[0] - 128) << 8; l2 = ((int)s2[0] - 128) << 8;
            r = v->channels > 1 ? ((int)s[1] - 128) << 8 : l;
            r2 = v->channels > 1 ? ((int)s2[1] - 128) << 8 : l2;
        }
        l += (l2 - l) * t >> 12;
        r += (r2 - r) * t >> 12;
        acc[i * 2] += (l * v->lvol >> 8) * s_sfx_gain >> 8;
        acc[i * 2 + 1] += (r * v->rvol >> 8) * s_sfx_gain >> 8;
        v->pos += step;
    }
}

static void mix_music(int *acc, int frames)
{
    int16_t buf[2048 * 2];
    int done = 0;
    if (!s_mp3_open || s_music_paused) return;
    while (done < frames) {
        int want = frames - done, got, i, ch = (int)s_mp3.channels;
        if (want > 2048 / (ch > 1 ? 1 : 1)) want = 2048;
        got = (int)drmp3_read_pcm_frames_s16(&s_mp3, (drmp3_uint64)want, buf);
        if (got <= 0) {
            drmp3_uninit(&s_mp3);
            s_mp3_open = 0;
            s_mp3_ended = 1;
            return;
        }
        for (i = 0; i < got; i++) {
            int l = buf[i * ch], r = ch > 1 ? buf[i * ch + 1] : l, g = s_bgm_gain;
            if (s_fade_total) {
                /* equal power, cos(pi/2 * time gone): a linear fall in
                 * amplitude sounds over in half its length, and the square
                 * root of the time left kept it loud to the end and then
                 * dropped it (-10 dB at 90%); this one tails off (-16 dB) */
                static uint8_t gain[257];
                if (!gain[256]) { int k; for (k = 0; k <= 256; k++) gain[k] = (uint8_t)(255.0 * cos(1.5707963 * (256 - k) / 256.0) + 0.5); }
                g = g * gain[(int)((int64_t)s_fade_left * 256 / s_fade_total)] / 255;
                if (s_fade_left > 0) s_fade_left--;
            }
            acc[(done + i) * 2] += l * g >> 8;
            acc[(done + i) * 2 + 1] += r * g >> 8;
        }
        done += got;
        if (s_fade_total && s_fade_left <= 0) {   /* faded out: done with this track */
            drmp3_uninit(&s_mp3);
            s_mp3_open = 0;
            s_fade_total = 0;
            return;
        }
    }
}

static void audio_cb(int16_t *out, int frames)
{
    static int acc[4096 * 2];
    AVoice *v;
    int i;
    if (frames > 4096) frames = 4096;
    memset(acc, 0, sizeof(int) * 2 * (size_t)frames);
    s_bgm_gain = MUSIC_GAIN * g_bgm_volume / 100;
    s_sfx_gain = 256 * g_sfx_volume / 100;
    for (v = s_voices; v; v = v->next) if (v->playing) mix_voice(v, acc, frames);
    mix_music(acc, frames);
    for (i = 0; i < frames * 2; i++) out[i] = (int16_t)clamp16(soft_limit(acc[i]));
}

void audio_init(void)
{
    static int done;
    if (done) return;
    done = 1;
    plat_audio_start(audio_cb);
}

void audio_update(void)
{
    if (s_mp3_ended) {
        void (*cb)(void) = s_on_end;
        s_mp3_ended = 0;
        s_on_end = NULL;
        if (cb) cb();
    }
}

static uint8_t *load_file(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    uint8_t *buf;
    long n;
    if (!f) return NULL;
    setvbuf(f, NULL, _IONBF, 0);
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    buf = n > 0 ? (uint8_t *)malloc((size_t)n) : NULL;
    if (buf && fread(buf, 1, (size_t)n, f) != (size_t)n) { free(buf); buf = NULL; }
    fclose(f);
    *len = (size_t)n;
    return buf;
}

/* The whole MP3 is read into memory on a background thread (a slow read
 * then never stalls the game or skips the music); it starts once it is in. */
struct music_req { char path[512]; int gen, wait_fade; void (*on_end)(void); };
static volatile int s_music_gen, s_music_pending;

static void music_load_job(void *p)
{
    struct music_req *r = (struct music_req *)p;
    size_t len = 0;
    uint64_t t0 = plat_time_us();
    uint8_t *mem = load_file(r->path, &len);
    rt_log("audio: %s read in %u ms (%u KB)\n", r->path, (unsigned)((plat_time_us() - t0) / 1000),
           (unsigned)(len / 1024));
    while (r->wait_fade) {      /* the last track fading out first */
        int fading;
        plat_audio_lock();
        fading = r->gen == s_music_gen && s_mp3_open && s_fade_total;
        plat_audio_unlock();
        if (!fading) break;
        plat_sleep_us(10000);
    }
    plat_audio_lock();
    if (r->gen != s_music_gen) {
        free(mem);
    } else {
        s_music_pending = 0;
        if (s_mp3_open) { drmp3_uninit(&s_mp3); s_mp3_open = 0; }
        free(s_mp3_mem);
        s_mp3_mem = mem;
        s_on_end = r->on_end;
        if (mem && drmp3_init_memory(&s_mp3, s_mp3_mem, len, NULL)) {
            s_mp3_open = 1;
            s_mp3_ended = 0;
            if (s_mp3.sampleRate != OUT_RATE)
                rt_log("audio: %s is %u Hz (expected 44100)\n", r->path, s_mp3.sampleRate);
        } else {
            free(s_mp3_mem);
            s_mp3_mem = NULL;
            s_mp3_ended = 1;   /* unreadable: report the end */
        }
    }
    plat_audio_unlock();
    free(r);
}

int audio_music_play(const char *path, void (*on_end)(void))
{
    struct music_req *r;
    FILE *f = fopen(path, "rb");
    if (!f) { rt_log("audio: no %s\n", path); return 0; }
    fclose(f);
    r = (struct music_req *)malloc(sizeof *r);
    if (!r) return 0;
    snprintf(r->path, sizeof r->path, "%s", path);
    r->on_end = on_end;
    r->wait_fade = 0;
    audio_lock();
    s_fade_total = s_fade_left = 0;
    s_music_paused = 0;
    if (s_mp3_open) { drmp3_uninit(&s_mp3); s_mp3_open = 0; }
    free(s_mp3_mem);
    s_mp3_mem = NULL;
    s_on_end = NULL;
    s_mp3_ended = 0;
    r->gen = ++s_music_gen;
    s_music_pending = 1;
    audio_unlock();
    plat_thread_start(music_load_job, r);
    return 1;
}

/* another track after the one playing has faded out over ms (a CD play
 * that changes the track with no stop before it, where a cut is abrupt) */
int audio_music_play_after_fade(const char *path, void (*on_end)(void), int ms)
{
    struct music_req *r;
    FILE *f;
    audio_lock();
    if (!s_mp3_open || s_music_paused || s_fade_total || ms <= 0) {
        audio_unlock();
        return audio_music_play(path, on_end);
    }
    audio_unlock();
    f = fopen(path, "rb");
    if (!f) { rt_log("audio: no %s\n", path); return 0; }
    fclose(f);
    r = (struct music_req *)malloc(sizeof *r);
    if (!r) return 0;
    snprintf(r->path, sizeof r->path, "%s", path);
    r->on_end = on_end;
    r->wait_fade = 1;
    audio_lock();
    s_fade_total = s_fade_left = OUT_RATE / 1000 * ms;
    s_on_end = NULL;
    s_mp3_ended = 0;
    r->gen = ++s_music_gen;
    s_music_pending = 1;
    audio_unlock();
    plat_thread_start(music_load_job, r);
    return 1;
}

/* the music stops where it is (the CD's stop, then a play without a start
 * position: the pause menu) and goes on from there with audio_music_resume */
void audio_music_pause(void)
{
    audio_lock();
    s_music_paused = 1;
    audio_unlock();
}

int audio_music_resume(void)
{
    int ok;
    audio_lock();
    ok = s_music_paused && (s_mp3_open || s_music_pending);
    s_music_paused = 0;
    audio_unlock();
    return ok;
}

/* the music goes quiet over ms, then stops (no end notification) */
void audio_music_fade_out(int ms)
{
    audio_lock();
    s_music_gen++;
    s_music_pending = 0;
    s_on_end = NULL;
    s_mp3_ended = 0;
    s_music_paused = 0;
    if (s_mp3_open && ms > 0) s_fade_total = s_fade_left = OUT_RATE / 1000 * ms;
    else if (s_mp3_open) { drmp3_uninit(&s_mp3); s_mp3_open = 0; }
    audio_unlock();
}

void audio_music_stop(void)
{
    audio_lock();
    s_fade_total = s_fade_left = 0;
    s_music_paused = 0;
    s_music_gen++;
    s_music_pending = 0;
    if (s_mp3_open) { drmp3_uninit(&s_mp3); s_mp3_open = 0; }
    free(s_mp3_mem);
    s_mp3_mem = NULL;
    s_on_end = NULL;
    s_mp3_ended = 0;
    audio_unlock();
}

int audio_music_busy(void) { return ((s_mp3_open && !s_fade_total) || s_music_pending) && !s_music_paused; }
