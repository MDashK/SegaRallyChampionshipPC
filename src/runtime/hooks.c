/* hooks.c - functions of the game replaced by the port (tools/run_lift.py HOOKS).
 *
 * A hook runs with the lifted ABI: arguments at ARG(n), result in g_eax, and
 * it pops its own return address (SHIM_RET_CDECL) as the lifted `ret` would.
 */
#include <stdlib.h>
#include "rally.h"
#include "port.h"
#include "perf.h"

/* Game globals used here (addresses in RALLYD3D.EXE; docs/RECON.md). */
#define G32(va)            MEM32(IMG(va))
#define GAME_RATE_MODE     0x0083D4C0u  /* menu frame rate: 0 off, else index into 0x6388f0 */
#define GAME_RATE_INDEX    0x006388F0u  /* byte table: mode -> period index */
#define GAME_PERIOD_MS     0x00521108u  /* int[4]: 0, 17, 33, 50 ms */
#define GAME_DRAW_FRAME    0x005A6B38u  /* 1: render this frame, 0: skip drawing */
#define GAME_SKIP_LEVEL    0x0063894Cu  /* the original pacer's adaptive skip level */

/* ---------------------------------------------------------------------------
 * Frame pacer (replaces 0x005074A0).
 *
 * Original: returns 1 ("not yet") while less than the period has passed since
 * the last frame, measured with timeGetTime, so the message loop spins at
 * 100% CPU; every 2-20 frames it compares the real time with the expected
 * one and moves an adaptive frameskip level (0..7). Above level 0 it never
 * waits at all. With the 15.6 ms Windows timer the level flips between 0
 * and 1, and at level 1 the game runs unthrottled: on a modern PC that is
 * bursts at many times the intended speed, then slow frames - the speed-up
 * and stutter the PC version is known for.
 *
 * Here: a deadline clock in microseconds. Returns 1 (and sleeps) while the
 * next frame is not due, 0 when it is. When the host falls behind (the Vita
 * on a heavy scene) a frame's drawing is skipped, at most two in a row, so
 * the game logic keeps its speed; a long stall (loading) restarts the clock
 * instead of fast-forwarding.
 * ------------------------------------------------------------------------- */
static uint64_t s_deadline;
static int s_skipped;

static uint32_t period_us(void)
{
    uint32_t mode = G32(GAME_RATE_MODE);
    uint32_t idx = mode < 8 ? MEM8(IMG(GAME_RATE_INDEX) + mode) : 2;
    switch (idx) {
    case 1:  return 16667;     /* 60 Hz */
    case 3:  return 50000;     /* 20 Hz */
    default: return 33333;     /* 30 Hz, the game's default */
    }
}

uint32_t dd_flip_count(void);          /* dx_ddraw.c */
uint64_t dd_loading_bar_time(void);    /* last GDI draw on the front buffer (the loading bar) */

void rally_hook_frame_pacer(void)
{
    static uint32_t flips_at_run;
    static int ran;
    uint64_t now = plat_time_us();
    uint32_t period = period_us();

    /* Loading: the game loads one item per frame and shows nothing but the
     * progress bar (GDI on the front buffer, no Flip). Paced at 30 Hz that
     * is 33 ms per item, ~50 s at start-up, when each item takes ~1 ms: a
     * frame that showed nothing, while the loading bar is up, does not wait
     * for the next one. (Not every frame without a Flip: some menu screens
     * skip theirs, and their timers must keep the game's speed.) */
    if (menu_paused()) {                           /* the port menu is up: the game waits */
        plat_sleep_us(5000);
        perf_add(PERF_SLEEP, 5000);
        s_deadline = 0;
        g_eax = 1;
        SHIM_RET_CDECL();
        return;
    }
    if (ran && dd_flip_count() == flips_at_run && now - dd_loading_bar_time() < 500000) {
        flips_at_run = dd_flip_count();
        s_deadline = 0;                            /* restart the clock afterwards */
        G32(GAME_DRAW_FRAME) = 1;
        G32(GAME_SKIP_LEVEL) = 0;
        g_eax = 0;
        SHIM_RET_CDECL();
        return;
    }

    if (s_deadline == 0 || now > s_deadline + 8ull * period)
        s_deadline = now;                          /* first frame, or after a stall */
    if (now + 1500 < s_deadline) {
        uint64_t left = s_deadline - now;
        g_perf_phase = PH_SLEEP;
        plat_sleep_us((uint32_t)(left > 4000 ? 2000 : left - 1000));
        g_perf_phase = PH_GAME;
        perf_add(PERF_SLEEP, plat_time_us() - now);
        g_eax = 1;                                 /* not yet: back to the message loop */
        SHIM_RET_CDECL();
        return;
    }
    while (plat_time_us() < s_deadline)            /* the last ~1.5 ms: spin */
        ;
    if (s_deadline > now) perf_add(PERF_SLEEP, s_deadline - now);
    s_deadline += period;
    if (now > s_deadline && s_skipped < 2) {      /* a whole frame behind */
        G32(GAME_DRAW_FRAME) = 0;
        s_skipped++;
    } else {
        G32(GAME_DRAW_FRAME) = 1;
        s_skipped = 0;
    }
    G32(GAME_SKIP_LEVEL) = 0;
    flips_at_run = dd_flip_count();
    ran = 1;
    g_eax = 0;                                     /* run a frame */
    SHIM_RET_CDECL();
}

/* ---------------------------------------------------------------------------
 * Course blocks to draw (replaces 0x00456AE4, Saturn code).
 *
 * The course is a ring of 128 blocks. From the camera's block (+0xF0 of the
 * camera work area, SH-2 R14) a table per camera direction (0x456D90[+0xC4])
 * lists the blocks to draw as offsets: 0, -1, +1 .. +9 ahead (or behind,
 * driving backwards), ending in -1. A count precomputed per position (a
 * nibble of +0xF1) and a 1500-polygon budget cut it shorter. The list goes
 * to 0xA55204 (block pointers, room for 15), 0xA55240 (ring indices) and
 * the count to 0xA55100.
 *
 * The scenery objects (trees, people, signs) are kept for those blocks
 * only and read the same count and indices, so the original list is made
 * as it was. With a longer draw distance (port_draw_extra) the pointer list
 * carries on with more blocks in the table's direction, and only the course
 * renderer gets that longer count (run_lift.py patch at 0x46CDE8).
 * ------------------------------------------------------------------------- */
#define COURSE_LIST      0x00A55204u
#define COURSE_LIST_IDX  0x00A55240u
#define COURSE_LIST_N    0x00A55100u
#define COURSE_LIST_MAX  15
static uint32_t s_course_n, s_course_n_ext;

static uint32_t course_list(const int8_t *off, int n, uint32_t ring, uint32_t cur, uint32_t nib,
                            uint32_t budget, int with_idx, uint32_t *total)
{
    uint32_t count = 0;
    int i;
    *total = 0;
    for (i = 0; i < n; i++) {
        uint32_t idx = ((uint32_t)(int32_t)off[i] + cur) & 0x1FCu;
        uint32_t blk = MEM32(ring + idx);
        *total += MEM16(blk + 2);
        if (*total > budget) break;
        MEM32(IMG(COURSE_LIST) + 4u * count) = blk;
        if (with_idx) MEM8(IMG(COURSE_LIST_IDX) + count) = (uint8_t)(idx >> 2);
        count++;
        if (--nib == 0) break;                      /* (0 at the start: no limit, as the original) */
    }
    return count;
}

void rally_hook_course_blocks(void)
{
    uint32_t r14 = MEM32(IMG(0x005D8948u));
    int32_t r0 = (int16_t)MEM16(IMG(0x00A55982u));
    uint32_t ring, tab, cur, nib, total = 0, total_ext = 0;
    int8_t off[COURSE_LIST_MAX + 8];
    int n = 0, i, extra = port_draw_extra();
    if ((int16_t)MEM16(IMG(0x00A55960u)) == 10) r0 += 0x10;
    ring = MEM32(IMG(0x00456AC4u) + (uint32_t)r0);
    cur = (uint32_t)((int32_t)(int8_t)MEM8(r14 + 0xF0) << 2);
    tab = MEM32(IMG(0x00456D90u) + 4u * (uint32_t)(int32_t)(int8_t)MEM8(r14 + 0xC4));
    nib = MEM8(r14 + 0xF1);
    if (MEM8(tab)) nib >>= 4;
    nib &= 15;
    for (i = 1; n < COURSE_LIST_MAX; i++) {
        int8_t o = (int8_t)MEM8(tab + (uint32_t)i);
        if (o == -1) break;
        off[n++] = o;
    }
    s_course_n = s_course_n_ext = 0;
    if (extra > 0 && n >= 2 && off[n - 1] != 0) {   /* the longer list first, then the original over it */
        int m = n, step = off[n - 1] > 0 ? 4 : -4, k;
        for (k = 0; k < extra && m < COURSE_LIST_MAX; k++, m++) off[m] = (int8_t)(off[m - 1] + step);
        s_course_n_ext = course_list(off, m, ring, cur, nib ? nib + (uint32_t)extra : 0, rally_poly_budget(0x5DCu), 0, &total_ext);
    }
    s_course_n = course_list(off, n, ring, cur, nib, 0x5DCu, 1, &total);
    MEM16(IMG(COURSE_LIST_N)) = (uint16_t)s_course_n;
    {   /* RALLY_LOG_BUDGET=1: the list, once a second (debug) */
        static int on = -1;
        static uint64_t last;
        if (on < 0) on = getenv("RALLY_LOG_BUDGET") != NULL;
        if (on && plat_time_us() - last > 1000000) {
            last = plat_time_us();
            rt_log("course blocks: %u (%u polygons), drawn %u (%u polygons)\n", s_course_n, total, s_course_n_ext, total_ext);
        }
    }
    MEM32(IMG(0x005D88F8u)) = IMG(COURSE_LIST_N);   /* R0, R1 as the original leaves them */
    MEM32(IMG(0x005D88FCu)) = IMG(COURSE_LIST_N);
    SHIM_RET_CDECL();
}

/* The course renderer's block count (patches after the store before each
 * call of 0x4D29C4): the longer list when this frame has one. Its blocks
 * reach past the far plane (255.0 in the view blocks, +4), so for the
 * course alone the plane goes out with them; rally_course_drawn (after the
 * call) puts it back - the scenery objects use it too, and theirs are only
 * loaded so far (an object past it ran a stale function pointer). */
#define VIEW_FAR 0x00FF0000u
static const uint32_t s_view_blk[2] = { 0x00A7C500u, 0x00A7CD00u };
static uint32_t s_far_saved[2];
static int s_far_raised;
static uint32_t s_far_now = VIEW_FAR;

uint32_t rally_course_draw_count(uint32_t n)
{
    int b;
    if (n != s_course_n || s_course_n_ext <= n) return n;
    for (b = 0; b < 2; b++) {
        uint32_t f;
        if (!s_far_raised) s_far_saved[b] = MEM32(IMG(s_view_blk[b]) + 4);
        f = s_far_saved[b];
        if (f == VIEW_FAR) MEM32(IMG(s_view_blk[b]) + 4) = s_far_now = VIEW_FAR + 0x00300000u * (s_course_n_ext - n);   /* +48.0 a block */
    }
    s_far_raised = 1;
    return s_course_n_ext;
}

/* The depth sort (0x4D48D0) files a polygon under z >> 10 in tables sized
 * for z < 255.0 (patch on the shift at 0x4D48FC, before it: the value is
 * still z, 16.16), at most 8 polygons a slot (a full slot spills into the
 * next, then the polygon is dropped). While the far plane is raised, the
 * depths past 200.0 are squeezed into 200..255 - the same order, coarser
 * far away; nearer ones keep their slots, so the car, people and barriers
 * near the camera are not crowded out. */
#define DEPTH_KNEE 0x00C80000u   /* 200.0 */
uint32_t rally_depth_bucket(uint32_t z)
{
    if (!s_far_raised || s_far_now <= VIEW_FAR || z <= DEPTH_KNEE) return z;
    z = DEPTH_KNEE + (uint32_t)((uint64_t)(z - DEPTH_KNEE) * (VIEW_FAR - DEPTH_KNEE) / (s_far_now - DEPTH_KNEE));
    return z < VIEW_FAR ? z : VIEW_FAR - 0x800u;
}

void rally_course_drawn(void)
{
    int b;
    if (!s_far_raised) return;
    for (b = 0; b < 2; b++) MEM32(IMG(s_view_blk[b]) + 4) = s_far_saved[b];
    s_far_raised = 0;
}

/* ---------------------------------------------------------------------------
 * The command memory (0xA6B100, in 8-byte units) as the Saturn's VDP1 VRAM:
 * each of the two view blocks (0xA7C500 / 0xA7CD00, one per SH-2) draws
 * into its own window - commands from +0x88 up to +0x8A, gouraud tables
 * from +0x90 - set each frame (0x4D1E99 / 0x4D1F12): A 512..3040, B
 * 3072..5600, gouraud 5632 / 6144; from about 8198 on the memory holds
 * other data. Past its window a view draws nothing more, so with the longer
 * draw distance the windows are spread over the free part (patches after
 * those writes): A 512..4416, B 4448..7904, gouraud 7936 / 8064 (races
 * leave the gouraud tables unused: 128 units each is plenty).
 * ------------------------------------------------------------------------- */
void rally_cmd_window(int view)
{
    static const uint16_t wide[2][3] = { { 512, 4416, 7936 }, { 4448, 7904, 8064 } };
    static uint16_t orig_max[2];
    uint32_t r14 = MEM32(IMG(0x005D8948u));
    if (!orig_max[view]) orig_max[view] = MEM16(r14 + 0x8A);
    if (!port_draw_wide_windows()) {
        MEM16(r14 + 0x8A) = orig_max[view];
        return;                                      /* the game's own start and gouraud base stay */
    }
    MEM16(r14 + 0x88) = wide[view][0];
    MEM16(r14 + 0x8A) = wide[view][1];
    MEM16(r14 + 0x90) = wide[view][2];
}

/* The PC renderer keeps two words per quad (texture, blend) in an array at
 * 0x98ECF0 with room for 2048; the longer draw distance can pass that, so
 * the code that starts and walks it (0x463090 and the quad builders) uses
 * this one instead (run_lift.py patches). */
uint32_t g_rally_quad_state[8192 * 2];
