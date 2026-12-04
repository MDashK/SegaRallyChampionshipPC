/* dx_d3d.c - Direct3D (DX5 immediate mode: IDirect3D2, IDirect3DDevice2,
 * IDirect3DViewport2, IDirect3DMaterial2, IDirect3DTexture2) on render.c.
 *
 * The game draws pre-transformed, pre-lit vertices (D3DTLVERTEX) with
 * DrawPrimitive; render states map onto fixed-function GL. Textures are the
 * game's 16-bit surfaces (ARGB1555 first, see EnumTextureFormats), converted
 * and uploaded when they change.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "dx.h"
#include "perf.h"
#include "render.h"
#include "win.h"

typedef struct {
    Face face;
    int refs;
    uint32_t vp[11];             /* D3DVIEWPORT2 */
    uint32_t bg_material;        /* background material handle */
} D3DViewport;

typedef struct {
    Face face;
    int refs;
    float diffuse[4];            /* r g b a */
    uint32_t handle;
} D3DMaterial;

typedef struct {
    Face face;
    int refs;
    DDSurf *target;
    D3DViewport *cur_vp;
    uint32_t rs[64];             /* render states */
} D3DDevice;

static vtbl_t s_vt_d3d2, s_vt_dev, s_vt_vp, s_vt_mat, s_vt_tex;

/* handles: textures and materials share one table, index + 1 */
#define MAX_HANDLES 4096
static void *s_handles[MAX_HANDLES];
static uint8_t s_handle_kind[MAX_HANDLES];   /* 1 texture, 2 material */
static uint32_t handle_new(void *p, int kind)
{
    int i;
    for (i = 0; i < MAX_HANDLES; i++)
        if (!s_handles[i]) { s_handles[i] = p; s_handle_kind[i] = (uint8_t)kind; return (uint32_t)i + 1; }
    rt_log("d3d: out of handles\n");
    return 0;
}
static void *handle_get(uint32_t h, int kind)
{
    if (!h || h > MAX_HANDLES || s_handle_kind[h - 1] != kind) return NULL;
    return s_handles[h - 1];
}

static int s_frame_drawn;
int d3d_drew(void) { return s_frame_drawn; }

/* ---- the frame ----------------------------------------------------------------- */
void d3d_frame_start(DDSurf *t)
{
    s_frame_drawn = 1;
    if (!t || t->overlay || !t->pixels) return;
    /* 2D written into the back buffer before the 3D: the frame's background */
    if (t->touched) rnd_stretch_next_frame();
    if (t->touched) rnd_draw_frame16((const uint16_t *)t->pixels, t->w, t->h, t->pitch / 2, 0, dd_sentinel());
    rnd_overlay_wait_for(t->pixels);   /* the HUD job of two frames ago read this buffer */
    {   /* the sentinel everywhere (two pixels a store where aligned) */
        uint16_t sv = dd_sentinel();
        uint32_t pair = sv | (uint32_t)sv << 16;
        int y, x;
        for (y = 0; y < t->h; y++) {
            uint16_t *p = (uint16_t *)(t->pixels + y * t->pitch);
            x = 0;
            if ((uintptr_t)p & 2) p[x++] = sv;
            for (; x + 1 < t->w; x += 2) *(uint32_t *)(p + x) = pair;
            if (x < t->w) p[x] = sv;
        }
    }
    t->overlay = 1;
    t->touched = 0;
}

static unsigned s_frameno, s_frame_tris, s_sky_frame;
/* a course's sky was drawn in this frame or the last one (port.c: the frames
 * that get the Hor+ widescreen - races, the attract race, replays, the
 * ending's replay - and not the menus, ranking or name entry) */
int d3d_sky_seen(void) { return s_sky_frame && s_frameno + 1 - s_sky_frame <= 1; }
void d3d_frame_end(void)
{
    static int on = -1;
    if (on < 0) on = getenv("RALLY_COUNT") != NULL;   /* triangles per frame (debug) */
    if (on && MEM32(IMG(0x005747D8u)) == 3) rt_log("tris f%u %u far %u\n", s_frameno, s_frame_tris, MEM32(IMG(0x00A7CD04u)) >> 16);
    s_frame_tris = 0;
    s_frame_drawn = 0;
    s_frameno++;
}

void d3d_surface_freed(DDSurf *s)
{
    if (s->gltex) { rnd_tex_free(s->gltex); s->gltex = 0; }
    if (s->handle && s->handle <= MAX_HANDLES) { s_handles[s->handle - 1] = NULL; s_handle_kind[s->handle - 1] = 0; }
    s->handle = 0;
}

/* ---- textures ----------------------------------------------------------------- */
static void mask_info(uint32_t m, int *shift, int *bits)
{
    int s = 0, b = 0;
    if (!m) { *shift = 0; *bits = 0; return; }
    while (!(m & 1)) { m >>= 1; s++; }
    while (m & 1) { m >>= 1; b++; }
    *shift = s; *bits = b;
}

static uint32_t expand(uint32_t v, int bits)
{
    if (bits <= 0) return 255;
    if (bits >= 8) return v >> (bits - 8);
    /* exact scaling: max -> 255 (bit replication with one shift gave 192
     * for the 1-bit alpha of ARGB1555: every model 75% opaque) */
    return (v * 255u + ((1u << bits) - 1) / 2) / ((1u << bits) - 1);
}

static uint32_t *s_conv;
static int s_conv_n;

static void tex_upload_(DDSurf *s);
static void tex_upload(DDSurf *s)
{
    perf_gl_begin();
    tex_upload_(s);
    perf_gl_end();
}

static void tex_upload_(DDSurf *s)
{
    int rs, rb, gs, gb, bs, bb, as, ab, x, y, alpha = 0;
    if (!s->pixels || s->w <= 0 || s->h <= 0) return;
    if (s_conv_n < s->w * s->h) {
        free(s_conv);
        s_conv = (uint32_t *)malloc((size_t)s->w * s->h * 4);
        s_conv_n = s_conv ? s->w * s->h : 0;
        if (!s_conv) return;
    }
    mask_info(s->rmask, &rs, &rb); mask_info(s->gmask, &gs, &gb);
    mask_info(s->bmask, &bs, &bb); mask_info(s->amask, &as, &ab);
    if (!(s->pf_flags & 1)) ab = 0;   /* no DDPF_ALPHAPIXELS: the alpha mask means nothing */
    if (s->bpp == 16 && rb <= 8 && gb <= 8 && bb <= 8 && ab <= 8) {
        /* the game's textures: each field through a table (expand divides,
         * and the Vita's CPU has no divide instruction: ~3M texels a course) */
        static uint32_t lr[256], lg[256], lb[256], la[256];
        uint32_t ck_lo = s->ckey_lo, ck_hi = s->ckey_hi < s->ckey_lo ? s->ckey_lo : s->ckey_hi;
        uint32_t rm = s->rmask, gm = s->gmask, bm = s->bmask, am = s->amask, i;
        int ck = s->has_ckey;
        for (i = 0; i < (1u << rb); i++) lr[i] = expand(i, rb);
        for (i = 0; i < (1u << gb); i++) lg[i] = expand(i, gb) << 8;
        for (i = 0; i < (1u << bb); i++) lb[i] = expand(i, bb) << 16;
        for (i = 0; i < (1u << ab); i++) la[i] = expand(i, ab) << 24;
        if (!ab) { la[0] = 0xFF000000u; am = 0; as = 0; }
        for (y = 0; y < s->h; y++) {
            const uint16_t *row = (const uint16_t *)(s->pixels + y * s->pitch);
            uint32_t *o = s_conv + y * s->w;
            for (x = 0; x < s->w; x++) {
                uint32_t c = row[x], v = lr[(c & rm) >> rs] | lg[(c & gm) >> gs] | lb[(c & bm) >> bs] | la[(c & am) >> as];
                if (ck && c >= ck_lo && c <= ck_hi) v &= 0x00FFFFFFu;
                if (v < 0xFF000000u) alpha = 1;
                o[x] = v;
            }
        }
    } else
    for (y = 0; y < s->h; y++) {
        const uint8_t *row = s->pixels + y * s->pitch;
        uint32_t *o = s_conv + y * s->w;
        for (x = 0; x < s->w; x++) {
            uint32_t c, r, g, b, a;
            if (s->bpp == 16) c = ((const uint16_t *)row)[x];
            else if (s->bpp == 32) c = ((const uint32_t *)row)[x];
            else {   /* 8-bit: palette */
                uint32_t e = s->pal ? s->pal->entries[row[x]] : row[x] * 0x010101u;
                c = row[x];
                o[x] = (e & 0xFFFFFF) | 0xFF000000u;
                if (s->has_ckey && c >= s->ckey_lo && c <= s->ckey_hi) { o[x] = 0; alpha = 1; }
                continue;
            }
            r = expand((c & s->rmask) >> rs, rb);
            g = expand((c & s->gmask) >> gs, gb);
            b = expand((c & s->bmask) >> bs, bb);
            a = ab ? expand((c & s->amask) >> as, ab) : 255;
            if (s->has_ckey && c >= s->ckey_lo && c <= (s->ckey_hi < s->ckey_lo ? s->ckey_lo : s->ckey_hi)) a = 0;
            if (a != 255) alpha = 1;
            o[x] = r | (g << 8) | (b << 16) | (a << 24);
        }
    }
    if (!s->gltex) s->gltex = rnd_tex_new();
    {   /* RALLY_LOG_ALPHA=1: alpha of each uploaded texture (first 40) */
        static int on = -1, n;
        if (on < 0) on = getenv("RALLY_LOG_ALPHA") != NULL;
        if (on && n < 40) {
            int i, a0 = 0, a255 = 0, other = 0;
            for (i = 0; i < s->w * s->h; i++) {
                uint32_t a = s_conv[i] >> 24;
                if (a == 0) a0++; else if (a == 255) a255++; else other++;
            }
            n++;
            rt_log("tex %dx%d fmt %08X/%08X/%08X/%08X flags %X ckey %d: alpha0 %d alpha255 %d other %d\n",
                   s->w, s->h, s->rmask, s->gmask, s->bmask, s->amask, s->pf_flags, s->has_ckey, a0, a255, other);
        }
    }
    rnd_tex_upload_3d(s->gltex, s->w, s->h, s_conv);
    s->tex_has_alpha = alpha;
    s->tex_dirty = 0;
}

static void t_QueryInterface(void)
{
    DDSurf *s = THIS_OBJ(DDSurf);
    /* the surface's own QueryInterface answers for both */
    rally_fn_t qi = (rally_fn_t)(uintptr_t)((vtbl_t *)(uintptr_t)s->face.vtbl)->fn[0];
    MEM32(g_esp + 4) = FACE_PTR(&s->face);
    qi();
}
static void t_AddRef(void) { DDSurf *s = THIS_OBJ(DDSurf); g_eax = (uint32_t)++s->refs; SHIM_RET(1); }
static void t_Release(void)
{
    DDSurf *s = THIS_OBJ(DDSurf);
    rally_fn_t rel = (rally_fn_t)(uintptr_t)((vtbl_t *)(uintptr_t)s->face.vtbl)->fn[2];
    MEM32(g_esp + 4) = FACE_PTR(&s->face);
    rel();
}

/* GetHandle(device, lpHandle) */
static void t_GetHandle(void)
{
    DDSurf *s = THIS_OBJ(DDSurf);
    if (!s->handle) s->handle = handle_new(s, 1);
    MEM32(ARG(2)) = s->handle;
    g_eax = 0;
    SHIM_RET(3);
}

static void t_PaletteChanged(void) { THIS_OBJ(DDSurf)->tex_dirty = 1; g_eax = 0; SHIM_RET(3); }

/* Load(src): copy a (system memory) texture into this one */
static void t_Load(void)
{
    DDSurf *d = THIS_OBJ(DDSurf), *s = dd_surf(ARG(1));
    if (s && s->pixels && d->pixels) {
        int y, h = s->h < d->h ? s->h : d->h, n = (s->pitch < d->pitch ? s->pitch : d->pitch);
        for (y = 0; y < h; y++) memcpy(d->pixels + y * d->pitch, s->pixels + y * s->pitch, (size_t)n);
        d->has_ckey = s->has_ckey; d->ckey_lo = s->ckey_lo; d->ckey_hi = s->ckey_hi;
        if (s->pal) d->pal = s->pal;
        d->tex_dirty = 1;
    }
    g_eax = 0;
    SHIM_RET(2);
}

void d3d_texture_face(DDSurf *s)
{
    face_init(&s->tex, &s_vt_tex, s);
    s->tex_dirty = 1;
}

/* ---- materials and viewports ------------------------------------------------------- */
static void m_AddRef(void) { D3DMaterial *m = THIS_OBJ(D3DMaterial); g_eax = (uint32_t)++m->refs; SHIM_RET(1); }
static void m_Release(void) { D3DMaterial *m = THIS_OBJ(D3DMaterial); g_eax = (uint32_t)(m->refs > 0 ? --m->refs : 0); SHIM_RET(1); }
static void m_SetMaterial(void)
{
    D3DMaterial *m = THIS_OBJ(D3DMaterial);
    memcpy(m->diffuse, ARGP(const uint8_t *, 1) + 4, 16);
    g_eax = 0;
    SHIM_RET(2);
}
static void m_GetMaterial(void)
{
    D3DMaterial *m = THIS_OBJ(D3DMaterial);
    uint8_t *d = ARGP(uint8_t *, 1);
    memset(d + 4, 0, 64);
    memcpy(d + 4, m->diffuse, 16);
    g_eax = 0;
    SHIM_RET(2);
}
static void m_GetHandle(void)
{
    D3DMaterial *m = THIS_OBJ(D3DMaterial);
    if (!m->handle) m->handle = handle_new(m, 2);
    MEM32(ARG(2)) = m->handle;
    g_eax = 0;
    SHIM_RET(3);
}

static void v_AddRef(void) { D3DViewport *v = THIS_OBJ(D3DViewport); g_eax = (uint32_t)++v->refs; SHIM_RET(1); }
static void v_Release(void) { D3DViewport *v = THIS_OBJ(D3DViewport); g_eax = (uint32_t)(v->refs > 0 ? --v->refs : 0); SHIM_RET(1); }
static void v_Zero2(void) { g_eax = 0; SHIM_RET(2); }
static void v_GetViewport(void)
{
    D3DViewport *v = THIS_OBJ(D3DViewport);
    uint32_t *d = ARGP(uint32_t *, 1);
    uint32_t n = d[0] && d[0] <= 44 ? d[0] : 44;
    memcpy(d + 1, v->vp + 1, n - 4);
    g_eax = 0;
    SHIM_RET(2);
}
static void v_SetViewport(void)
{
    D3DViewport *v = THIS_OBJ(D3DViewport);
    const uint32_t *s = ARGP(const uint32_t *, 1);
    memcpy(v->vp + 1, s + 1, 4 * 4);   /* x, y, width, height (both layouts) */
    g_eax = 0;
    SHIM_RET(2);
}
static void v_SetViewport2(void)
{
    D3DViewport *v = THIS_OBJ(D3DViewport);
    memcpy(v->vp, ARGP(const uint32_t *, 1), 44);
    g_eax = 0;
    SHIM_RET(2);
}
static void v_SetBackground(void) { THIS_OBJ(D3DViewport)->bg_material = ARG(1); g_eax = 0; SHIM_RET(2); }
static void v_GetBackground(void)
{
    MEM32(ARG(1)) = THIS_OBJ(D3DViewport)->bg_material;
    if (ARG(2)) MEM32(ARG(2)) = 1;
    g_eax = 0;
    SHIM_RET(3);
}

static uint32_t argb_of(const float *c)
{
    int i;
    uint32_t v[4];
    for (i = 0; i < 4; i++) {
        float f = c[i] < 0 ? 0 : c[i] > 1 ? 1 : c[i];
        v[i] = (uint32_t)(f * 255.0f + 0.5f);
    }
    return (v[3] << 24) | (v[0] << 16) | (v[1] << 8) | v[2];
}

/* Clear(count, rects, flags): D3DCLEAR_TARGET 1, D3DCLEAR_ZBUFFER 2 */
static void v_Clear(void)
{
    D3DViewport *v = THIS_OBJ(D3DViewport);
    uint32_t n = ARG(1), flags = ARG(3);
    D3DMaterial *m = (D3DMaterial *)handle_get(v->bg_material, 2);
    if (flags & 1) d3d_frame_start(dd_back_buffer());
    rnd_clear((flags & 1) != 0, (flags & 2) != 0, m ? argb_of(m->diffuse) : 0,
              ARGP(const int32_t *, 2), (int)n);
    g_eax = 0;
    SHIM_RET(4);
}

/* ---- IDirect3D2 ---------------------------------------------------------------------- */
static void fill_devdesc(uint32_t *d, int hw)
{
    uint32_t *tri;
    memset(d, 0, 0xCC);
    d[0] = 0xCC;
    if (!hw) return;
    d[1] = 0x7FF;                           /* every field valid */
    d[2] = 2;                               /* D3DCOLOR_RGB */
    d[3] = 0x1 | 0x10 | 0x40 | 0x200 | 0x400 | 0x800;   /* devcaps: float TL, sysmem, draw primitives... */
    d[4] = 8; d[5] = 1;                     /* transform caps */
    d[6] = 1;                               /* clipping */
    d[7] = 16; d[8] = 7; d[9] = 1; d[10] = 8;   /* lighting caps */
    for (tri = d + 11; tri <= d + 25; tri += 14) {   /* line caps, then triangle caps */
        tri[0] = 56;
        tri[1] = 0x7F;                      /* misc */
        tri[2] = 0x1FF;                     /* raster: dither, ztest, fog vertex/table, subpixel... */
        tri[3] = 0xFF;                      /* z compare */
        tri[4] = 0x1FFF; tri[5] = 0x1FFF;   /* blend */
        tri[6] = 0xFF;                      /* alpha compare */
        tri[7] = 0xFFFFF;                   /* shade */
        tri[8] = 0x1 | 0x4 | 0x8 | 0x10;    /* texture: perspective, alpha, transparency, border */
        tri[9] = 0x3F;                      /* filter */
        tri[10] = 0xFF;                     /* blend */
        tri[11] = 0x1F;                     /* address */
        tri[12] = 0; tri[13] = 0;
    }
    d[39] = 0x400 | 0x100;                  /* render depths 16, 32 */
    d[40] = 0x400;                          /* z-buffer 16 */
    d[41] = 0;
    d[42] = 65535;                          /* max vertex count */
    d[43] = 1; d[44] = 1; d[45] = 256; d[46] = 256;   /* texture sizes */
}

static const uint8_t s_hal_guid[16] = { 0xE0, 0x3D, 0xE6, 0x84, 0xAA, 0x46, 0xCF, 0x11,
                                         0x81, 0x6F, 0x00, 0x00, 0xC0, 0x20, 0x15, 0x6E };

static void d3_QueryInterface(void) { MEM32(ARG(2)) = 0; g_eax = E_NOINTERFACE_; SHIM_RET(3); }
static void d3_AddRef(void) { g_eax = 2; SHIM_RET(1); }
static void d3_Release(void) { g_eax = 1; SHIM_RET(1); }

/* EnumDevices(cb, ctx): one hardware device */
static void d3_EnumDevices(void)
{
    static uint32_t hw[0xCC / 4], hel[0xCC / 4];
    static char desc[] = "Direct3D HAL", name[] = "Direct3D HAL";
    uint32_t a[6];
    fill_devdesc(hw, 1);
    fill_devdesc(hel, 0);
    a[0] = (uint32_t)(uintptr_t)s_hal_guid; a[1] = (uint32_t)(uintptr_t)desc; a[2] = (uint32_t)(uintptr_t)name;
    a[3] = (uint32_t)(uintptr_t)hw; a[4] = (uint32_t)(uintptr_t)hel; a[5] = ARG(2);
    guest_call(ARG(1), 6, a);
    g_eax = 0;
    SHIM_RET(3);
}

static void d3_CreateMaterial(void)
{
    D3DMaterial *m = (D3DMaterial *)calloc(1, sizeof *m);
    face_init(&m->face, &s_vt_mat, m);
    m->refs = 1;
    MEM32(ARG(1)) = FACE_PTR(&m->face);
    g_eax = 0;
    SHIM_RET(3);
}

static void d3_CreateViewport(void)
{
    D3DViewport *v = (D3DViewport *)calloc(1, sizeof *v);
    face_init(&v->face, &s_vt_vp, v);
    v->refs = 1;
    v->vp[0] = 44;
    MEM32(ARG(1)) = FACE_PTR(&v->face);
    g_eax = 0;
    SHIM_RET(3);
}

static void d3_CreateDevice(void)
{
    D3DDevice *d = (D3DDevice *)calloc(1, sizeof *d);
    face_init(&d->face, &s_vt_dev, d);
    d->refs = 1;
    d->target = dd_surf(ARG(2));
    /* D3D's defaults */
    d->rs[3] = 1; d->rs[44] = 1; d->rs[45] = 1;   /* wrap */
    d->rs[4] = 1;                                 /* perspective */
    d->rs[7] = 1; d->rs[14] = 1; d->rs[23] = 4;   /* z on, write, LESSEQUAL */
    d->rs[9] = 2;                                 /* gouraud */
    d->rs[17] = 1; d->rs[18] = 1;                 /* nearest */
    d->rs[19] = 2; d->rs[20] = 1;                 /* ONE, ZERO */
    d->rs[21] = 2;                                /* MODULATE */
    d->rs[22] = 3;                                /* cull CCW */
    d->rs[25] = 8;                                /* alpha ALWAYS */
    MEM32(ARG(3)) = FACE_PTR(&d->face);
    rt_log("d3d: device on a %dx%d surface\n", d->target ? d->target->w : 0, d->target ? d->target->h : 0);
    g_eax = 0;
    SHIM_RET(4);
}

static void d3_FindDevice(void)
{
    uint32_t *r = ARGP(uint32_t *, 2);   /* D3DFINDDEVICERESULT: size, guid, hw, hel */
    memcpy(r + 1, s_hal_guid, 16);
    fill_devdesc(r + 5, 1);
    fill_devdesc(r + 5 + 0xCC / 4, 0);
    g_eax = 0;
    SHIM_RET(3);
}

void d3d_face_on_ddraw(Face *f, void *ddraw) { face_init(f, &s_vt_d3d2, ddraw); }

/* ---- IDirect3DDevice2 -------------------------------------------------------------------- */
static void dv_AddRef(void) { D3DDevice *d = THIS_OBJ(D3DDevice); g_eax = (uint32_t)++d->refs; SHIM_RET(1); }
static void dv_Release(void) { D3DDevice *d = THIS_OBJ(D3DDevice); g_eax = (uint32_t)(d->refs > 0 ? --d->refs : 0); SHIM_RET(1); }
static void dv_GetCaps(void)
{
    fill_devdesc(ARGP(uint32_t *, 1), 1);
    fill_devdesc(ARGP(uint32_t *, 2), 0);
    g_eax = 0;
    SHIM_RET(3);
}
static void dv_Zero2(void) { g_eax = 0; SHIM_RET(2); }

/* EnumTextureFormats(cb, ctx): ARGB1555, ARGB4444, RGB565 */
static void dv_EnumTextureFormats(void)
{
    static const uint32_t fmts[3][5] = {
        { 0x41, 0x7C00, 0x03E0, 0x001F, 0x8000 },
        { 0x41, 0x0F00, 0x00F0, 0x000F, 0xF000 },
        { 0x40, 0xF800, 0x07E0, 0x001F, 0x0000 },
    };
    uint32_t d[27], a[2];
    int i;
    for (i = 0; i < 3; i++) {
        memset(d, 0, sizeof d);
        d[0] = 0x6C;
        d[1] = 0x1000 | 0x1;
        d[0x48 / 4] = 32; d[0x4C / 4] = fmts[i][0]; d[0x54 / 4] = 16;
        d[0x58 / 4] = fmts[i][1]; d[0x5C / 4] = fmts[i][2]; d[0x60 / 4] = fmts[i][3]; d[0x64 / 4] = fmts[i][4];
        d[0x68 / 4] = 0x1000;
        a[0] = (uint32_t)(uintptr_t)d; a[1] = ARG(2);
        if (!guest_call(ARG(1), 2, a)) break;
    }
    g_eax = 0;
    SHIM_RET(3);
}

static void dv_BeginScene(void) { D3DDevice *d = THIS_OBJ(D3DDevice); d3d_frame_start(d->target); g_eax = 0; SHIM_RET(1); }
static void dv_EndScene(void) { rnd_flush(); g_eax = 0; SHIM_RET(1); }
static void dv_SetCurrentViewport(void)
{
    D3DDevice *d = THIS_OBJ(D3DDevice);
    Face *f = ARGP(Face *, 1);
    d->cur_vp = f ? (D3DViewport *)f->obj : NULL;
    g_eax = 0;
    SHIM_RET(2);
}
static void dv_GetCurrentViewport(void)
{
    D3DDevice *d = THIS_OBJ(D3DDevice);
    MEM32(ARG(1)) = d->cur_vp ? FACE_PTR(&d->cur_vp->face) : 0;
    if (d->cur_vp) d->cur_vp->refs++;
    g_eax = 0;
    SHIM_RET(2);
}
static void dv_GetRenderTarget(void)
{
    D3DDevice *d = THIS_OBJ(D3DDevice);
    MEM32(ARG(1)) = d->target ? FACE_PTR(&d->target->face) : 0;
    if (d->target) d->target->refs++;
    g_eax = 0;
    SHIM_RET(2);
}
static void dv_SetRenderTarget(void)
{
    D3DDevice *d = THIS_OBJ(D3DDevice);
    d->target = dd_surf(ARG(1));
    g_eax = 0;
    SHIM_RET(3);
}

static void dv_GetRenderState(void)
{
    D3DDevice *d = THIS_OBJ(D3DDevice);
    uint32_t st = ARG(1);
    MEM32(ARG(2)) = st < 64 ? d->rs[st] : 0;
    g_eax = 0;
    SHIM_RET(3);
}

static void dv_SetRenderState(void)
{
    D3DDevice *d = THIS_OBJ(D3DDevice);
    uint32_t st = ARG(1), v = ARG(2);
    if (st < 64) {
        d->rs[st] = v;
        if (st == 3) { d->rs[44] = v; d->rs[45] = v; }   /* TEXTUREADDRESS: both */
    }
    g_eax = 0;
    SHIM_RET(3);
}

static void dv_Zero3(void) { g_eax = 0; SHIM_RET(3); }   /* light states, transforms */

static void build_state(D3DDevice *d, RState *st)
{
    DDSurf *t = (DDSurf *)handle_get(d->rs[1], 1);
    uint32_t tb = d->rs[21];
    memset(st, 0, sizeof *st);
    if (d->cur_vp) {
        /* The viewport clips: 1P vs 2P draws each player in a half of the
         * screen (640 x 240 at y 0 and 240) and leaves the clipping to it,
         * its vertices reaching far past. A whole-screen one clips nothing. */
        const uint32_t *vp = d->cur_vp->vp;
        int sw, sh;
        win_screen_size(&sw, &sh);
        if (vp[3] && vp[4] && ((int)vp[1] > 0 || (int)vp[2] > 0 || (int)(vp[1] + vp[3]) < sw || (int)(vp[2] + vp[4]) < sh)) {
            st->clip_x0 = (int)vp[1];
            st->clip_y0 = (int)vp[2];
            st->clip_x1 = (int)(vp[1] + vp[3]);
            st->clip_y1 = (int)(vp[2] + vp[4]);
        }
    }
    if (t && !t->dead) {
        if (t->tex_dirty || !t->gltex) tex_upload(t);
        st->tex = t->gltex;
        st->tex_alpha = t->tex_has_alpha;
        st->tex_alpha_fmt = (t->pf_flags & 1) && t->amask;
    }
    st->zenable = d->rs[7] != 0;
    st->zwrite = d->rs[14] != 0;
    st->zfunc = (int)d->rs[23];
    st->blend = d->rs[27] != 0;
    st->srcblend = (int)d->rs[19];
    st->dstblend = (int)d->rs[20];
    st->alphatest = d->rs[15] != 0;
    st->alpharef = (int)(d->rs[24] & 255);
    st->alphafunc = (int)d->rs[25];
    st->cull = (int)d->rs[22];
    st->shade = d->rs[9] == 1 ? 1 : 2;
    st->texblend = (int)tb;
    st->filter = d->rs[17] == 1 && d->rs[18] == 1 ? 1 : 2;
    st->wrap_u = (int)(d->rs[44] ? d->rs[44] : 1);
    st->wrap_v = (int)(d->rs[45] ? d->rs[45] : 1);
    st->fog = d->rs[28] != 0;
    st->fogcolor = d->rs[34];
}

/* draw calls since the last read, textured / not (port.c: the ending's log) */
static unsigned s_cnt_tex, s_cnt_flat;
void d3d_frame_counts(unsigned *tex, unsigned *flat)
{
    if (tex) { *tex = s_cnt_tex; *flat = s_cnt_flat; return; }
    s_cnt_tex = s_cnt_flat = 0;
}

static void draw(D3DDevice *d, uint32_t prim, uint32_t vtype, uint32_t verts, uint32_t n, uint32_t idx, uint32_t nidx)
{
    RState st;
    if (vtype != 3) {
        static int once;
        if (!once) { once = 1; rt_log("d3d: vertex type %u not supported (only TL vertices)\n", vtype); }
        return;
    }
    d3d_frame_start(d->target);
    build_state(d, &st);
    if (st.tex) s_cnt_tex++; else s_cnt_flat++;
    s_frame_tris += idx ? nidx / 3 : (n > 2 ? n - 2 : 0);
    {   /* RALLY_LOG_XRANGE=1: extent of the vertices the game draws (every 2000 draws) */
        static int on = -1;
        static unsigned cnt, outside;
        static float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
        if (on < 0) on = getenv("RALLY_LOG_XRANGE") != NULL;
        if (on) {
            const RVertex *v = (const RVertex *)(uintptr_t)verts;
            uint32_t i;
            for (i = 0; i < n; i++) {
                if (v[i].x < x0) x0 = v[i].x;
                if (v[i].x > x1) x1 = v[i].x;
                if (v[i].y < y0) y0 = v[i].y;
                if (v[i].y > y1) y1 = v[i].y;
                if (v[i].x < -1.0f || v[i].x > 641.0f) outside++;
            }
            if (++cnt % 2000 == 0) {
                rt_log("xrange: x %.1f..%.1f y %.1f..%.1f, vertices outside 0..640: %u\n", x0, x1, y0, y1, outside);
                x0 = y0 = 1e9f; x1 = y1 = -1e9f; outside = 0;
            }
        }
    }
    {   /* RALLY_LOG_QUADS=N: every draw of one frame in N, in a race (mode 3) */
        static int every = -1;
        if (every < 0) every = getenv("RALLY_LOG_QUADS") ? atoi(getenv("RALLY_LOG_QUADS")) : 0;
        if (every > 0 && MEM32(IMG(0x005747D8u)) == 3 && s_frameno % (unsigned)every == 0) {
            const RVertex *v = (const RVertex *)(uintptr_t)verts;
            float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
            uint32_t i;
            for (i = 0; i < n; i++) {
                if (v[i].x < x0) x0 = v[i].x;
                if (v[i].x > x1) x1 = v[i].x;
                if (v[i].y < y0) y0 = v[i].y;
                if (v[i].y > y1) y1 = v[i].y;
            }
            rt_log("q f%u p%u n%u i%u z%d/%d tex%u x %.1f..%.1f y %.1f..%.1f z0 %.4f rhw %.4f c %08X uv %.3f,%.3f from 0x%08X\n",
                   s_frameno, prim, n, nidx, st.zenable, st.zwrite, st.tex, x0, x1, y0, y1, v[0].z, v[0].rhw, v[0].color,
                   v[0].u, v[0].v, g_cur_func);
        }
    }
    {   /* RALLY_LOG_ALPHA=1: share of triangles drawn with vertex alpha < 255 */
        static int on = -1;
        static unsigned tot, low, frames;
        static uint32_t lastframe;
        if (on < 0) on = getenv("RALLY_LOG_ALPHA") != NULL;
        if (on) {
            const RVertex *v = (const RVertex *)(uintptr_t)verts;
            uint32_t i;
            for (i = 0; i < n; i++) { tot++; if ((v[i].color >> 24) < 255) low++; }
            if (++frames % 20000 == 0) rt_log("vertices: %u, alpha < 255: %u (%u%%)\n", tot, low, tot ? low * 100 / tot : 0);
            (void)lastframe;
        }
    }
    {   /* RALLY_LOG_DRAW=1: each distinct state the game draws with, once;
         * always in the result screens / replays (mode 73: the ending's
         * credits), with the texture's size */
        static int on = -1, nseen;
        static uint32_t seen[256];
        int m73 = MEM32(IMG(0x005747D8u)) == 73;
        if (on < 0) on = getenv("RALLY_LOG_DRAW") != NULL;
        if ((on || m73) && nseen < 256) {
            const RVertex *v = (const RVertex *)(uintptr_t)verts;
            uint32_t amin = 255, amax = 0, i, key;
            for (i = 0; i < n; i++) {
                uint32_t a = v[i].color >> 24;
                if (a < amin) amin = a;
                if (a > amax) amax = a;
            }
            DDSurf *tx = (DDSurf *)handle_get(d->rs[1], 1);
            int tw = tx && st.tex ? tx->w : 0, th = tx && st.tex ? tx->h : 0;
            key = (uint32_t)st.blend | (uint32_t)st.srcblend << 1 | (uint32_t)st.dstblend << 5 | (uint32_t)st.texblend << 9 |
                  (uint32_t)st.tex_alpha_fmt << 13 | (uint32_t)(st.tex != 0) << 14 | (uint32_t)st.alphatest << 15 |
                  (uint32_t)st.zenable << 16 | (uint32_t)st.fog << 17 | (amin >> 6) << 18 | (amax >> 6) << 20 | (uint32_t)st.tex_alpha << 22 |
                  (uint32_t)(tw > 256 || th > 256) << 23 | (uint32_t)st.wrap_u << 24 | (uint32_t)st.alphafunc << 26 | (uint32_t)m73 << 30;
            for (i = 0; i < (uint32_t)nseen && seen[i] != key; i++) {}
            if (i == (uint32_t)nseen) {
                seen[nseen++] = key;
                rt_log("draw state%s: blend %d %d/%d texblend %d tex %d (%dx%d) alphafmt %d texalpha %d atest %d func %d ref %d"
                       " z %d fog %d wrap %d/%d vertex alpha %u..%u (n=%u, from 0x%08X)\n", m73 ? " (mode 73)" : "",
                       st.blend, st.srcblend, st.dstblend, st.texblend, st.tex != 0, tw, th, st.tex_alpha_fmt, st.tex_alpha,
                       st.alphatest, st.alphafunc, st.alpharef, st.zenable, st.fog, st.wrap_u, st.wrap_v, amin, amax, n, g_cur_func);
            }
        }
    }
    {   /* widescreen race (rnd_frame_wide): a screen-wide quad spans exactly
         * 0..640 and would leave the sides of the picture black.  The sky (a
         * textured strip: left, right, left, right) carries on past the
         * edges, wrapped; full-screen fades are widened. */
        float ext = rnd_wide_ext(), hud = rnd_hud_shift();
        const RVertex *v = (const RVertex *)(uintptr_t)verts;
        static RVertex tmp[8];
        uint32_t i;
        if (st.tex && st.wrap_u == 1 && n == 4 && prim == 5 && !idx) {
            /* the course's sky (a textured strip right across the screen,
             * its u wrapping): a course is on screen (d3d_sky_seen) */
            int sw, sh;
            win_screen_size(&sw, &sh);
            if (v[0].x >= -1.5f && v[0].x <= 0.5f && v[1].x >= sw - 1.5f && v[1].x <= sw + 1.5f) s_sky_frame = s_frameno + 1;
        }
        if (hud != 0 && g_cur_func == 0x004651C0u && n <= 8 && !idx) {
            /* the tachometer's needle (a triangle over the 2D HUD): with it */
            for (i = 0; i < n; i++) { tmp[i] = v[i]; tmp[i].x -= hud; }
            v = tmp;
        } else if (ext > 0 && n >= 3 && n <= 8 && !idx) {
            int sw, sh, edge = 1, left = 0, right = 0;
            win_screen_size(&sw, &sh);
            for (i = 0; i < n && edge; i++) {
                if (v[i].x >= -1.5f && v[i].x <= 0.5f) left = 1;
                else if (v[i].x >= sw - 1.5f && v[i].x <= sw + 1.5f) right = 1;
                else edge = 0;
            }
            if (edge && left && right) {
                if (st.tex && n == 4 && prim == 5 && v[0].x < 1 && v[2].x < 1 && v[1].x > 1 && v[3].x > 1) {
                    /* the sky panorama repeats every screen width (u wraps):
                     * carried on past both edges it is seamless and scrolls
                     * with the middle (a mirror scrolled the other way). A
                     * clamped one (the stage previews, the ending's scenes)
                     * is carried on the same way, wrapped: the panorama goes
                     * on rather than turning back at the 4:3 edges. */
                    float su0 = (v[1].u - v[0].u) / (v[1].x - v[0].x), sv0 = (v[1].v - v[0].v) / (v[1].x - v[0].x);
                    float su1 = (v[3].u - v[2].u) / (v[3].x - v[2].x), sv1 = (v[3].v - v[2].v) / (v[3].x - v[2].x);
                    RVertex w[4];
                    st.wrap_u = 1;
                    w[0] = v[0]; w[0].x -= ext; w[0].u -= su0 * ext; w[0].v -= sv0 * ext;
                    w[1] = v[1]; w[1].x += ext; w[1].u += su0 * ext; w[1].v += sv0 * ext;
                    w[2] = v[2]; w[2].x -= ext; w[2].u -= su1 * ext; w[2].v -= sv1 * ext;
                    w[3] = v[3]; w[3].x += ext; w[3].u += su1 * ext; w[3].v += sv1 * ext;
                    rnd_draw((int)prim, w, 4, NULL, 0, &st);
                    return;
                }
                for (i = 0; i < n; i++) {
                    tmp[i] = v[i];
                    tmp[i].x = v[i].x <= 0.5f ? v[i].x - ext : v[i].x + ext;
                }
                v = tmp;
            }
        }
        rnd_draw((int)prim, v, (int)n, (const uint16_t *)(uintptr_t)idx, (int)nidx, &st);
    }
}

/* ---- the PC renderer's quads, sent (0x00463090) ------------------------------
 * In C (tools/run_lift.py NATIVE): ~1200 quads a frame in a race, each a
 * SetRenderState (its texture) and a DrawPrimitive through the COM vtable,
 * which lifted cost a lifted indirect call and the shim's argument handling
 * apiece. The same calls, made on the device directly. The quad states are
 * the port's larger array (g_rally_quad_state, the patches at 0x463168 and
 * 0x46322E in the lifted one). */
void sub_00463090_lifted(void);
extern uint32_t g_rally_quad_state[];

static void dev_rs(D3DDevice *d, uint32_t st, uint32_t v)
{
    d->rs[st] = v;
    if (st == 3) { d->rs[44] = v; d->rs[45] = v; }
}

static void dev_quad(D3DDevice *d, uint32_t verts)
{
    int ph = g_perf_phase;
    g_perf_phase = PH_D3D;
    draw(d, 5, 3, verts, 4, 0, 0);
    g_perf_phase = ph;
}

static void dev_viewport(D3DDevice *d, uint32_t face)
{
    Face *f = (Face *)(uintptr_t)face;
    d->cur_vp = f ? (D3DViewport *)f->obj : NULL;
}

void rally_native_quad_flush(void)
{
    Face *f = (Face *)(uintptr_t)MEM32(IMG(0x005DFB00u));
    D3DDevice *d;
    uint32_t i, v, *q;
    if (rally_native_mode() == 1 || !f || f->vtbl != (uint32_t)(uintptr_t)&s_vt_dev) { sub_00463090_lifted(); return; }
    g_cur_func = 0x00463090u;
    d = (D3DDevice *)f->obj;
    d3d_frame_start(d->target);                                   /* BeginScene */
    if (MEM32(IMG(0x00573654u)) && (int32_t)MEM32(IMG(0x005747D8u)) <= 7) {
        dev_viewport(d, MEM32(IMG(0x005DFB10u)));
        dev_rs(d, 1, MEM32(IMG(0x0083BB90u) + MEM32(IMG(0x0057364Cu)) * 4u));
        dev_rs(d, 3, 1);
        for (i = 0, v = IMG(0x0084D910u); i < MEM32(IMG(0x00573650u)); i++, v += 0x80u) dev_quad(d, v);
        dev_rs(d, 3, 3);
        MEM32(IMG(0x00573650u)) = 0;
    }
    dev_viewport(d, MEM32(IMG(0x005DFB04u)));
    q = g_rally_quad_state;
    v = MEM32(IMG(0x00848F70u));
    for (i = 0; i < MEM32(IMG(0x00573624u)); i++, q += 2, v += 0x80u) {
        dev_rs(d, 1, q[0]);
        if (q[1] == 0) dev_quad(d, v);
        if (q[1] & 1) { dev_rs(d, 9, 2); dev_quad(d, v); dev_rs(d, 9, 1); }        /* gouraud */
        else if (q[1] & 8) { dev_rs(d, 3, 1); dev_quad(d, v); dev_rs(d, 3, 3); }  /* wrapping */
    }
    MEM32(IMG(0x00BBB16Cu)) = (uint32_t)(uintptr_t)g_rally_quad_state;
    MEM32(IMG(0x00573624u)) = 0;
    MEM32(IMG(0x00BBB160u)) = MEM32(IMG(0x00848F70u));
    guest_call(IMGC(0x004651C0u), 0, NULL);                       /* the tachometer's needle */
    g_cur_func = 0x00463090u;
    rnd_flush();                                                  /* EndScene */
    g_eax = 0;
    SHIM_RET_CDECL();
}

/* DrawPrimitive(prim, vtype, verts, count, flags) */
static void dv_DrawPrimitive(void)
{
    int ph = g_perf_phase;
    g_perf_phase = PH_D3D;
    draw(THIS_OBJ(D3DDevice), ARG(1), ARG(2), ARG(3), ARG(4), 0, 0);
    g_perf_phase = ph;
    g_eax = 0;
    SHIM_RET(6);
}

/* DrawIndexedPrimitive(prim, vtype, verts, nverts, idx, nidx, flags) */
static void dv_DrawIndexedPrimitive(void)
{
    int ph = g_perf_phase;
    g_perf_phase = PH_D3D;
    draw(THIS_OBJ(D3DDevice), ARG(1), ARG(2), ARG(3), ARG(4), ARG(5), ARG(6));
    g_perf_phase = ph;
    g_eax = 0;
    SHIM_RET(8);
}

void d3d_init_vtables(void)
{
    vtbl_t *v = &s_vt_d3d2;
    com_vtbl_init(v, "IDirect3D2");
    VT_SET(v, 0x00, d3_QueryInterface);
    VT_SET(v, 0x04, d3_AddRef);
    VT_SET(v, 0x08, d3_Release);
    VT_SET(v, 0x0C, d3_EnumDevices);
    VT_SET(v, 0x14, d3_CreateMaterial);
    VT_SET(v, 0x18, d3_CreateViewport);
    VT_SET(v, 0x1C, d3_FindDevice);
    VT_SET(v, 0x20, d3_CreateDevice);

    v = &s_vt_dev;
    com_vtbl_init(v, "IDirect3DDevice2");
    VT_SET(v, 0x04, dv_AddRef);
    VT_SET(v, 0x08, dv_Release);
    VT_SET(v, 0x0C, dv_GetCaps);
    VT_SET(v, 0x18, dv_Zero2);       /* AddViewport */
    VT_SET(v, 0x1C, dv_Zero2);       /* DeleteViewport */
    VT_SET(v, 0x24, dv_EnumTextureFormats);
    VT_SET(v, 0x28, dv_BeginScene);
    VT_SET(v, 0x2C, dv_EndScene);
    VT_SET(v, 0x34, dv_SetCurrentViewport);
    VT_SET(v, 0x38, dv_GetCurrentViewport);
    VT_SET(v, 0x3C, dv_SetRenderTarget);
    VT_SET(v, 0x40, dv_GetRenderTarget);
    VT_SET(v, 0x58, dv_GetRenderState);
    VT_SET(v, 0x5C, dv_SetRenderState);
    VT_SET(v, 0x64, dv_Zero3);       /* SetLightState */
    VT_SET(v, 0x68, dv_Zero3);       /* SetTransform */
    VT_SET(v, 0x74, dv_DrawPrimitive);
    VT_SET(v, 0x78, dv_DrawIndexedPrimitive);

    v = &s_vt_vp;
    com_vtbl_init(v, "IDirect3DViewport2");
    VT_SET(v, 0x04, v_AddRef);
    VT_SET(v, 0x08, v_Release);
    VT_SET(v, 0x0C, v_Zero2);        /* Initialize */
    VT_SET(v, 0x10, v_GetViewport);
    VT_SET(v, 0x14, v_SetViewport);
    VT_SET(v, 0x20, v_SetBackground);
    VT_SET(v, 0x24, v_GetBackground);
    VT_SET(v, 0x30, v_Clear);
    VT_SET(v, 0x40, v_GetViewport);
    VT_SET(v, 0x44, v_SetViewport2);

    v = &s_vt_mat;
    com_vtbl_init(v, "IDirect3DMaterial2");
    VT_SET(v, 0x04, m_AddRef);
    VT_SET(v, 0x08, m_Release);
    VT_SET(v, 0x0C, m_SetMaterial);
    VT_SET(v, 0x10, m_GetMaterial);
    VT_SET(v, 0x14, m_GetHandle);

    v = &s_vt_tex;
    com_vtbl_init(v, "IDirect3DTexture2");
    VT_SET(v, 0x00, t_QueryInterface);
    VT_SET(v, 0x04, t_AddRef);
    VT_SET(v, 0x08, t_Release);
    VT_SET(v, 0x0C, t_GetHandle);
    VT_SET(v, 0x10, t_PaletteChanged);
    VT_SET(v, 0x14, t_Load);
}
