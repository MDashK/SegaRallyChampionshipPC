/* trace_prof.c - per-frame call counts (RALLY_TRACE builds only).
 *
 * With -DRALLY_TRACE=ON every lifted function entry calls recomp_trace_enter.
 * RALLY_CALLPROF=N: in a race (game mode 3), every Nth frame log how often
 * each function ran during that frame, and from which return addresses the
 * SH-2 divider emulation (0x460720..0x461FFF) was called - to find the
 * course renderer in the translated Saturn code. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "rally.h"

#ifdef RECOMP_TRACE
#define TP_N 16384
static uint32_t s_key[TP_N], s_cnt[TP_N], s_rkey[TP_N], s_rcnt[TP_N];
static int s_on = -1, s_active;
static unsigned s_frame;

static void add(uint32_t *k, uint32_t *c, uint32_t key)
{
    uint32_t i = (key * 2654435761u) & (TP_N - 1);
    while (c[i] && k[i] != key) i = (i + 1) & (TP_N - 1);
    k[i] = key;
    c[i]++;
}

uint32_t g_enter_trace[RECOMP_ENTER_SIZE];
uint32_t g_enter_idx;
void recomp_trace_enter(uint32_t va)
{
    if (!s_active) return;
    add(s_key, s_cnt, va);
    if (va == 0x004D29C4u || va == 0x00456AE4u || va == 0x004BD5DCu || va == 0x004D2DFCu)
        add(s_rkey, s_rcnt, (va & 0xFFFu) << 20 | (rally_va(MEM32(g_esp)) & 0xFFFFFu));
}

static void dump(const char *what, uint32_t *k, uint32_t *c, int top)
{
    int i, j;
    rt_log("callprof %s (frame %u):", what, s_frame);
    for (j = 0; j < top; j++) {
        int best = -1;
        for (i = 0; i < TP_N; i++) if (c[i] && (best < 0 || c[i] > c[best])) best = i;
        if (best < 0) break;
        rt_log(" %08X:%u", k[best], c[best]);
        c[best] = 0;
    }
    rt_log("\n");
}

/* each presented frame (dx_ddraw present) */
void rally_trace_frame(void)
{
    static int every;
    if (s_on < 0) {
        const char *e = getenv("RALLY_CALLPROF");
        every = e ? atoi(e) : 0;
        s_on = every > 0;
    }
    if (!s_on) return;
    s_frame++;
    if (s_active) {
        s_active = 0;
        dump("functions", s_key, s_cnt, 80);
        dump("callers (fff:ra)", s_rkey, s_rcnt, 60);
        memset(s_key, 0, sizeof s_key); memset(s_cnt, 0, sizeof s_cnt);
        memset(s_rkey, 0, sizeof s_rkey); memset(s_rcnt, 0, sizeof s_rcnt);
    }
    {   /* a race, or the attract demo's (mode 1) */
        uint32_t m = MEM32(IMG(0x005747D8u));
        if ((m == 3 || m == 1) && s_frame % (unsigned)every == 0) s_active = 1;
    }
}
#else
void rally_trace_frame(void) {}
#endif
