/* dx_ddraw.c - DirectDraw (IDirectDraw, IDirectDraw2, surfaces, palettes,
 * clippers) on memory surfaces.
 *
 * The game runs full screen: a primary surface with one back buffer, which
 * is also the Direct3D render target. Each frame it may write 2D into the
 * back buffer before the 3D (sky panorama blits, CPU copies), draw the 3D,
 * then write 2D over it (the HUD, by Lock and CPU writes). The 3D is drawn
 * with GL straight to the window; the back buffer's CPU pixels hold the 2D:
 *   - 2D written before the first 3D of a frame is drawn as the frame's
 *     background when the 3D starts (d3d_frame_start);
 *   - then the pixels are filled with a sentinel colour, and whatever the
 *     game writes over them is drawn over the 3D at Flip (sentinel =
 *     transparent);
 *   - a frame with no 3D at all is shown as it is (menus, loading screens).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "dx.h"
#include "win.h"
#include "render.h"
#include "port.h"

#define SENTINEL 0x0020u
uint16_t dd_sentinel(void) { return SENTINEL; }

typedef struct {
    Face dd1, dd2, d3d2;
    int refs;
} DDObj;

typedef struct {
    Face face;
    int refs;
    uint32_t hwnd;
} DDClip;

static vtbl_t s_vt_dd1, s_vt_dd2, s_vt_surf, s_vt_pal, s_vt_clip;
static int s_vt_ready;
static DDSurf *s_primary, *s_back;
static void primary_written(DDSurf *s);

DDSurf *dd_back_buffer(void) { return s_back; }

DDSurf *dd_surf(uint32_t p)
{
    Face *f = (Face *)(uintptr_t)p;
    if (!p) return NULL;
    return (DDSurf *)f->obj;
}

void dd_touch(DDSurf *s) { if (s) s->touched = 1; if (s && (s->caps & 0x1000)) s->tex_dirty = 1; }

/* ---- IUnknown helpers -------------------------------------------------------- */
#define IID_DD     "6C14DB80-A733-11CE-A521-0020AF0BE560"
#define IID_DD2    "B3A6F3E0-2B43-11CF-A2DE-00AA00B93356"
#define IID_DDS    "6C14DB81-A733-11CE-A521-0020AF0BE560"
#define IID_DDS2   "57805885-6EEC-11CF-9441-A82303C10E27"
#define IID_DDS3   "DA044E00-69B2-11D0-A1D5-00AA00B8DFBB"
#define IID_D3D2   "6AAE1EC1-662A-11D0-889D-00AA00BBB76A"
#define IID_D3DTEX2 "93281502-8CF8-11D0-89AB-00A0C9054129"

static void log_guid(const char *what, uint32_t g)
{
    const uint8_t *b = (const uint8_t *)(uintptr_t)g;
    if (!g) { rt_log("%s: NULL\n", what); return; }
    rt_log("%s: %02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X\n", what,
           b[3], b[2], b[1], b[0], b[5], b[4], b[7], b[6], b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
}

/* ---- pixel formats ------------------------------------------------------------- */
static void fill_pf(uint32_t *pf, const DDSurf *s)
{
    memset(pf, 0, 32);
    pf[0] = 32;
    pf[1] = s->pf_flags;
    pf[3] = (uint32_t)s->bpp;
    pf[4] = s->rmask; pf[5] = s->gmask; pf[6] = s->bmask; pf[7] = s->amask;
}

static void fill_desc(uint32_t *d, const DDSurf *s)
{
    memset(d, 0, 0x6C);
    d[0] = 0x6C;
    d[1] = 0x1 | 0x2 | 0x4 | 0x8 | 0x1000;   /* CAPS HEIGHT WIDTH PITCH PIXELFORMAT */
    d[2] = (uint32_t)s->h;
    d[3] = (uint32_t)s->w;
    d[4] = (uint32_t)s->pitch;
    if (s->back) { d[1] |= 0x20; d[5] = 1; }
    if (s->has_ckey) { d[1] |= 0x10000; d[0x40 / 4] = s->ckey_lo; d[0x44 / 4] = s->ckey_hi; }
    fill_pf(d + 0x48 / 4, s);
    d[0x68 / 4] = s->caps;
}

/* ---- surfaces ------------------------------------------------------------------- */
static DDSurf *surf_new(int w, int h, int bpp, uint32_t caps)
{
    DDSurf *s = (DDSurf *)calloc(1, sizeof *s);
    if (!s) return NULL;
    face_init(&s->face, &s_vt_surf, s);
    s->refs = 1;
    s->caps = caps;
    s->w = w; s->h = h; s->bpp = bpp;
    s->pitch = ((w * bpp / 8) + 3) & ~3;
    s->pf_flags = 0x40;   /* DDPF_RGB */
    if (bpp == 16) { s->rmask = 0xF800; s->gmask = 0x07E0; s->bmask = 0x001F; }
    else if (bpp == 8) { s->pf_flags = 0x20 | 0x40; }
    else if (bpp == 32) { s->rmask = 0xFF0000; s->gmask = 0xFF00; s->bmask = 0xFF; }
    s->pixels = (uint8_t *)calloc(1, (size_t)s->pitch * (h > 0 ? h : 1) + 16);
    if (!s->pixels) { free(s); return NULL; }
    if (caps & 0x1000) d3d_texture_face(s);
    return s;
}

static void surf_free(DDSurf *s)
{
    if (!s || s->dead) return;
    s->dead = 1;
    d3d_surface_freed(s);
    free(s->pixels);
    s->pixels = NULL;
    if (s == s_primary) s_primary = NULL;
    if (s == s_back) s_back = NULL;
    /* the struct stays: the game may still hold the pointer */
}

/* CreateSurface(desc, lplpSurf, outer) */
static void dd_CreateSurface(void)
{
    const uint32_t *d = ARGP(const uint32_t *, 1);
    uint32_t flags = d[1], caps = (flags & 1) ? d[0x68 / 4] : 0;
    int w = (flags & 4) ? (int)d[3] : 0, h = (flags & 2) ? (int)d[2] : 0, bpp = 16;
    DDSurf *s;
    if (caps & 0x200) {                                   /* PRIMARYSURFACE */
        win_screen_size(&w, &h);
        s = surf_new(w, h, 16, caps | 0x8000 | 0x20);     /* VISIBLE, FRONTBUFFER */
        if (!s) goto oom;
        if ((flags & 0x20) && d[5] >= 1) {
            s->back = surf_new(w, h, 16, (caps & ~(0x200u | 0x8 | 0x20)) | 0x4);   /* BACKBUFFER */
            if (!s->back) goto oom;
            s_back = s->back;
        } else {
            s_back = s;   /* single buffer: the 3D goes to the primary */
        }
        s_primary = s;
        rt_log("ddraw: primary %dx%d%s\n", w, h, s->back ? " + back buffer" : "");
    } else {
        if (flags & 0x1000) {                             /* PIXELFORMAT */
            const uint32_t *pf = d + 0x48 / 4;
            if (pf[1] & 0x400) bpp = (int)pf[3] ? (int)pf[3] : 16;   /* z-buffer depth */
            else bpp = (int)pf[3];
            if (bpp != 8 && bpp != 16 && bpp != 32) bpp = 16;
        } else if (caps & 0x20000) {
            bpp = (flags & 0x40) ? (int)d[6] : 16;        /* ZBUFFERBITDEPTH */
            if (bpp != 16 && bpp != 32) bpp = 16;
        }
        if (w <= 0 || h <= 0) { rt_log("ddraw: surface without a size\n"); g_eax = DDERR_INVALIDPARAMS; SHIM_RET(4); return; }
        s = surf_new(w, h, bpp, caps);
        if (!s) goto oom;
        if (flags & 0x1000) {
            const uint32_t *pf = d + 0x48 / 4;
            s->pf_flags = pf[1];
            s->rmask = pf[4]; s->gmask = pf[5]; s->bmask = pf[6]; s->amask = pf[7];
        }
        if (flags & 0x10000) { s->has_ckey = 1; s->ckey_lo = d[0x40 / 4]; s->ckey_hi = d[0x44 / 4]; }
        if (caps & 0x20000) s->pf_flags = 0x400;
    }
    MEM32(ARG(2)) = FACE_PTR(&s->face);
    g_eax = DD_OK;
    SHIM_RET(4);
    return;
oom:
    g_eax = DDERR_OUTOFMEMORY;
    SHIM_RET(4);
}

static void s_QueryInterface(void)
{
    DDSurf *s = THIS_OBJ(DDSurf);
    uint32_t riid = ARG(1);
    if (guid_eq(riid, IID_DDS) || guid_eq(riid, IID_DDS2) || guid_eq(riid, IID_DDS3)) {
        MEM32(ARG(2)) = FACE_PTR(&s->face); s->refs++; g_eax = 0;
    } else if (guid_eq(riid, IID_D3DTEX2) && (s->caps & 0x1000)) {
        MEM32(ARG(2)) = FACE_PTR(&s->tex); s->refs++; g_eax = 0;
    } else {
        log_guid("ddraw surface: QueryInterface unknown", riid);
        MEM32(ARG(2)) = 0; g_eax = E_NOINTERFACE_;
    }
    SHIM_RET(3);
}
static void s_AddRef(void) { DDSurf *s = THIS_OBJ(DDSurf); g_eax = (uint32_t)++s->refs; SHIM_RET(1); }
static void s_Release(void)
{
    DDSurf *s = THIS_OBJ(DDSurf);
    int r = --s->refs;
    if (r <= 0) {
        if (s->back && s->back->refs <= 1) surf_free(s->back);
        if (s != s_back || !s_primary || s_primary->dead) surf_free(s);
        r = 0;
    }
    g_eax = (uint32_t)r;
    SHIM_RET(1);
}

static void s_AddAttachedSurface(void)
{
    DDSurf *s = THIS_OBJ(DDSurf), *a = dd_surf(ARG(1));
    if (a && (a->caps & 0x20000)) { s->zbuf = a; a->refs++; }
    g_eax = 0;
    SHIM_RET(2);
}

static void s_DeleteAttachedSurface(void)
{
    DDSurf *s = THIS_OBJ(DDSurf);
    s->zbuf = NULL;
    g_eax = 0;
    SHIM_RET(3);
}

static void s_GetAttachedSurface(void)
{
    DDSurf *s = THIS_OBJ(DDSurf), *a = NULL;
    uint32_t caps = MEM32(ARG(1));
    if (caps & 0x4) a = s->back;            /* BACKBUFFER */
    else if (caps & 0x20000) a = s->zbuf;   /* ZBUFFER */
    else if (caps & 0x1000) a = NULL;       /* mipmap: none */
    if (!a) { MEM32(ARG(2)) = 0; g_eax = DDERR_NOTFOUND; SHIM_RET(3); return; }
    a->refs++;
    MEM32(ARG(2)) = FACE_PTR(&a->face);
    g_eax = 0;
    SHIM_RET(3);
}

/* rectangle helpers: RECT {l,t,r,b}, NULL = whole surface, clipped */
static int get_rect(uint32_t p, const DDSurf *s, int r[4])
{
    if (p) { const int32_t *q = (const int32_t *)(uintptr_t)p; r[0] = q[0]; r[1] = q[1]; r[2] = q[2]; r[3] = q[3]; }
    else { r[0] = 0; r[1] = 0; r[2] = s->w; r[3] = s->h; }
    return r[2] > r[0] && r[3] > r[1];
}

static uint32_t px_get(const DDSurf *s, int x, int y)
{
    const uint8_t *p = s->pixels + y * s->pitch;
    switch (s->bpp) {
    case 8: return p[x];
    case 16: return ((const uint16_t *)p)[x];
    case 32: return ((const uint32_t *)p)[x];
    }
    return 0;
}

static void px_put(DDSurf *s, int x, int y, uint32_t c)
{
    uint8_t *p = s->pixels + y * s->pitch;
    switch (s->bpp) {
    case 8: p[x] = (uint8_t)c; break;
    case 16: ((uint16_t *)p)[x] = (uint16_t)c; break;
    case 32: ((uint32_t *)p)[x] = c; break;
    }
}

static void fill_rect(DDSurf *d, const int r[4], uint32_t c)
{
    rnd_overlay_wait_for(d->pixels);
    int x0 = r[0] < 0 ? 0 : r[0], y0 = r[1] < 0 ? 0 : r[1];
    int x1 = r[2] > d->w ? d->w : r[2], y1 = r[3] > d->h ? d->h : r[3], x, y;
    if (!d->pixels) return;
    for (y = y0; y < y1; y++) {
        if (d->bpp == 16) {
            uint16_t *p = (uint16_t *)(d->pixels + y * d->pitch);
            for (x = x0; x < x1; x++) p[x] = (uint16_t)c;
        } else {
            for (x = x0; x < x1; x++) px_put(d, x, y, c);
        }
    }
    dd_touch(d);
}

/* a scaled copy, nearest; key: copy only src pixels outside [klo, khi] */
static void copy_rect(DDSurf *d, const int dr[4], DDSurf *s, const int sr[4], int key, uint32_t klo, uint32_t khi)
{
    rnd_overlay_wait_for(d->pixels);
    int dw = dr[2] - dr[0], dh = dr[3] - dr[1], sw = sr[2] - sr[0], sh = sr[3] - sr[1];
    int x, y;
    if (!d->pixels || !s->pixels || dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0) return;
    if (d->bpp != s->bpp) { rt_log("ddraw: blit between %d and %d bpp\n", s->bpp, d->bpp); return; }
    for (y = 0; y < dh; y++) {
        int dy = dr[1] + y, sy = sr[1] + (sh == dh ? y : y * sh / dh);
        if (dy < 0 || dy >= d->h || sy < 0 || sy >= s->h) continue;
        if (sw == dw && d->bpp == 16) {   /* unscaled 16-bit: the row clipped once */
            int x0 = 0, x1 = dw;
            const uint16_t *sp = (const uint16_t *)(s->pixels + sy * s->pitch) + sr[0];
            uint16_t *dp = (uint16_t *)(d->pixels + dy * d->pitch) + dr[0];
            if (x0 < -dr[0]) x0 = -dr[0];
            if (x0 < -sr[0]) x0 = -sr[0];
            if (x1 > d->w - dr[0]) x1 = d->w - dr[0];
            if (x1 > s->w - sr[0]) x1 = s->w - sr[0];
            if (x1 <= x0) continue;
            if (!key) memmove(dp + x0, sp + x0, (size_t)(x1 - x0) * 2);
            else
                for (x = x0; x < x1; x++) {
                    uint32_t c = sp[x];
                    if (c < klo || c > khi) dp[x] = (uint16_t)c;
                }
            continue;
        }
        for (x = 0; x < dw; x++) {
            int dx = dr[0] + x, sx = sr[0] + (sw == dw ? x : x * sw / dw);
            uint32_t c;
            if (dx < 0 || dx >= d->w || sx < 0 || sx >= s->w) continue;
            c = px_get(s, sx, sy);
            if (key && c >= klo && c <= khi) continue;
            px_put(d, dx, dy, c);
        }
    }
    dd_touch(d);
}


/* RALLY_LOG_2D=1: 2D written into the back buffer while a 3D frame is open
 * (drawn over the 3D at Flip), counted per caller and logged every 300 */
static void log_2d_over_3d(const char *what, DDSurf *d)
{
    static int on = -1, n;
    static uint32_t who[32], cnt[32];
    uint32_t mode = MEM32(IMG(0x005747D8u));
    int i;
    if (on < 0) on = getenv("RALLY_LOG_2D") != NULL;
    /* always in the championship's ending (modes 72/73): are the credits
     * written over the replay? */
    if ((!on && mode != 72 && mode != 73) || !d->overlay) return;
    for (i = 0; i < 32 && who[i] && who[i] != g_cur_func; i++) {}
    if (i < 32) { who[i] = g_cur_func; cnt[i]++; }
    if (++n % 300 == 0) {
        char line[600];
        int k = snprintf(line, sizeof line, "2D over 3D (mode %u, last %s):", mode, what);
        for (i = 0; i < 32 && who[i] && k < (int)sizeof line - 24; i++)
            k += snprintf(line + k, sizeof line - k, " 0x%08X x%u", who[i], cnt[i]);
        rt_log("%s\n", line);
    }
}

/* Blt(dstrect, src, srcrect, flags, fx) */
static void s_Blt(void)
{
    DDSurf *d = THIS_OBJ(DDSurf), *s = dd_surf(ARG(2));
    uint32_t flags = ARG(4);
    const uint32_t *fx = ARGP(const uint32_t *, 5);
    int dr[4], sr[4];
    g_eax = 0;
    if (!get_rect(ARG(1), d, dr)) { SHIM_RET(6); return; }
    log_2d_over_3d("Blt", d);
    if (flags & 0x400) {                                     /* COLORFILL */
        fill_rect(d, dr, fx ? fx[0x50 / 4] : 0);
    } else if (flags & 0x800 && !s) {
        rt_log("ddraw: Blt DDFX without a source\n");
    } else if (s) {
        int key = 0;
        uint32_t klo = 0, khi = 0;
        if (!get_rect(ARG(3), s, sr)) { SHIM_RET(6); return; }
        if ((flags & 0x10000) && fx) { key = 1; klo = fx[0x5C / 4]; khi = fx[0x60 / 4]; }   /* KEYSRCOVERRIDE */
        else if ((flags & 0x8000) && s->has_ckey) { key = 1; klo = s->ckey_lo; khi = s->ckey_hi; }   /* KEYSRC */
        if (khi < klo) khi = klo;
        copy_rect(d, dr, s, sr, key, klo, khi);
    }
    SHIM_RET(6);
}

/* BltFast(x, y, src, srcrect, trans) */
static void s_BltFast(void)
{
    DDSurf *d = THIS_OBJ(DDSurf), *s = dd_surf(ARG(3));
    int sr[4], dr[4], key = (ARG(5) & 1) && s && s->has_ckey;
    g_eax = 0;
    log_2d_over_3d("BltFast", d);
    if (s && get_rect(ARG(4), s, sr)) {
        dr[0] = (int)ARG(1); dr[1] = (int)ARG(2);
        dr[2] = dr[0] + (sr[2] - sr[0]); dr[3] = dr[1] + (sr[3] - sr[1]);
        copy_rect(d, dr, s, sr, key, s->ckey_lo, s->ckey_hi < s->ckey_lo ? s->ckey_lo : s->ckey_hi);
    }
    SHIM_RET(6);
}

/* the frame is complete: show it */
static void present(DDSurf *bb)
{
    /* a Flip with nothing drawn since the last one (the game flips on frames
     * it skips): keep showing the last picture instead of an empty one */
    if (bb && !bb->overlay && !bb->touched && !d3d_drew()) return;
    {
        static int first3d;
        if (!first3d && bb && bb->overlay) {
            first3d = 1;
            rt_log("first 3D frame at %u ms\n", (unsigned)(plat_time_us() / 1000u));
        }
    }
    {   /* RALLY_DUMP_SPRITES=N: at frame N, log the HUD sprite table (0x68F8C0) */
        static int frame, at = -1;
        if (at < 0) at = getenv("RALLY_DUMP_SPRITES") ? atoi(getenv("RALLY_DUMP_SPRITES")) : 0;
        if (at && ++frame == at) {
            int i;
            uint32_t prev = 0;
            rt_log("HUD sprite table at frame %d:\n", frame);
            for (i = 0; i < 300; i++) {
                uint32_t p = MEM32(IMG(0x0068F8C0u) + 4u * (uint32_t)i);
                rt_log("  [%3d] %08X %+d\n", i, p, prev && p ? (int)(p - prev) : 0);
                if (p) prev = p;
            }
        }
    }
    if (bb && bb->pixels) {
        if (bb->overlay) {
            if (bb->touched) rnd_draw_frame16((const uint16_t *)bb->pixels, bb->w, bb->h, bb->pitch / 2, 1, SENTINEL);
        } else {
            rnd_draw_frame16((const uint16_t *)bb->pixels, bb->w, bb->h, bb->pitch / 2, 0, SENTINEL);
        }
        bb->overlay = 0;
        bb->touched = 0;
    }
    d3d_frame_end();
    rally_trace_frame();
    menu_on_present();
    rnd_present();
    rnd_begin_frame();
}

static uint32_t s_flips;
uint32_t dd_flip_count(void) { return s_flips; }

/* loading-bar time between two flips, for the log */
static uint64_t s_load_t0;
static unsigned s_load_n;

static void s_Flip(void)
{
    DDSurf *s = THIS_OBJ(DDSurf), *b = s->back;
    s_flips++;
    if (s_load_t0) {
        uint64_t ms = (plat_time_us() - s_load_t0) / 1000;
        if (ms >= 300) {
            void rnd_atlas_tidy(void);   /* render.c */
            rt_log("loading: %u ms (%u bar updates)\n", (unsigned)ms, s_load_n);
            rnd_atlas_tidy();
        }
        s_load_t0 = 0;
        s_load_n = 0;
    }
    present(b ? b : s);
    /* as on the hardware: the shown frame becomes the primary's pixels, the
     * old front buffer the next back buffer */
    if (b && b->pixels && s->pixels && b->pitch == s->pitch && b->h == s->h) {
        uint8_t *t = s->pixels;
        s->pixels = b->pixels;
        b->pixels = t;
    }
    g_eax = 0;
    SHIM_RET(3);
}

/* The game drew with GDI on the front buffer: the loading bar, redrawn after
 * every item loaded, over the last frame shown. It is not shown: the screen
 * keeps that last frame, and the loading does not wait for swaps (each one
 * waits for the vertical blank, >= 16 ms on the Vita). Its time is kept: the
 * frame pacer does not wait between items while it is up (hooks.c). Only GDI:
 * the game also locks and blits the primary in ways never meant to be seen. */
static uint64_t s_loading_bar_at;
uint64_t dd_loading_bar_time(void) { return s_loading_bar_at; }

static void primary_written(DDSurf *s)
{
    uint64_t now = plat_time_us();
    if (s != s_primary || !s->back || !s->pixels || s->back->overlay) return;
    s_loading_bar_at = now;
    if (!s_load_t0) s_load_t0 = now;
    s_load_n++;
}

static void s_GetCaps(void) { MEM32(ARG(1)) = THIS_OBJ(DDSurf)->caps; g_eax = 0; SHIM_RET(2); }

static void s_GetColorKey(void)
{
    DDSurf *s = THIS_OBJ(DDSurf);
    uint32_t *k = ARGP(uint32_t *, 2);
    if (!s->has_ckey) { g_eax = 0x887600F0u + 0; SHIM_RET(3); return; }   /* DDERR_NOCOLORKEY-ish */
    k[0] = s->ckey_lo; k[1] = s->ckey_hi;
    g_eax = 0;
    SHIM_RET(3);
}

static void s_SetColorKey(void)
{
    DDSurf *s = THIS_OBJ(DDSurf);
    uint32_t flags = ARG(1);
    const uint32_t *k = ARGP(const uint32_t *, 2);
    if (flags & 0x8) {                       /* DDCKEY_SRCBLT */
        if (k) { s->has_ckey = 1; s->ckey_lo = k[0]; s->ckey_hi = k[1]; }
        else s->has_ckey = 0;
        s->tex_dirty = 1;
    }
    g_eax = 0;
    SHIM_RET(3);
}

static void s_GetDC(void)
{
    DDSurf *s = THIS_OBJ(DDSurf);
    MEM32(ARG(1)) = gdi_dc_for_surface(s);
    g_eax = 0;
    SHIM_RET(2);
}

static void s_ReleaseDC(void)
{
    DDSurf *s = THIS_OBJ(DDSurf);
    /* the game takes a DC on the primary every frame only to read pixel
     * formats: the surface changed only if something was drawn with it */
    if (gdi_dc_release(ARG(1))) {
        dd_touch(s);
        primary_written(s);
    }
    g_eax = 0;
    SHIM_RET(2);
}

static void s_GetPalette(void)
{
    DDSurf *s = THIS_OBJ(DDSurf);
    if (!s->pal) { MEM32(ARG(1)) = 0; g_eax = 0x88760083u; SHIM_RET(2); return; }   /* DDERR_NOPALETTEATTACHED */
    s->pal->refs++;
    MEM32(ARG(1)) = FACE_PTR(&s->pal->face);
    g_eax = 0;
    SHIM_RET(2);
}

static void s_SetPalette(void)
{
    DDSurf *s = THIS_OBJ(DDSurf);
    s->pal = ARG(1) ? (DDPal *)((Face *)(uintptr_t)ARG(1))->obj : NULL;
    g_eax = 0;
    SHIM_RET(2);
}

static void s_GetPixelFormat(void) { fill_pf(ARGP(uint32_t *, 1), THIS_OBJ(DDSurf)); g_eax = 0; SHIM_RET(2); }
static void s_GetSurfaceDesc(void) { fill_desc(ARGP(uint32_t *, 1), THIS_OBJ(DDSurf)); g_eax = 0; SHIM_RET(2); }
static void s_IsLost(void) { g_eax = 0; SHIM_RET(1); }
static void s_Restore(void) { g_eax = 0; SHIM_RET(1); }
static void s_Zero2(void) { g_eax = 0; SHIM_RET(2); }    /* SetClipper, GetBltStatus, GetFlipStatus, PageLock... */
static void s_GetClipper(void) { MEM32(ARG(1)) = 0; g_eax = 0x88760255u; SHIM_RET(2); }   /* DDERR_NOCLIPPERATTACHED */

/* Lock(rect, desc, flags, event) */
static void s_Lock(void)
{
    DDSurf *s = THIS_OBJ(DDSurf);
    uint32_t *d = ARGP(uint32_t *, 2);
    int r[4];
    if (!s->pixels) { g_eax = DDERR_GENERIC; SHIM_RET(5); return; }
    if (!(ARG(3) & 0x10)) rnd_overlay_wait_for(s->pixels);   /* written: not while the HUD job reads it */
    fill_desc(d, s);
    get_rect(ARG(1), s, r);
    d[1] |= 0x800;   /* LPSURFACE */
    d[0x24 / 4] = (uint32_t)(uintptr_t)(s->pixels + r[1] * s->pitch + r[0] * (s->bpp / 8));
    s->locked++;
    if (!(ARG(3) & 0x10)) {   /* not DDLOCK_READONLY */
        log_2d_over_3d("Lock", s);
        dd_touch(s);
    }
    g_eax = 0;
    SHIM_RET(5);
}

static void s_Unlock(void)
{
    DDSurf *s = THIS_OBJ(DDSurf);
    if (s->locked) s->locked--;
    g_eax = 0;
    SHIM_RET(2);
}

static void s_GetDDInterface(void) { MEM32(ARG(1)) = 0; g_eax = DDERR_UNSUPPORTED; SHIM_RET(2); }

/* ---- palettes and clippers ------------------------------------------------------- */
static void p_AddRef(void) { DDPal *p = THIS_OBJ(DDPal); g_eax = (uint32_t)++p->refs; SHIM_RET(1); }
static void p_Release(void) { DDPal *p = THIS_OBJ(DDPal); g_eax = (uint32_t)(p->refs > 0 ? --p->refs : 0); SHIM_RET(1); }
static void p_GetCaps(void) { MEM32(ARG(1)) = THIS_OBJ(DDPal)->caps; g_eax = 0; SHIM_RET(2); }
static void p_GetEntries(void)
{
    DDPal *p = THIS_OBJ(DDPal);
    uint32_t base = ARG(2), n = ARG(3);
    if (base < 256) { if (base + n > 256) n = 256 - base; memcpy(ARGP(void *, 4), p->entries + base, n * 4); }
    g_eax = 0;
    SHIM_RET(5);
}
static void p_SetEntries(void)
{
    DDPal *p = THIS_OBJ(DDPal);
    uint32_t base = ARG(2), n = ARG(3);
    if (base < 256) { if (base + n > 256) n = 256 - base; memcpy(p->entries + base, ARGP(void *, 4), n * 4); }
    g_eax = 0;
    SHIM_RET(5);
}

static void c_AddRef(void) { DDClip *c = THIS_OBJ(DDClip); g_eax = (uint32_t)++c->refs; SHIM_RET(1); }
static void c_Release(void) { DDClip *c = THIS_OBJ(DDClip); g_eax = (uint32_t)(c->refs > 0 ? --c->refs : 0); SHIM_RET(1); }
static void c_SetHWnd(void) { THIS_OBJ(DDClip)->hwnd = ARG(2); g_eax = 0; SHIM_RET(3); }
static void c_GetHWnd(void) { MEM32(ARG(1)) = THIS_OBJ(DDClip)->hwnd; g_eax = 0; SHIM_RET(2); }

/* ---- IDirectDraw / IDirectDraw2 ---------------------------------------------------- */
static void dd_QueryInterface(void)
{
    DDObj *o = THIS_OBJ(DDObj);
    uint32_t riid = ARG(1);
    Face *f = NULL;
    if (guid_eq(riid, IID_DD)) f = &o->dd1;
    else if (guid_eq(riid, IID_DD2)) f = &o->dd2;
    else if (guid_eq(riid, IID_D3D2)) f = &o->d3d2;
    if (f) { o->refs++; MEM32(ARG(2)) = FACE_PTR(f); g_eax = 0; }
    else { log_guid("ddraw: QueryInterface unknown", riid); MEM32(ARG(2)) = 0; g_eax = E_NOINTERFACE_; }
    SHIM_RET(3);
}
static void dd_AddRef(void) { DDObj *o = THIS_OBJ(DDObj); g_eax = (uint32_t)++o->refs; SHIM_RET(1); }
static void dd_Release(void) { DDObj *o = THIS_OBJ(DDObj); g_eax = (uint32_t)(o->refs > 0 ? --o->refs : 0); SHIM_RET(1); }

static void dd_CreateClipper(void)
{
    DDClip *c = (DDClip *)calloc(1, sizeof *c);
    face_init(&c->face, &s_vt_clip, c);
    c->refs = 1;
    MEM32(ARG(2)) = FACE_PTR(&c->face);
    g_eax = 0;
    SHIM_RET(4);
}

static void dd_CreatePalette(void)
{
    DDPal *p = (DDPal *)calloc(1, sizeof *p);
    face_init(&p->face, &s_vt_pal, p);
    p->refs = 1;
    p->caps = ARG(1);
    if (ARG(2)) memcpy(p->entries, ARGP(void *, 2), 256 * 4);
    MEM32(ARG(3)) = FACE_PTR(&p->face);
    g_eax = 0;
    SHIM_RET(4);
}

/* EnumDisplayModes(flags, desc, ctx, cb): the modes the game knows, 16 bit */
static void dd_EnumDisplayModes(void)
{
    static const int modes[][2] = { { 320, 240 }, { 640, 480 } };
    uint32_t ctx = ARG(3), cb = ARG(4);
    uint32_t d[27];
    int i;
    for (i = 0; i < 2; i++) {
        uint32_t a[2];
        memset(d, 0, sizeof d);
        d[0] = 0x6C;
        d[1] = 0x2 | 0x4 | 0x8 | 0x1000 | 0x40000;
        d[2] = (uint32_t)modes[i][1]; d[3] = (uint32_t)modes[i][0];
        d[4] = (uint32_t)modes[i][0] * 2;
        d[0x18 / 4] = 60;
        d[0x48 / 4] = 32; d[0x4C / 4] = 0x40; d[0x54 / 4] = 16;
        d[0x58 / 4] = 0xF800; d[0x5C / 4] = 0x07E0; d[0x60 / 4] = 0x001F;
        a[0] = (uint32_t)(uintptr_t)d; a[1] = ctx;
        if (!guest_call(cb, 2, a)) break;
    }
    g_eax = 0;
    SHIM_RET(5);
}

/* GetCaps(hal, hel): DDCAPS */
static void fill_caps(uint32_t *c)
{
    uint32_t size;
    if (!c) return;
    size = c[0] ? c[0] : 0x16C;
    memset(c, 0, size);
    c[0] = size;
    c[1] = 0x40 | 0x400000 | 0x4000000 | 0x1 | 0x200;   /* BLT, COLORKEY, CANBLTSYSMEM, 3D, ... */
    c[3] = 0x200;                                      /* CKEYCAPS_SRCBLT */
    c[0x3C / 4] = 8u << 20;                            /* video memory total */
    c[0x40 / 4] = 8u << 20;                            /* free */
    c[0x68 / 4] = 0x1000 | 0x2000 | 0x4000 | 0x200 | 0x10 | 0x8 | 0x40 | 0x20000;   /* ddsCaps */
}
static void dd_GetCaps(void) { fill_caps(ARGP(uint32_t *, 1)); fill_caps(ARGP(uint32_t *, 2)); g_eax = 0; SHIM_RET(3); }

static void dd_SetCooperativeLevel(void) { g_eax = 0; SHIM_RET(3); }

static void set_mode(int w, int h, int bpp)
{
    rt_log("ddraw: display mode %dx%dx%d\n", w, h, bpp);
    win_set_screen_size(w, h);
    rnd_set_game_size(w, h);
}
static void dd1_SetDisplayMode(void)
{
    if (ARG(3) != 16) { g_eax = DDERR_UNSUPPORTED; SHIM_RET(4); return; }
    set_mode((int)ARG(1), (int)ARG(2), (int)ARG(3));
    g_eax = 0;
    SHIM_RET(4);
}
static void dd2_SetDisplayMode(void)
{
    if (ARG(3) != 16) { g_eax = DDERR_UNSUPPORTED; SHIM_RET(6); return; }
    set_mode((int)ARG(1), (int)ARG(2), (int)ARG(3));
    g_eax = 0;
    SHIM_RET(6);
}

static void dd_GetDisplayMode(void)
{
    uint32_t *d = ARGP(uint32_t *, 1);
    int w, h;
    win_screen_size(&w, &h);
    memset(d, 0, 0x6C);
    d[0] = 0x6C;
    d[1] = 0x2 | 0x4 | 0x8 | 0x1000 | 0x40000;
    d[2] = (uint32_t)h; d[3] = (uint32_t)w; d[4] = (uint32_t)w * 2;
    d[0x18 / 4] = 60;
    d[0x48 / 4] = 32; d[0x4C / 4] = 0x40; d[0x54 / 4] = 16;
    d[0x58 / 4] = 0xF800; d[0x5C / 4] = 0x07E0; d[0x60 / 4] = 0x001F;
    g_eax = 0;
    SHIM_RET(2);
}

static void dd_Zero1(void) { g_eax = 0; SHIM_RET(1); }    /* Compact, FlipToGDISurface, RestoreDisplayMode */
static void dd_WaitForVerticalBlank(void) { g_eax = 0; SHIM_RET(3); }
static void dd_GetMonitorFrequency(void) { MEM32(ARG(1)) = 60; g_eax = 0; SHIM_RET(2); }
static void dd_GetAvailableVidMem(void)
{
    if (ARG(2)) MEM32(ARG(2)) = 8u << 20;
    if (ARG(3)) MEM32(ARG(3)) = 8u << 20;
    g_eax = 0;
    SHIM_RET(4);
}

static void init_vtables(void)
{
    vtbl_t *v;
    if (s_vt_ready) return;
    s_vt_ready = 1;
    for (v = &s_vt_dd1; v; v = v == &s_vt_dd1 ? &s_vt_dd2 : NULL) {
        com_vtbl_init(v, v == &s_vt_dd1 ? "IDirectDraw" : "IDirectDraw2");
        VT_SET(v, 0x00, dd_QueryInterface);
        VT_SET(v, 0x04, dd_AddRef);
        VT_SET(v, 0x08, dd_Release);
        VT_SET(v, 0x0C, dd_Zero1);
        VT_SET(v, 0x10, dd_CreateClipper);
        VT_SET(v, 0x14, dd_CreatePalette);
        VT_SET(v, 0x18, dd_CreateSurface);
        VT_SET(v, 0x20, dd_EnumDisplayModes);
        VT_SET(v, 0x28, dd_Zero1);
        VT_SET(v, 0x2C, dd_GetCaps);
        VT_SET(v, 0x30, dd_GetDisplayMode);
        VT_SET(v, 0x3C, dd_GetMonitorFrequency);
        VT_SET(v, 0x4C, dd_Zero1);
        VT_SET(v, 0x50, dd_SetCooperativeLevel);
        VT_SET(v, 0x54, v == &s_vt_dd1 ? dd1_SetDisplayMode : dd2_SetDisplayMode);
        VT_SET(v, 0x58, dd_WaitForVerticalBlank);
    }
    VT_SET(&s_vt_dd2, 0x5C, dd_GetAvailableVidMem);

    v = &s_vt_surf;
    com_vtbl_init(v, "IDirectDrawSurface");
    VT_SET(v, 0x00, s_QueryInterface);
    VT_SET(v, 0x04, s_AddRef);
    VT_SET(v, 0x08, s_Release);
    VT_SET(v, 0x0C, s_AddAttachedSurface);
    VT_SET(v, 0x14, s_Blt);
    VT_SET(v, 0x1C, s_BltFast);
    VT_SET(v, 0x20, s_DeleteAttachedSurface);
    VT_SET(v, 0x2C, s_Flip);
    VT_SET(v, 0x30, s_GetAttachedSurface);
    VT_SET(v, 0x34, s_Zero2);
    VT_SET(v, 0x38, s_GetCaps);
    VT_SET(v, 0x3C, s_GetClipper);
    VT_SET(v, 0x40, s_GetColorKey);
    VT_SET(v, 0x44, s_GetDC);
    VT_SET(v, 0x48, s_Zero2);
    VT_SET(v, 0x50, s_GetPalette);
    VT_SET(v, 0x54, s_GetPixelFormat);
    VT_SET(v, 0x58, s_GetSurfaceDesc);
    VT_SET(v, 0x60, s_IsLost);
    VT_SET(v, 0x64, s_Lock);
    VT_SET(v, 0x68, s_ReleaseDC);
    VT_SET(v, 0x6C, s_Restore);
    VT_SET(v, 0x70, s_Zero2);
    VT_SET(v, 0x74, s_SetColorKey);
    VT_SET(v, 0x7C, s_SetPalette);
    VT_SET(v, 0x80, s_Unlock);
    VT_SET(v, 0x90, s_GetDDInterface);
    VT_SET(v, 0x94, s_Zero2);
    VT_SET(v, 0x98, s_Zero2);

    v = &s_vt_pal;
    com_vtbl_init(v, "IDirectDrawPalette");
    VT_SET(v, 0x04, p_AddRef);
    VT_SET(v, 0x08, p_Release);
    VT_SET(v, 0x0C, p_GetCaps);
    VT_SET(v, 0x10, p_GetEntries);
    VT_SET(v, 0x18, p_SetEntries);

    v = &s_vt_clip;
    com_vtbl_init(v, "IDirectDrawClipper");
    VT_SET(v, 0x04, c_AddRef);
    VT_SET(v, 0x08, c_Release);
    VT_SET(v, 0x10, c_GetHWnd);
    VT_SET(v, 0x20, c_SetHWnd);

    d3d_init_vtables();
}

int ddraw_create(uint32_t guid, uint32_t *out)
{
    DDObj *o;
    (void)guid;
    init_vtables();
    o = (DDObj *)calloc(1, sizeof *o);
    if (!o) return 0;
    face_init(&o->dd1, &s_vt_dd1, o);
    face_init(&o->dd2, &s_vt_dd2, o);
    d3d_face_on_ddraw(&o->d3d2, o);
    o->refs = 1;
    *out = FACE_PTR(&o->dd1);
    return 1;
}

/* DDRAW!DirectDrawCreate(guid, lplpDD, outer) */
static void x_DirectDrawCreate(void)
{
    uint32_t p = 0;
    if (!ddraw_create(ARG(0), &p)) { g_eax = DDERR_OUTOFMEMORY; SHIM_RET(3); return; }
    MEM32(ARG(1)) = p;
    rt_log("ddraw: DirectDrawCreate\n");
    g_eax = 0;
    SHIM_RET(3);
}

/* DDRAW!DirectDrawEnumerateA(cb, ctx): the primary display driver */
static void x_DirectDrawEnumerateA(void)
{
    static char desc[] = "Primary Display Driver", name[] = "display";
    uint32_t a[4];
    a[0] = 0; a[1] = (uint32_t)(uintptr_t)desc; a[2] = (uint32_t)(uintptr_t)name; a[3] = ARG(1);
    guest_call(ARG(0), 4, a);
    g_eax = 0;
    SHIM_RET(2);
}

static const rally_shim_t s_ddraw[] = {
    { "DDRAW", "DirectDrawCreate", x_DirectDrawCreate },
    { "DDRAW", "DirectDrawEnumerateA", x_DirectDrawEnumerateA },
};

void imports_ddraw_init(void)
{
    imports_register(s_ddraw, (int)(sizeof s_ddraw / sizeof s_ddraw[0]));
}
