/* render.h - the OpenGL 1.x backend behind Direct3D and the DirectDraw
 * presenter (Windows opengl32 / vitaGL). Plain C types only. */
#ifndef RENDER_H
#define RENDER_H
#include <stdint.h>

typedef struct RVertex { float x, y, z, rhw; uint32_t color, specular; float u, v; } RVertex;  /* D3DTLVERTEX */

enum { RP_POINTS = 1, RP_LINES, RP_LINESTRIP, RP_TRIANGLES, RP_TRISTRIP, RP_TRIFAN };

typedef struct RState {
    uint32_t tex;                /* GL texture, 0 = none */
    int tex_alpha;               /* the texture has transparent texels */
    int tex_alpha_fmt;           /* its format has an alpha channel (D3D MODULATE takes that alpha) */
    int zenable, zwrite, zfunc;  /* D3DCMPFUNC */
    int blend, srcblend, dstblend;
    int alphatest, alpharef, alphafunc;
    int cull;                    /* D3DCULL */
    int shade;                   /* 1 flat, 2 gouraud */
    int texblend;                /* D3DTEXTUREBLEND: 1 decal, 2 modulate, 3 decalalpha, 4 modulatealpha, 7 copy */
    int filter;                  /* 1 nearest, 2 linear */
    int wrap_u, wrap_v;          /* 1 wrap, 2 mirror, 3 clamp */
    int fog;
    uint32_t fogcolor;
    int clip_x0, clip_y0, clip_x1, clip_y1;   /* the game's viewport when smaller than the screen (1P vs 2P's
                                                * halves), game pixels; all 0 = none */
} RState;

void rnd_init(void);
void rnd_set_game_size(int w, int h);       /* the display mode (640x480 / 320x240) */
void rnd_set_wide(int on);                  /* widescreen: 16:9 picture, Hor+ 3D */
void rnd_frame_wide(int live, int hud);     /* the frames from now: Hor+ 3D (a race), HUD at the edges */
float rnd_wide_ext(void);                   /* game pixels the 3D adds on each side (0 = 4:3) */
float rnd_hud_shift(void);                  /* the HUD's shift to the edges (0 = none) */
void rnd_side_bars(int *left, int *right);  /* window pixels beside the 4:3 picture (0 in a wide race) */
void rnd_stretch_next_frame(void);          /* the next opaque frame16 is the 3D backdrop: fill the picture */
void rnd_begin_frame(void);                 /* lay out the window, clear */
void rnd_present(void);                     /* finish the frame and show it */

/* UI in window pixels (menu.c): begin, quads (tex 0 = flat colour), end */
void rnd_window_size(int *w, int *h);
void rnd_ui_begin(void);
void rnd_ui_quad(uint32_t tex, float u0, float v0, float u1, float v1,
                 float x0, float y0, float x1, float y1, uint32_t argb);
void rnd_ui_end(void);
/* keep the finished picture (before the swap), and draw it again */
void rnd_capture(void);
void rnd_draw_capture(uint32_t argb);

/* 3D: game coordinates (TL vertices) */
void rnd_draw(int prim, const RVertex *v, int n, const uint16_t *idx, int nidx, const RState *st);
void rnd_clear(int color, int depth, uint32_t argb, const int32_t *rects, int nrects);
void rnd_flush(void);

/* textures (RGBA8888, power-of-two sizes not required) */
uint32_t rnd_tex_new(void);
void rnd_tex_upload(uint32_t tex, int w, int h, const uint32_t *rgba);
void rnd_tex_upload_3d(uint32_t tex, int w, int h, const uint32_t *rgba);   /* a D3D texture: also in the atlas */
void rnd_tex_free(uint32_t tex);

/* a 16-bit RGB565 frame over the whole game screen; overlay: pixels equal
 * to sentinel are transparent (2D drawn over the 3D) */
void rnd_draw_frame16(const uint16_t *px, int w, int h, int pitch_px, int overlay, uint16_t sentinel);
/* the HUD conversion in flight (another thread) reads px: wait for it before writing px (NULL: any) */
void rnd_overlay_wait_for(const void *px);

#endif
