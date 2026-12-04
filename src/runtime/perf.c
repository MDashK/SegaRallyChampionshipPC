/* perf.c - frame timing for the log (perf.h): frames a second, and of the
 * frame time the swap (the GPU finishing and the vertical blank), the 2D
 * (the game's software frame converted and uploaded), the frame pacer's
 * sleep and file reads; the rest is the game itself and its draw calls. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "rally.h"
#include "perf.h"
void rnd_perf_2d(uint64_t out[6]);   /* render.c */

#define PERIOD_US 5000000ull

static int s_on = -1;
static uint64_t s_t[PERF_N], s_start, s_last, s_max;
static unsigned s_frames, s_draws, s_tris, s_ups, s_upmax;
static uint64_t s_uptex;
static int s_gl_depth, s_gl_prev;

volatile int g_perf_phase;
#define PS_N 4096
static struct { uint32_t key; unsigned n; } s_ps[PS_N], s_ps_copy[PS_N];
static volatile unsigned s_ph[PH_N];

void ret_ring_dump(void);   /* rt_core.c */
static void samples_dump(void);

void perf_sample(uint32_t func)
{
    int ph = g_perf_phase;
    uint32_t i;
    {   /* no frame for 3 s outside the file reads: the game is stuck - where
         * (from this thread: the game's is busy in a loop) */
        static uint64_t told;
        uint64_t now = plat_time_us(), last = s_last;   /* written by the game's thread: read once */
        if (last && now > last && now - last > 3000000 && ph != PH_FILE && now - told > 5000000) {
            static int n;
            told = now;
            if (n++ < 4) {
                rt_log("hang: no frame for %u ms, in 0x%08X, game mode %u, dispatch 0x%X, state 0x%08X, esp %08X\n",
                       (unsigned)((now - last) / 1000), func, MEM32(IMG(0x005747D8u)), MEM32(IMG(0x0084D570u)),
                       rally_va(MEM32(IMG(0x00A4B11Cu))), g_esp);
                samples_dump();
                if (n == 1) ret_ring_dump();
            }
        }
    }
    if (ph < 0 || ph >= PH_N) ph = 0;
    s_ph[ph]++;
    if (ph != PH_GAME && ph != PH_3D && ph != PH_D3D && ph != PH_GL) return;
    i = (func * 2654435761u) & (PS_N - 1);
    while (s_ps[i].n && s_ps[i].key != func) i = (i + 1) & (PS_N - 1);
    s_ps[i].key = func;
    s_ps[i].n++;
}

static int ps_cmp(const void *a, const void *b)
{
    return (int)((const unsigned *)b)[1] - (int)((const unsigned *)a)[1];
}

/* the samples since the last time: phases, then the busiest lifted functions */
void perf_samples_now(void) { samples_dump(); }

static void samples_dump(void)
{
    static const char *const name[PH_N] = { "game", "3D", "2D", "swap", "sleep", "files", "d3d", "gl" };
    unsigned total = 0, ph[PH_N], i;
    char line[1024];
    int n = 0;
    for (i = 0; i < PH_N; i++) { ph[i] = s_ph[i]; s_ph[i] = 0; total += ph[i]; }
    if (!total) return;
    memcpy(s_ps_copy, s_ps, sizeof s_ps);
    memset(s_ps, 0, sizeof s_ps);
    n += snprintf(line + n, sizeof line - n, "samples: %u;", total);
    for (i = 0; i < PH_N; i++) n += snprintf(line + n, sizeof line - n, " %s %u%%", name[i], ph[i] * 100 / total);
    qsort(s_ps_copy, PS_N, sizeof s_ps_copy[0], ps_cmp);
    n += snprintf(line + n, sizeof line - n, "; game+3D+d3d+gl by function:");
    for (i = 0; i < 16 && s_ps_copy[i].n && n < (int)sizeof line - 32; i++)
        n += snprintf(line + n, sizeof line - n, " %08X %.1f%%", s_ps_copy[i].key, s_ps_copy[i].n * 100.0 / total);
    rt_log("perf %s\n", line);
}

static int on(void)
{
    if (s_on < 0) {
#if defined(RALLY_CONSOLE)
        s_on = 1;
#else
        s_on = getenv("RALLY_PERF") != NULL;
#endif
    }
    return s_on;
}

void perf_add(int what, uint64_t us)
{
    if (what >= 0 && what < PERF_N) s_t[what] += us;
}

void perf_draw(int tris)
{
    s_draws++;
    s_tris += (unsigned)tris;
}

void perf_upload(int w, int h)
{
    s_ups++;
    s_uptex += (uint64_t)w * (uint64_t)h;
    if ((unsigned)(w > h ? w : h) > s_upmax) s_upmax = (unsigned)(w > h ? w : h);
}

/* The renderer's time ("3D") is not clocked: it is entered for each of the
 * game's draws (~1200 a frame in a race) and the clock is a system call on
 * the Vita (perf_frame logs its cost). Its share of the samples gives it. */
#if defined(RALLY_CONSOLE)
void perf_gl_begin(void)
{
    if (s_gl_depth++ == 0) { s_gl_prev = g_perf_phase; g_perf_phase = PH_3D; }
}

void perf_gl_end(void)
{
    if (s_gl_depth > 0 && --s_gl_depth == 0) g_perf_phase = s_gl_prev;
}
#else   /* a cheap clock: timed (the samples only run with RALLY_SAMPLE) */
static uint64_t s_gl_t0;
void perf_gl_begin(void)
{
    if (s_gl_depth++ == 0) { s_gl_t0 = plat_time_us(); s_gl_prev = g_perf_phase; g_perf_phase = PH_3D; }
}

void perf_gl_end(void)
{
    if (s_gl_depth > 0 && --s_gl_depth == 0) { s_t[PERF_GL] += plat_time_us() - s_gl_t0; g_perf_phase = s_gl_prev; }
}
#endif

void perf_frame(void)
{
    uint64_t now = plat_time_us();
    if (!on()) return;
    if (!s_start) {
        uint64_t t0 = plat_time_us(), t1;
        int i;
        for (i = 0; i < 2000; i++) (void)plat_time_us();
        t1 = plat_time_us();
        rt_log("perf: the clock costs %.2f us a call\n", (double)(t1 - t0) / 2000.0);
        s_start = s_last = plat_time_us();
        return;
    }
    if (now - s_last > s_max) s_max = now - s_last;
    if (now - s_last > 150000) {   /* a long frame: when (the stalls the averages hide) */
        static unsigned n;
        if (n++ < 300) rt_log("perf: a %u ms frame at %u ms, mode %u\n", (unsigned)((now - s_last) / 1000),
                              (unsigned)(now / 1000), MEM32(IMG(0x005747D8u)));
    }
    s_last = now;
    s_frames++;
    if (now - s_start >= PERIOD_US) {
        double span = (double)(now - s_start), f = s_frames ? (double)s_frames : 1.0;
        double rest;
        {   /* the renderer: its share of this period's samples */
            unsigned tot = 0, k;
            for (k = 0; k < PH_N; k++) tot += s_ph[k];
            if (tot) s_t[PERF_GL] = (uint64_t)(span * (s_ph[PH_3D] + s_ph[PH_GL]) / tot);
        }
        rest = span - (double)(s_t[PERF_SWAP] + s_t[PERF_2D] + s_t[PERF_SLEEP] + s_t[PERF_FILE] + s_t[PERF_GL]);
        rt_log("perf: mode %u, %.1f fps, frame %.1f ms (max %.1f): game %.1f, 3D %.1f, swap %.1f, 2D %.1f, sleep %.1f, files %.1f;"
               " %u draws, %u triangles, %.1f texture uploads (%u texels, largest %u) a frame\n",
               MEM32(IMG(0x005747D8u)), f * 1e6 / span, span / f / 1000, s_max / 1000.0, rest / f / 1000,
               s_t[PERF_GL] / f / 1000, s_t[PERF_SWAP] / f / 1000, s_t[PERF_2D] / f / 1000, s_t[PERF_SLEEP] / f / 1000,
               s_t[PERF_FILE] / f / 1000, (unsigned)(s_draws / f), (unsigned)(s_tris / f), s_ups / f,
               (unsigned)(s_uptex / f), s_upmax);
        {
            unsigned heap, vram, ram;
            plat_mem_info(&heap, &vram, &ram);
            rt_log("perf mem: heap %u KB in use, free VRAM %u KB, free RAM pool %u KB\n", heap, vram, ram);
        }
        {   /* the 2D split: 3D batches sent first, conversion, quads */
            uint64_t t2[6];
            rnd_perf_2d(t2);
            rt_log("perf 2d: flush %.1f, convert %.1f (texture memory %.1f, cell scan %.1f), quads %.1f ms a frame;"
                   " %u overlay cells with pixels\n", t2[0] / f / 1000, t2[1] / f / 1000, t2[5] / f / 1000,
                   t2[3] / f / 1000, t2[2] / f / 1000, (unsigned)(t2[4] / f));
        }
        samples_dump();
        s_start = now;
        s_frames = s_draws = s_tris = s_ups = s_upmax = 0;
        s_uptex = 0;
        s_max = 0;
        for (int i = 0; i < PERF_N; i++) s_t[i] = 0;
    }
}
