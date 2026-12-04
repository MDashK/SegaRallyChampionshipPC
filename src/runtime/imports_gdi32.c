/* imports_gdi32.c - GDI32 for the game: device contexts on DirectDraw
 * surfaces and the screen, objects as handles.
 *
 * The game uses GDI for little: matching a colour to the surface format
 * (SetPixel + Lock, the DirectX samples' DDColorMatch), the debug FPS and
 * mode text, and debug polygons. Pixels are real on surface DCs; text and
 * shapes are not drawn (debug only).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "rally.h"
#include "win.h"
#include "dx.h"
#include "render.h"

typedef struct {
    int used, drawn;
    DDSurf *surf;                /* NULL: the screen */
    uint32_t font, pen, brush;
    uint32_t text, bk;
    int bkmode;
} dc_t;
#define MAX_DC 8
static dc_t s_dc[MAX_DC];        /* 0: the screen DC (HDC_BASE) */

typedef struct { int used, kind, height; uint32_t color; } gobj_t;   /* 1 font, 2 pen, 3 brush */
#define MAX_GOBJ 64
static gobj_t s_obj[MAX_GOBJ];

static dc_t *dc(uint32_t h)
{
    uint32_t i = h - HDC_BASE;
    if (h < HDC_BASE || i >= MAX_DC) return NULL;
    if (i == 0) { s_dc[0].used = 1; return &s_dc[0]; }
    return s_dc[i].used ? &s_dc[i] : NULL;
}

uint32_t gdi_dc_for_surface(DDSurf *s)
{
    rnd_overlay_wait_for(s->pixels);
    int i;
    for (i = 1; i < MAX_DC; i++)
        if (!s_dc[i].used) {
            memset(&s_dc[i], 0, sizeof s_dc[i]);
            s_dc[i].used = 1;
            s_dc[i].surf = s;
            s_dc[i].bkmode = 2;
            s_dc[i].bk = 0xFFFFFF;
            return HDC_BASE + (uint32_t)i;
        }
    rt_log("gdi: out of DCs\n");
    return HDC_BASE;
}

int gdi_dc_release(uint32_t h)
{
    uint32_t i = h - HDC_BASE;
    int drawn = 0;
    if (h > HDC_BASE && i < MAX_DC) { drawn = s_dc[i].drawn; s_dc[i].used = 0; }
    return drawn;
}

static uint32_t obj_new(int kind, int height, uint32_t color)
{
    int i;
    for (i = 0; i < MAX_GOBJ; i++)
        if (!s_obj[i].used) {
            s_obj[i].used = 1; s_obj[i].kind = kind; s_obj[i].height = height; s_obj[i].color = color;
            return HGDI_BASE + (uint32_t)i;
        }
    return HGDI_BASE + MAX_GOBJ;   /* still a non-zero handle */
}

static gobj_t *obj(uint32_t h)
{
    uint32_t i = h - HGDI_BASE;
    return h >= HGDI_BASE && i < MAX_GOBJ && s_obj[i].used ? &s_obj[i] : NULL;
}

/* COLORREF (0x00BBGGRR) <-> the surface's pixel */
static uint32_t to_pixel(const DDSurf *s, uint32_t c)
{
    uint32_t r = c & 255, g = (c >> 8) & 255, b = (c >> 16) & 255;
    if (s->bpp == 16) {
        if (s->gmask == 0x07E0) return ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
        return ((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3);
    }
    if (s->bpp == 32) return (r << 16) | (g << 8) | b;
    return r;
}
static uint32_t from_pixel(const DDSurf *s, uint32_t p)
{
    uint32_t r, g, b;
    if (s->bpp == 16) {
        if (s->gmask == 0x07E0) { r = (p >> 11) << 3; g = ((p >> 5) & 63) << 2; b = (p & 31) << 3; }
        else { r = ((p >> 10) & 31) << 3; g = ((p >> 5) & 31) << 3; b = (p & 31) << 3; }
    } else if (s->bpp == 32) { r = (p >> 16) & 255; g = (p >> 8) & 255; b = p & 255; }
    else r = g = b = p & 255;
    return r | (g << 8) | (b << 16);
}

static void g_GetDeviceCaps(void)
{
    int w, h;
    win_screen_size(&w, &h);
    switch (ARG(1)) {
    case 8: g_eax = (uint32_t)w; break;     /* HORZRES */
    case 10: g_eax = (uint32_t)h; break;    /* VERTRES */
    case 12: g_eax = 16; break;             /* BITSPIXEL */
    case 14: g_eax = 1; break;              /* PLANES */
    case 24: g_eax = 0xFFFFFFFFu; break;    /* NUMCOLORS */
    case 88: case 90: g_eax = 96; break;    /* LOGPIXELS */
    default: g_eax = 0; break;
    }
    SHIM_RET(2);
}

static void g_SelectObject(void)
{
    dc_t *d = dc(ARG(0));
    gobj_t *o = obj(ARG(1));
    uint32_t *slot = NULL;
    g_eax = 0;
    if (d) {
        int kind = o ? o->kind : 3;
        slot = kind == 1 ? &d->font : kind == 2 ? &d->pen : &d->brush;
        g_eax = *slot ? *slot : HGDI_BASE + MAX_GOBJ;
        *slot = ARG(1);
    }
    SHIM_RET(2);
}

static void g_CreateFontA(void) { g_eax = obj_new(1, (int)ARG(0) < 0 ? -(int)ARG(0) : (int)ARG(0), 0); SHIM_RET(14); }
static void g_CreatePen(void) { g_eax = obj_new(2, 0, ARG(2)); SHIM_RET(3); }
static void g_CreateSolidBrush(void) { g_eax = obj_new(3, 0, ARG(0)); SHIM_RET(1); }
static void g_GetStockObject(void) { g_eax = HGDI_BASE + 0x100u + ARG(0); SHIM_RET(1); }
static void g_DeleteObject(void) { gobj_t *o = obj(ARG(0)); if (o) o->used = 0; g_eax = 1; SHIM_RET(1); }

static void g_SetBkMode(void) { dc_t *d = dc(ARG(0)); g_eax = d ? (uint32_t)d->bkmode : 0; if (d) d->bkmode = (int)ARG(1); SHIM_RET(2); }
static void g_SetBkColor(void) { dc_t *d = dc(ARG(0)); g_eax = d ? d->bk : 0; if (d) d->bk = ARG(1); SHIM_RET(2); }
static void g_SetTextColor(void) { dc_t *d = dc(ARG(0)); g_eax = d ? d->text : 0; if (d) d->text = ARG(1); SHIM_RET(2); }

static int font_h(dc_t *d)
{
    gobj_t *f = d ? obj(d->font) : NULL;
    return f && f->height > 0 ? f->height : 16;
}

static void g_GetTextExtentPointA(void)
{
    dc_t *d = dc(ARG(0));
    int32_t *sz = ARGP(int32_t *, 3);
    int h = font_h(d);
    sz[0] = (int32_t)ARG(2) * (h / 2);
    sz[1] = h;
    g_eax = 1;
    SHIM_RET(4);
}

static void g_TextOutA(void) { g_eax = 1; SHIM_RET(5); }
static void g_ExtTextOutA(void) { g_eax = 1; SHIM_RET(8); }

static void g_SetPixel(void)
{
    dc_t *d = dc(ARG(0));
    int x = (int)ARG(1), y = (int)ARG(2);
    g_eax = ARG(3);
    if (d && d->surf && d->surf->pixels && x >= 0 && y >= 0 && x < d->surf->w && y < d->surf->h) {
        DDSurf *s = d->surf;
        uint32_t p = to_pixel(s, ARG(3));
        uint8_t *row = s->pixels + y * s->pitch;
        d->drawn = 1;
        if (s->bpp == 16) ((uint16_t *)row)[x] = (uint16_t)p;
        else if (s->bpp == 32) ((uint32_t *)row)[x] = p;
        else row[x] = (uint8_t)p;
        g_eax = from_pixel(s, p);
    }
    SHIM_RET(4);
}

static void g_GetPixel(void)
{
    dc_t *d = dc(ARG(0));
    int x = (int)ARG(1), y = (int)ARG(2);
    g_eax = 0xFFFFFFFFu;   /* CLR_INVALID */
    if (d && d->surf && d->surf->pixels && x >= 0 && y >= 0 && x < d->surf->w && y < d->surf->h) {
        DDSurf *s = d->surf;
        const uint8_t *row = s->pixels + y * s->pitch;
        uint32_t p = s->bpp == 16 ? ((const uint16_t *)row)[x] : s->bpp == 32 ? ((const uint32_t *)row)[x] : row[x];
        g_eax = from_pixel(s, p);
    }
    SHIM_RET(3);
}

/* ---- filled rectangles (USER32 FillRect / DrawEdge use these) ---------------- */
uint32_t gdi_brush_color(uint32_t hbr)
{
    static const uint32_t stock[6] = { 0xFFFFFF, 0xC0C0C0, 0x808080, 0x404040, 0x000000, 0 };
    static const uint32_t sys[31] = {   /* COLOR_* + 1 brushes */
        0, 0xC8C8C8, 0x804000, 0xD1B499, 0xDBCDBF, 0xFFFFFF, 0x000000, 0x000000, 0x000000, 0xFFFFFF,
        0xB4B4B4, 0xFCF7F4, 0xABABAB, 0xD77800, 0xFFFFFF, 0xC0C0C0, 0x808080, 0x808080, 0x000000, 0x000000,
        0xFFFFFF, 0x404040, 0xE0E0E0, 0x000000, 0xE1FFFF, 0x000000, 0, 0, 0, 0, 0 };
    gobj_t *o = obj(hbr);
    if (o) return o->color;
    if (hbr >= HGDI_BASE + 0x100u && hbr < HGDI_BASE + 0x106u) return stock[hbr - HGDI_BASE - 0x100u];
    if (hbr > 0 && hbr <= 31) return sys[hbr - 1];
    return 0;
}

int gdi_fill(uint32_t hdc, int x0, int y0, int x1, int y1, uint32_t colorref)
{
    dc_t *d = dc(hdc);
    DDSurf *s;
    uint32_t p;
    int x, y;
    if (!d || !d->surf || !d->surf->pixels) return 0;
    s = d->surf;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > s->w) x1 = s->w;
    if (y1 > s->h) y1 = s->h;
    p = to_pixel(s, colorref);
    d->drawn = 1;
    for (y = y0; y < y1; y++) {
        uint8_t *row = s->pixels + y * s->pitch;
        for (x = x0; x < x1; x++) {
            if (s->bpp == 16) ((uint16_t *)row)[x] = (uint16_t)p;
            else if (s->bpp == 32) ((uint32_t *)row)[x] = p;
            else row[x] = (uint8_t)p;
        }
    }
    return 1;
}

static void g_Polygon(void) { g_eax = 1; SHIM_RET(3); }
static void g_Polyline(void) { g_eax = 1; SHIM_RET(3); }
static void g_StretchDIBits(void) { g_eax = ARG(8); SHIM_RET(13); }
static void g_SetDIBitsToDevice(void) { g_eax = ARG(8); SHIM_RET(12); }

static const rally_shim_t s_gdi32[] = {
    { "GDI32", "GetDeviceCaps", g_GetDeviceCaps },
    { "GDI32", "SelectObject", g_SelectObject },
    { "GDI32", "CreateFontA", g_CreateFontA },
    { "GDI32", "CreatePen", g_CreatePen },
    { "GDI32", "CreateSolidBrush", g_CreateSolidBrush },
    { "GDI32", "GetStockObject", g_GetStockObject },
    { "GDI32", "DeleteObject", g_DeleteObject },
    { "GDI32", "SetBkMode", g_SetBkMode },
    { "GDI32", "SetBkColor", g_SetBkColor },
    { "GDI32", "SetTextColor", g_SetTextColor },
    { "GDI32", "GetTextExtentPointA", g_GetTextExtentPointA },
    { "GDI32", "TextOutA", g_TextOutA },
    { "GDI32", "ExtTextOutA", g_ExtTextOutA },
    { "GDI32", "SetPixel", g_SetPixel },
    { "GDI32", "GetPixel", g_GetPixel },
    { "GDI32", "Polygon", g_Polygon },
    { "GDI32", "Polyline", g_Polyline },
    { "GDI32", "StretchDIBits", g_StretchDIBits },
    { "GDI32", "SetDIBitsToDevice", g_SetDIBitsToDevice },
};

void imports_gdi32_init(void)
{
    imports_register(s_gdi32, (int)(sizeof s_gdi32 / sizeof s_gdi32[0]));
}
