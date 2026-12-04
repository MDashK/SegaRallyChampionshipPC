/* render.c - fixed-function OpenGL 1.x backend (Windows opengl32 / vitaGL).
 *
 * D3D TL vertices are already in screen space: each one becomes the
 * clip-space position (x*w, y*w, z*w, w) with w = 1/rhw, so GL's divide
 * gives the screen position back and texturing stays perspective-correct.
 * Both matrices stay identity. Triangles with the same state are batched.
 * The game's 640x480 screen is scaled into the window, 4:3, centred.
 */
#include <stdlib.h>
#include <string.h>
#if defined(__vita__)
#include <vitaGL.h>
#elif defined(__XBOX360__)
#include "port_gl.h"                 /* xbox360/gl_d3d9.cpp: the GL subset on D3D9 */
#else
#include <windows.h>
#include <GL/gl.h>
#endif
#include "render.h"
#include "plat.h"
#include "rally.h"
#include "perf.h"

#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F
#endif
#ifndef GL_MIRRORED_REPEAT
#define GL_MIRRORED_REPEAT 0x8370
#endif
#ifndef GL_COMBINE
#define GL_COMBINE        0x8570
#define GL_COMBINE_RGB    0x8571
#define GL_COMBINE_ALPHA  0x8572
#define GL_SOURCE0_RGB    0x8580
#define GL_SOURCE1_RGB    0x8581
#define GL_SOURCE0_ALPHA  0x8588
#define GL_OPERAND0_RGB   0x8590
#define GL_OPERAND1_RGB   0x8591
#define GL_OPERAND0_ALPHA 0x8598
#define GL_PRIMARY_COLOR  0x8577
#endif
#if !defined(GL_SOURCE0_RGB) && defined(GL_SRC0_RGB)   /* vitaGL: the GL 1.5 names */
#define GL_SOURCE0_RGB   GL_SRC0_RGB
#define GL_SOURCE1_RGB   GL_SRC1_RGB
#define GL_SOURCE0_ALPHA GL_SRC0_ALPHA
#endif
#ifndef GL_UNSIGNED_SHORT_5_6_5
#define GL_UNSIGNED_SHORT_5_6_5 0x8363
#endif
#ifndef GL_UNSIGNED_SHORT_5_5_5_1
#define GL_UNSIGNED_SHORT_5_5_5_1 0x8034
#endif

static int s_gw = 640, s_gh = 480;          /* game screen */
static int s_ww, s_wh;                      /* window */
static int s_vx, s_vy, s_vw, s_vh;          /* the 4:3 game area in the window (2D) */
static int s_px, s_py, s_pw, s_ph;          /* the picture: 16:9 in widescreen, else = the game area */
static int s_wide;                          /* widescreen requested (rnd_set_wide): 16:9 picture */
static float s_ext_full;                    /* game pixels a 16:9 3D adds on each side */
static float s_ext;                         /* this frame's: s_ext_full in a race, else 0 (4:3) */
static int s_live, s_hud;                   /* rnd_frame_wide: Hor+ 3D this frame; HUD to the edges */
static int s_stretch;                       /* the next opaque frame16 fills the picture (3D backdrop) */

#define MAXV 8192
static float s_pos[MAXV * 4], s_uv[MAXV * 2];
static uint8_t s_col[MAXV * 4];
static uint16_t s_idx[MAXV * 3];
static int s_nv, s_ni;
static RState s_bst;
static int s_bvalid;
static unsigned s_frame_no;            /* frames shown */

/* the game's software frames: two rings (opaque RGB565, overlay RGBA5551),
 * so the GPU never reads a texture while the next frame is written to it */
#define FRAME_RING 4
#define NFRAME (2 * FRAME_RING)
static GLuint s_frame_tex[NFRAME];
static int s_frame_w[NFRAME], s_frame_h[NFRAME], s_frame_next[2];
#if defined(__vita__)
static int s_frame_fmt16[NFRAME];            /* the texture is 16-bit (else RGBA8888) */
#endif
static uint16_t *s_conv;
static int s_conv_size;
/* the wide HUD's grid of cells holding overlay pixels (filled while converting) */
#define HUD_CELL_X 80
#define HUD_CELL_Y 60
static uint8_t s_occ[HUD_CELL_Y][HUD_CELL_X];

static void layout(void)
{
    int w, h;
    plat_screen_size(&w, &h);
    if (w < 16) w = 16;
    if (h < 16) h = 16;
    s_ww = w; s_wh = h;
    /* the picture: the largest 16:9 (widescreen) or 4:3 area in the window */
    if (s_wide ? w * 9 > h * 16 : w * 3 > h * 4) { s_ph = h; s_pw = s_wide ? h * 16 / 9 : h * 4 / 3; }
    else { s_pw = w; s_ph = s_wide ? w * 9 / 16 : w * 3 / 4; }
    s_px = (w - s_pw) / 2;
    s_py = (h - s_ph) / 2;
    /* the game's 4:3 area in its middle (2D: HUD, menus) */
    s_vh = s_ph;
    s_vw = s_ph * 4 / 3;
    if (s_vw > s_pw) { s_vw = s_pw; s_vh = s_pw * 3 / 4; }
    s_vx = s_px + (s_pw - s_vw) / 2;
    s_vy = s_py + (s_ph - s_vh) / 2;
    /* Hor+: the 3D spans game x -s_ext .. s_gw + s_ext over the picture;
     * only in a race (rnd_frame_wide): 4:3 screens stay 4:3 */
    s_ext_full = s_pw > s_vw ? ((float)s_gh * s_pw / s_ph - s_gw) / 2 : 0.0f;
    s_ext = s_live ? s_ext_full : 0.0f;
}

void rnd_set_wide(int on) { s_wide = on; layout(); }
void rnd_frame_wide(int live, int hud) { s_live = live; s_hud = live && hud; }
float rnd_wide_ext(void) { return s_ext; }
float rnd_hud_shift(void) { return s_hud ? s_ext : 0.0f; }
void rnd_side_bars(int *left, int *right)
{
    /* window pixels beside the 4:3 game area (no Hor+ 3D there this frame) */
    *left = s_ext > 0 ? 0 : s_vx;
    *right = s_ext > 0 ? 0 : s_ww - (s_vx + s_vw);
}
void rnd_stretch_next_frame(void) { s_stretch = 1; }

void rnd_init(void)
{
    int k;
    layout();
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glGenTextures(NFRAME, s_frame_tex);
    for (k = 0; k < NFRAME; k++) {
        glBindTexture(GL_TEXTURE_2D, s_frame_tex[k]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
}

void rnd_set_game_size(int w, int h) { s_gw = w; s_gh = h; }

static void view_game(void);

/* where the 3D goes: the whole picture in a widescreen race, else the 4:3 area */
static void view_3d(void)
{
    if (s_ext <= 0) { view_game(); return; }
    glViewport(s_px, s_py, s_pw, s_ph);
    glEnable(GL_SCISSOR_TEST);
    glScissor(s_px, s_py, s_pw, s_ph);
}

static void view_game(void)
{
    glViewport(s_vx, s_vy, s_vw, s_vh);
    glEnable(GL_SCISSOR_TEST);
    glScissor(s_vx, s_vy, s_vw, s_vh);
}

void rnd_begin_frame(void)
{
    rnd_flush();
    layout();
    glDisable(GL_SCISSOR_TEST);
    glViewport(0, 0, s_ww, s_wh);
    glDepthMask(GL_TRUE);
    glClearColor(0, 0, 0, 1);
    glClearDepth(1.0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    view_game();
}

void rnd_present(void)
{
    uint64_t t;
    rnd_flush();
    s_frame_no++;
    t = plat_time_us();
    g_perf_phase = PH_SWAP;
    plat_swap();
    g_perf_phase = PH_GAME;
    perf_add(PERF_SWAP, plat_time_us() - t);
    perf_frame();
}

/* the scissor for a rectangle of the game screen */
static void scissor_game(int x0, int y0, int x1, int y1)
{
    /* the 3D's mapping (Hor+ in widescreen); clears reaching the 4:3 edges
     * reach the picture's */
    int px = s_ext > 0 ? s_px : s_vx, pw = s_ext > 0 ? s_pw : s_vw;
    float k = pw / (s_gw + 2 * s_ext);
    int sx0 = x0 <= 0 ? px : px + (int)((x0 + s_ext) * k);
    int sx1 = x1 >= s_gw ? px + pw : px + (int)((x1 + s_ext) * k);
    int sy0 = s_vy + (s_gh - y1) * s_vh / s_gh, sy1 = s_vy + (s_gh - y0) * s_vh / s_gh;
    glScissor(sx0, sy0, sx1 - sx0, sy1 - sy0);
}

static void clear_rects(int color, int depth, uint32_t argb, const int32_t *rects, int nrects)
{
    GLbitfield m = 0;
    int i;
    rnd_flush();
    if (color) {
        glClearColor(((argb >> 16) & 255) / 255.0f, ((argb >> 8) & 255) / 255.0f, (argb & 255) / 255.0f, 1.0f);
        m |= GL_COLOR_BUFFER_BIT;
    }
    if (depth) { glDepthMask(GL_TRUE); glClearDepth(1.0); m |= GL_DEPTH_BUFFER_BIT; }
    if (!m) return;
    if (!rects || nrects <= 0) {
        scissor_game(0, 0, s_gw, s_gh);
        glClear(m);
    } else {
        for (i = 0; i < nrects; i++) {
            scissor_game(rects[i * 4], rects[i * 4 + 1], rects[i * 4 + 2], rects[i * 4 + 3]);
            glClear(m);
        }
    }
    view_game();
}

static GLenum gl_cmp(int f)
{
    static const GLenum t[] = { GL_ALWAYS, GL_NEVER, GL_LESS, GL_EQUAL, GL_LEQUAL, GL_GREATER, GL_NOTEQUAL, GL_GEQUAL, GL_ALWAYS };
    return (f >= 1 && f <= 8) ? t[f] : GL_LEQUAL;
}

static GLenum gl_blend(int b)
{
    switch (b) {
    case 1: return GL_ZERO;
    case 2: return GL_ONE;
    case 3: return GL_SRC_COLOR;
    case 4: return GL_ONE_MINUS_SRC_COLOR;
    case 5: return GL_SRC_ALPHA;
    case 6: return GL_ONE_MINUS_SRC_ALPHA;
    case 7: return GL_DST_ALPHA;
    case 8: return GL_ONE_MINUS_DST_ALPHA;
    case 9: return GL_DST_COLOR;
    case 10: return GL_ONE_MINUS_DST_COLOR;
    case 11: return GL_SRC_ALPHA_SATURATE;
    }
    return GL_ONE;
}

static GLenum gl_wrap(int a)
{
    return a == 3 ? GL_CLAMP_TO_EDGE : a == 2 ? GL_MIRRORED_REPEAT : GL_REPEAT;
}

static void tex_realize(uint32_t tex);

static void apply_state(const RState *st)
{
    if (st->tex) {
        GLint f = st->filter == 2 ? GL_LINEAR : GL_NEAREST;
        tex_realize(st->tex);
        glEnable(GL_TEXTURE_2D);
        glBindTexture(GL_TEXTURE_2D, st->tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, f);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, f);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, gl_wrap(st->wrap_u));
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, gl_wrap(st->wrap_v));
        /* D3D5 texture blends (D3DTEXTUREBLEND):
         *   DECAL 1, COPY 7: the texture;
         *   MODULATE 2: colour = texture * vertex, alpha = the texture's if
         *     its format has alpha, else the vertex's (GL_MODULATE would
         *     multiply both: every model half transparent where the game
         *     leaves other values in the vertex alpha);
         *   DECALALPHA 3: texture over the vertex colour by texture alpha;
         *   MODULATEALPHA 4: both multiplied. */
        switch (st->texblend) {
        case 1: case 7:
            glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
            break;
        case 3:
            glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_DECAL);
            break;
        case 2:
            if (st->tex_alpha_fmt) {
                glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_COMBINE);
                glTexEnvi(GL_TEXTURE_ENV, GL_COMBINE_RGB, GL_MODULATE);
                glTexEnvi(GL_TEXTURE_ENV, GL_SOURCE0_RGB, GL_TEXTURE);
                glTexEnvi(GL_TEXTURE_ENV, GL_SOURCE1_RGB, GL_PRIMARY_COLOR);
                glTexEnvi(GL_TEXTURE_ENV, GL_OPERAND0_RGB, GL_SRC_COLOR);
                glTexEnvi(GL_TEXTURE_ENV, GL_OPERAND1_RGB, GL_SRC_COLOR);
                glTexEnvi(GL_TEXTURE_ENV, GL_COMBINE_ALPHA, GL_REPLACE);
                glTexEnvi(GL_TEXTURE_ENV, GL_SOURCE0_ALPHA, GL_TEXTURE);
                glTexEnvi(GL_TEXTURE_ENV, GL_OPERAND0_ALPHA, GL_SRC_ALPHA);
                break;
            }
            /* fall through: no alpha in the texture, the vertex alpha counts */
        default:
            glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
            break;
        }
    } else {
        glDisable(GL_TEXTURE_2D);
    }
    if (st->zenable) { glEnable(GL_DEPTH_TEST); glDepthFunc(gl_cmp(st->zfunc)); }
    else glDisable(GL_DEPTH_TEST);
    glDepthMask(st->zwrite ? GL_TRUE : GL_FALSE);
    if (st->blend) { glEnable(GL_BLEND); glBlendFunc(gl_blend(st->srcblend), gl_blend(st->dstblend)); }
    else glDisable(GL_BLEND);
    if (st->alphatest) { glEnable(GL_ALPHA_TEST); glAlphaFunc(gl_cmp(st->alphafunc), st->alpharef / 255.0f); }
    else if (st->tex && st->tex_alpha) { glEnable(GL_ALPHA_TEST); glAlphaFunc(GL_GREATER, 0.0f); }
    else glDisable(GL_ALPHA_TEST);
    /* D3D culls clockwise (2) or counter-clockwise (3) triangles; y is flipped */
    if (st->cull == 2 || st->cull == 3) {
        glEnable(GL_CULL_FACE);
        glFrontFace(GL_CCW);
        glCullFace(st->cull == 2 ? GL_FRONT : GL_BACK);
    } else {
        glDisable(GL_CULL_FACE);
    }
    glShadeModel(st->shade == 1 ? GL_FLAT : GL_SMOOTH);
}

/* the game's viewport, when it is smaller than the screen (1P vs 2P): the
 * 3D's scissor (its 4:3 sides carried on to the picture's in widescreen) */
static void clip_3d(const RState *st)
{
    if (st->clip_x1 > st->clip_x0 && st->clip_y1 > st->clip_y0)
        scissor_game(st->clip_x0, st->clip_y0, st->clip_x1, st->clip_y1);
}

void rnd_flush(void)
{
    int ph = g_perf_phase;
    if (!s_ni) { s_nv = 0; return; }
    g_perf_phase = PH_GL;
    view_3d();
    clip_3d(&s_bst);
    apply_state(&s_bst);
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_COLOR_ARRAY);
    glVertexPointer(4, GL_FLOAT, 0, s_pos);
    glColorPointer(4, GL_UNSIGNED_BYTE, 0, s_col);
    if (s_bst.tex) { glEnableClientState(GL_TEXTURE_COORD_ARRAY); glTexCoordPointer(2, GL_FLOAT, 0, s_uv); }
    else glDisableClientState(GL_TEXTURE_COORD_ARRAY);
    glDrawElements(GL_TRIANGLES, s_ni, GL_UNSIGNED_SHORT, s_idx);
    perf_draw(s_ni / 3);
    glDisableClientState(GL_TEXTURE_COORD_ARRAY);
    glDisableClientState(GL_COLOR_ARRAY);
    glDisableClientState(GL_VERTEX_ARRAY);
    s_nv = s_ni = 0;
    g_perf_phase = ph;
}

static void put_verts(const RVertex *v, int n, const RState *st, const float *uvk, int a255)
{
    float sx = 2.0f / (s_gw + 2 * s_ext), sy = 2.0f / s_gh;
    int i;
    for (i = 0; i < n; i++) {
        float w = v[i].rhw > 1e-8f ? 1.0f / v[i].rhw : 1.0f;
        uint32_t c = v[i].color;
        float z = v[i].z;
        float *p = s_pos + (s_nv + i) * 4;
        uint8_t *col = s_col + (s_nv + i) * 4;
        if (z < 0) z = 0; else if (z > 1) z = 1;
        p[0] = ((v[i].x + s_ext) * sx - 1.0f) * w;
        p[1] = (1.0f - v[i].y * sy) * w;
        p[2] = (z * 2.0f - 1.0f) * w;
        p[3] = w;
        if (uvk) {   /* a texture in the atlas: its place there */
            s_uv[(s_nv + i) * 2 + 0] = v[i].u * uvk[0] + uvk[1];
            s_uv[(s_nv + i) * 2 + 1] = v[i].v * uvk[2] + uvk[3];
        } else {
            s_uv[(s_nv + i) * 2 + 0] = v[i].u;
            s_uv[(s_nv + i) * 2 + 1] = v[i].v;
        }
        if (st->fog) {
            /* vertex fog: specular alpha 255 = clear, 0 = all fog colour */
            uint32_t f = v[i].specular >> 24, nf = 255 - f;
            uint32_t fr = (st->fogcolor >> 16) & 255, fg = (st->fogcolor >> 8) & 255, fb = st->fogcolor & 255;
            /* x / 255 for x <= 255 * 255, exactly: the Vita's CPU has no
             * integer divide (a library call each, ~15000 a race frame) */
#define DIV255(x) ((((x) + 1u) + (((x) + 1u) >> 8)) >> 8)
            col[0] = (uint8_t)DIV255(((c >> 16) & 255) * f + fr * nf);
            col[1] = (uint8_t)DIV255(((c >> 8) & 255) * f + fg * nf);
            col[2] = (uint8_t)DIV255((c & 255) * f + fb * nf);
#undef DIV255
        } else {
            col[0] = (uint8_t)(c >> 16);
            col[1] = (uint8_t)(c >> 8);
            col[2] = (uint8_t)c;
        }
        col[3] = a255 ? 255 : (uint8_t)(c >> 24);
    }
}

/* lines and points as GL draws them, not batched */
static void draw_lines(int prim, const RVertex *v, int n, const uint16_t *idx, int nidx, const RState *st)
{
    GLenum mode = prim == RP_POINTS ? GL_POINTS : prim == RP_LINES ? GL_LINES : GL_LINE_STRIP;
    rnd_flush();
    view_3d();
    clip_3d(st);
    if (n > MAXV) n = MAXV;
    put_verts(v, n, st, NULL, 0);
    apply_state(st);
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_COLOR_ARRAY);
    glVertexPointer(4, GL_FLOAT, 0, s_pos);
    glColorPointer(4, GL_UNSIGNED_BYTE, 0, s_col);
    if (st->tex) { glEnableClientState(GL_TEXTURE_COORD_ARRAY); glTexCoordPointer(2, GL_FLOAT, 0, s_uv); }
    if (idx) glDrawElements(mode, nidx, GL_UNSIGNED_SHORT, idx);
    else glDrawArrays(mode, 0, n);
    perf_draw(0);
    glDisableClientState(GL_TEXTURE_COORD_ARRAY);
    glDisableClientState(GL_COLOR_ARRAY);
    glDisableClientState(GL_VERTEX_ARRAY);
}


/* ---- texture atlas -----------------------------------------------------------
 * In a race nearly every polygon has its own texture: ~1200 GL draws of ~2
 * triangles a frame, each expensive in vitaGL. The D3D textures (at most
 * 256x256, rarely uploaded in a race) are also copied into one big texture
 * with a 2-pixel border repeating their edges (filtering); a draw whose UVs
 * stay inside 0..1 uses it instead, and draws batch across textures (the
 * Daytona USA port's atlas). RALLY_NOATLAS=1 turns it off. */
#define ATL_W 4096
#define ATL_H 2048
#define ATL_G 2
#define ATL_MAXNAME 16384
#define ATL_MAXSHELF 96
#define ATL_MAXFREE 512
static GLuint s_atl_tex;
static float s_atl_white_k[2] = { 0.0f, 0.0f };   /* the white block's UV (untextured draws); < 0: none */
static int s_atl_on = -1, s_atl_stride;
static struct { short x, y, w, h; } s_atl[ATL_MAXNAME];      /* by GL name; w 0 = not in it */
static struct { int y, h, x; } s_shelf[ATL_MAXSHELF];
static int s_nshelf, s_shelf_top;
static struct { short x, y, w, h; } s_afree[ATL_MAXFREE];
static int s_nafree;
#if !defined(__vita__)
static uint32_t *s_atl_cpu;
#endif
/* a D3D texture in the atlas gets its own GL texture only when a draw
 * needs it (UVs outside 0..1: few): made from its place in the atlas */
static uint8_t s_lazy[ATL_MAXNAME];

static void atlas_put(uint32_t tex, int w, int h, const uint32_t *rgba);

static int atlas_init(void)
{
    if (s_atl_on >= 0) return s_atl_on;
    s_atl_on = getenv("RALLY_NOATLAS") == NULL;
    if (!s_atl_on) return 0;
    glGenTextures(1, &s_atl_tex);
    glBindTexture(GL_TEXTURE_2D, s_atl_tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, ATL_W, ATL_H, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
#if defined(__vita__)
    {
        SceGxmTexture *gt = vglGetGxmTexture(GL_TEXTURE_2D);
        unsigned int st = gt && sceGxmTextureGetType(gt) == SCE_GXM_TEXTURE_LINEAR_STRIDED ? sceGxmTextureGetStride(gt) : 0;
        s_atl_stride = st ? (int)(st / 4) : ((ATL_W + 7) & ~7);
        if (!vglGetTexDataPointer(GL_TEXTURE_2D)) { rt_log("render: no texture atlas\n"); s_atl_on = 0; }
        else memset(vglGetTexDataPointer(GL_TEXTURE_2D), 0, (size_t)s_atl_stride * ATL_H * 4);
    }
#else
    s_atl_stride = ATL_W;
    s_atl_cpu = (uint32_t *)calloc((size_t)ATL_W * ATL_H, 4);
    if (!s_atl_cpu) s_atl_on = 0;
#endif
    s_atl_white_k[0] = -1.0f;
    if (s_atl_on) {   /* a white block for the untextured draws (as texture name 0) */
        static const uint32_t white[16] = { 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu,
                                            0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu,
                                            0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu };
        atlas_put(0, 4, 4, white);
        if (s_atl[0].w) {
            s_atl_white_k[0] = (s_atl[0].x + ATL_G + 2.0f) / ATL_W;
            s_atl_white_k[1] = (s_atl[0].y + ATL_G + 2.0f) / ATL_H;
        }
    }
    return s_atl_on;
}

/* a free cell of (w + 2G) x (h + 2G). Freed cells (s_afree, cell sizes)
 * are reused when one is big enough, the best fitting one, and what is left
 * of it goes back to the list (a guillotine cut); else the shelf of the
 * nearest height with room (up to half as tall again), else a new shelf.
 * A course keeps ~350 textures and frees them at the next: with exact
 * sizes only, the atlas was "full" at 21% in the third race. */
static void afree_add(int x, int y, int w, int h)
{
    if (w < 8 || h < 8 || s_nafree >= ATL_MAXFREE) return;
    s_afree[s_nafree].x = (short)x; s_afree[s_nafree].y = (short)y;
    s_afree[s_nafree].w = (short)w; s_afree[s_nafree].h = (short)h;
    s_nafree++;
}

static int atlas_alloc(int w, int h, int *ox, int *oy)
{
    int i, best = -1, cw = w + 2 * ATL_G, ch = h + 2 * ATL_G;
    long waste = 0;
    for (i = 0; i < s_nafree; i++)
        if (s_afree[i].w >= cw && s_afree[i].h >= ch) {
            long wst = (long)s_afree[i].w * s_afree[i].h - (long)cw * ch;
            if (best < 0 || wst < waste) { best = i; waste = wst; }
            if (!wst) break;
        }
    if (best >= 0) {
        int fx = s_afree[best].x, fy = s_afree[best].y, fw = s_afree[best].w, fh = s_afree[best].h;
        s_afree[best] = s_afree[--s_nafree];
        *ox = fx; *oy = fy;
        if (fw - cw > fh - ch) {          /* the longer leftover keeps the full side */
            afree_add(fx + cw, fy, fw - cw, fh);
            afree_add(fx, fy + ch, cw, fh - ch);
        } else {
            afree_add(fx, fy + ch, fw, fh - ch);
            afree_add(fx + cw, fy, fw - cw, ch);
        }
        return 1;
    }
    for (i = 0; i < s_nshelf; i++)
        if (s_shelf[i].h >= ch && s_shelf[i].h <= ch + ch / 2 && s_shelf[i].x + cw <= ATL_W &&
            (best < 0 || s_shelf[i].h < s_shelf[best].h)) best = i;
    if (best >= 0) {
        *ox = s_shelf[best].x; *oy = s_shelf[best].y; s_shelf[best].x += cw;
        if (s_shelf[best].h > ch) afree_add(*ox, *oy + ch, cw, s_shelf[best].h - ch);
        return 1;
    }
    if (s_nshelf < ATL_MAXSHELF && s_shelf_top + ch <= ATL_H && cw <= ATL_W) {
        s_shelf[s_nshelf].y = s_shelf_top; s_shelf[s_nshelf].h = ch; s_shelf[s_nshelf].x = cw;
        *ox = 0; *oy = s_shelf_top;
        s_shelf_top += ch;
        s_nshelf++;
        return 1;
    }
    return 0;
}

static void atlas_release(uint32_t tex)
{
    if (!tex || tex >= ATL_MAXNAME || !s_atl[tex].w) return;
    afree_add(s_atl[tex].x, s_atl[tex].y, s_atl[tex].w + 2 * ATL_G, s_atl[tex].h + 2 * ATL_G);
    s_atl[tex].w = 0;
}

/* No room: the textures still in it packed again from the top, tallest
 * first (their cells moved through a buffer; the GPU done with the atlas
 * first). Once in a while, when a course loads. 1 if it went. */
static int atl_ch_cmp(const void *a, const void *b)
{
    const uint32_t *x = (const uint32_t *)a, *y = (const uint32_t *)b;
    return (int)s_atl[y[0]].h - (int)s_atl[x[0]].h;
}

static int atlas_repack(void)
{
    static uint32_t live[ATL_MAXNAME][2];      /* name, offset in the buffer */
    uint32_t *dst, *buf;
    size_t total = 0;
    int n = 0, i, y, lost = 0;
    long area = 0;
    for (i = 0; i < ATL_MAXNAME; i++)
        if (s_atl[i].w) {
            live[n][0] = (uint32_t)i;
            live[n][1] = (uint32_t)total;
            total += (size_t)(s_atl[i].w + 2 * ATL_G) * (size_t)(s_atl[i].h + 2 * ATL_G);
            n++;
        }
    buf = (uint32_t *)malloc(total ? total * 4 : 4);
    if (!buf) { rt_log("render: no memory to repack the atlas (%u KB)\n", (unsigned)(total / 256)); return 0; }
    rnd_flush();
#if defined(__vita__)
    glFinish();
    glBindTexture(GL_TEXTURE_2D, s_atl_tex);
    dst = (uint32_t *)vglGetTexDataPointer(GL_TEXTURE_2D);
    if (!dst) { free(buf); return 0; }
#else
    dst = s_atl_cpu;
#endif
    for (i = 0; i < n; i++) {
        int t = (int)live[i][0], cw = s_atl[t].w + 2 * ATL_G, ch = s_atl[t].h + 2 * ATL_G;
        for (y = 0; y < ch; y++)
            memcpy(buf + live[i][1] + (size_t)y * cw, dst + (size_t)(s_atl[t].y + y) * s_atl_stride + s_atl[t].x,
                   (size_t)cw * 4);
    }
    qsort(live, (size_t)n, sizeof live[0], atl_ch_cmp);
    s_nshelf = 0; s_shelf_top = 0; s_nafree = 0;
    for (i = 0; i < n; i++) {
        int t = (int)live[i][0], w = s_atl[t].w, h = s_atl[t].h, cw = w + 2 * ATL_G, ch = h + 2 * ATL_G, ax, ay;
        const uint32_t *src = buf + live[i][1];
        if (!atlas_alloc(w, h, &ax, &ay)) {    /* cannot happen (it all fitted before): keep it on its own */
            static uint32_t one[256 * 256];
            for (y = 0; y < h; y++) memcpy(one + (size_t)y * w, src + (size_t)(y + ATL_G) * cw + ATL_G, (size_t)w * 4);
            glBindTexture(GL_TEXTURE_2D, (GLuint)t);
            if (t) glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, one);
            s_lazy[t] = 0;
            s_atl[t].w = 0;
            lost++;
#if defined(__vita__)
            glBindTexture(GL_TEXTURE_2D, s_atl_tex);
#endif
            continue;
        }
        for (y = 0; y < ch; y++) memcpy(dst + (size_t)(ay + y) * s_atl_stride + ax, src + (size_t)y * cw, (size_t)cw * 4);
        s_atl[t].x = (short)ax; s_atl[t].y = (short)ay;
        area += (long)w * h;
    }
    free(buf);
    if (s_atl[0].w) {
        s_atl_white_k[0] = (s_atl[0].x + ATL_G + 2.0f) / ATL_W;
        s_atl_white_k[1] = (s_atl[0].y + ATL_G + 2.0f) / ATL_H;
    }
#if !defined(__vita__)
    if (s_shelf_top > 0) {    /* only the rows in use now (all of it was 32 MB: a stutter) */
        glBindTexture(GL_TEXTURE_2D, s_atl_tex);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, ATL_W, s_shelf_top, GL_RGBA, GL_UNSIGNED_BYTE, s_atl_cpu);
    }
#endif
    rt_log("render: texture atlas repacked: %d textures, %d%% of it, shelves to %d%s\n", n - lost,
           (int)(area * 100 / ((long)ATL_W * ATL_H)), s_shelf_top, lost ? " (some left out)" : "");
    return 1;
}

/* At the end of a loading bar (dx_ddraw.c): the last course's textures are
 * gone and the new one's mostly not uploaded yet (they go up as they are
 * first drawn), so packing again now is cheap - in a race it was a
 * stutter. Only when the shelves have spread out. */
void rnd_atlas_tidy(void)
{
    if (s_atl_on <= 0) return;
    if (s_shelf_top > ATL_H / 4 || s_nafree > 48) atlas_repack();
}

static void atlas_put(uint32_t tex, int w, int h, const uint32_t *rgba)
{
    int y, x, ax, ay, cw = w + 2 * ATL_G, ch = h + 2 * ATL_G;
    uint32_t *dst;
    if (tex >= ATL_MAXNAME || w > 256 || h > 256 || w < 1 || h < 1 || !atlas_init()) return;
    if (s_atl[tex].w && (s_atl[tex].w != w || s_atl[tex].h != h)) atlas_release(tex);
    if (!s_atl[tex].w) {
        if (!atlas_alloc(w, h, &ax, &ay) && !(atlas_repack() && atlas_alloc(w, h, &ax, &ay))) {
            static int told;
            if (!told++) {
                int i, n = 0, area = 0, hist[9] = {0};
                for (i = 0; i < ATL_MAXNAME; i++) if (s_atl[i].w) {
                    int m = s_atl[i].w > s_atl[i].h ? s_atl[i].w : s_atl[i].h, b = 0;
                    while ((1 << b) < m && b < 8) b++;
                    hist[b]++; n++; area += s_atl[i].w * s_atl[i].h;
                }
                rt_log("render: texture atlas full (%dx%d not added): %d textures, %d%% of it, %d shelves to %d, %d freed;"
                       " by size 1..256: %d %d %d %d %d %d %d %d %d\n", w, h, n, (int)(area * 100.0 / (ATL_W * ATL_H)),
                       s_nshelf, s_shelf_top, s_nafree, hist[0], hist[1], hist[2], hist[3], hist[4], hist[5], hist[6], hist[7], hist[8]);
            }
            return;
        }
        s_atl[tex].x = (short)ax; s_atl[tex].y = (short)ay; s_atl[tex].w = (short)w; s_atl[tex].h = (short)h;
    }
    ax = s_atl[tex].x; ay = s_atl[tex].y;
#if defined(__vita__)
    glBindTexture(GL_TEXTURE_2D, s_atl_tex);
    dst = (uint32_t *)vglGetTexDataPointer(GL_TEXTURE_2D);
    if (!dst) return;
#else
    dst = s_atl_cpu;
#endif
    for (y = 0; y < ch; y++) {           /* rows with the edges repeated into the border */
        int sy = y - ATL_G;
        const uint32_t *src;
        uint32_t *o = dst + (size_t)(ay + y) * s_atl_stride + ax;
        if (sy < 0) sy = 0; else if (sy >= h) sy = h - 1;
        src = rgba + (size_t)sy * w;
        for (x = 0; x < ATL_G; x++) { o[x] = src[0]; o[ATL_G + w + x] = src[w - 1]; }
        memcpy(o + ATL_G, src, (size_t)w * 4);
    }
#if !defined(__vita__)
    glBindTexture(GL_TEXTURE_2D, s_atl_tex);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, ATL_W);
    glTexSubImage2D(GL_TEXTURE_2D, 0, ax, ay, cw, ch, GL_RGBA, GL_UNSIGNED_BYTE, s_atl_cpu + (size_t)ay * ATL_W + ax);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
#endif
}

/* the atlas place of a draw's texture: UV scale / offset, or 0 */
static int atlas_map(const RState *st, const RVertex *v, int n, float *k)
{
    int i;
    uint32_t t = st->tex;
    if (!t || t >= ATL_MAXNAME || !s_atl[t].w || s_atl_on <= 0) return 0;
    for (i = 0; i < n; i++)
        if (v[i].u < -0.001f || v[i].u > 1.001f || v[i].v < -0.001f || v[i].v > 1.001f) return 0;
    k[0] = (float)s_atl[t].w / ATL_W; k[1] = (float)(s_atl[t].x + ATL_G) / ATL_W;
    k[2] = (float)s_atl[t].h / ATL_H; k[3] = (float)(s_atl[t].y + ATL_G) / ATL_H;
    return 1;
}

/* RALLY_LOG_BATCH=1: what ends the batches (every 300 frames) */
static void batch_why(const RState *st, const RVertex *v, int n)
{
    static int on = -1;
    static unsigned c[16], frames, last;
    const RState *b = &s_bst;
    int i;
    if (on < 0) on = getenv("RALLY_LOG_BATCH") != NULL;
    if (!on) return;
    if (st->tex != b->tex) {
        if (st->tex == s_atl_tex || b->tex == s_atl_tex) {
            uint32_t t = st->tex == s_atl_tex ? b->tex : st->tex;
            int out = 0;
            if (t && t < ATL_MAXNAME && s_atl[t].w && t == st->tex)
                for (i = 0; i < n; i++)
                    if (v[i].u < -0.001f || v[i].u > 1.001f || v[i].v < -0.001f || v[i].v > 1.001f) out = 1;
            c[!t ? 1 : t >= ATL_MAXNAME || !s_atl[t].w ? 2 : 3]++;
            (void)out;
        } else c[0]++;
    }
    if (st->tex_alpha != b->tex_alpha) c[4]++;
    {
        static int nlog;
        if (nlog < 40 && s_frame_no > 600) {
            nlog++;
            rt_log("batch: tex %u/%u texblend %d/%d blend %d/%d src %d/%d dst %d/%d atest %d/%d tex_alpha %d/%d fmt %d/%d z %d%d%d/%d%d%d\n",
                   b->tex, st->tex, b->texblend, st->texblend, b->blend, st->blend, b->srcblend, st->srcblend, b->dstblend, st->dstblend,
                   b->alphatest, st->alphatest, b->tex_alpha, st->tex_alpha, b->tex_alpha_fmt, st->tex_alpha_fmt,
                   b->zenable, b->zwrite, b->zfunc, st->zenable, st->zwrite, st->zfunc);
        }
    }
    if (st->zenable != b->zenable || st->zwrite != b->zwrite || st->zfunc != b->zfunc) c[5]++;
    if (st->blend != b->blend || st->srcblend != b->srcblend || st->dstblend != b->dstblend) c[6]++;
    if (st->alphatest != b->alphatest || st->alpharef != b->alpharef || st->alphafunc != b->alphafunc) c[7]++;
    if (st->cull != b->cull) c[8]++;
    if (st->shade != b->shade) c[9]++;
    if (st->texblend != b->texblend) c[10]++;
    if (st->filter != b->filter) c[11]++;
    if (st->wrap_u != b->wrap_u || st->wrap_v != b->wrap_v) c[12]++;
    if (st->fog != b->fog || st->fogcolor != b->fogcolor) c[13]++;
    if (st->tex_alpha_fmt != b->tex_alpha_fmt) c[14]++;
    c[15]++;
    if (s_frame_no - last >= 300) {
        frames = s_frame_no - last;
        last = s_frame_no;
        rt_log("batch ends a frame: %u; texture both outside the atlas %u, untextured %u, not in it %u, wrapping UVs %u;"
               " tex_alpha %u, z %u, blend %u, alpha test %u, cull %u, shade %u, texblend %u, filter %u, wrap %u, fog %u, alpha fmt %u\n",
               c[15] / frames, c[0] / frames, c[1] / frames, c[2] / frames, c[3] / frames, c[4] / frames, c[5] / frames,
               c[6] / frames, c[7] / frames, c[8] / frames, c[9] / frames, c[10] / frames, c[11] / frames, c[12] / frames,
               c[13] / frames, c[14] / frames);
        memset(c, 0, sizeof c);
    }
}

static void draw_prims(int prim, const RVertex *v, int n, const uint16_t *idx, int nidx, const RState *st)
{
    int i, ntri, count = idx ? nidx : n;
    const float *uvk = NULL;
    int a255 = 0;
    if (prim < RP_TRIANGLES) { draw_lines(prim, v, n, idx, nidx, st); return; }
    if (n <= 0 || n > MAXV || count < 3) return;
    ntri = prim == RP_TRIANGLES ? count / 3 : count - 2;
    {   /* the texture atlas: the same state with the atlas instead */
        static RState sa;
        static float k[4];
        int flat = !st->tex && s_atl_white_k[0] >= 0 && atlas_init() > 0;
        if (flat || atlas_map(st, v, n, k)) {
            sa = *st;
            sa.tex = s_atl_tex;
            sa.wrap_u = sa.wrap_v = 3;
            if (flat) {
                /* untextured: the atlas's white block, modulated by the vertex
                 * colour (the filter does not matter: the batch's) */
                k[0] = k[2] = 0.0f; k[1] = s_atl_white_k[0]; k[3] = s_atl_white_k[1];
                sa.texblend = 2;
                sa.tex_alpha_fmt = 0;
                sa.tex_alpha = 0;
                sa.filter = s_bvalid ? s_bst.filter : 2;
            }
            /* The states differing only in where the alpha comes from are
             * made one (fewer batches). DECAL / COPY: the texture's alpha;
             * testing alpha > 0 changes nothing for a texture with none
             * transparent. MODULATE: an alpha format gives the texture's
             * alpha, which GL_MODULATE with vertex alpha 255 gives too; with
             * no blend and no alpha test the vertex alpha only fed the
             * test of transparent texels, so 255 there as well; and
             * dropping alpha 0 changes nothing for an alpha blend. */
            if (sa.texblend == 1 || sa.texblend == 7) { sa.tex_alpha = 1; sa.tex_alpha_fmt = 0; }
            else if (sa.texblend == 2) {
                if (sa.tex_alpha_fmt || (!sa.blend && !sa.alphatest)) { a255 = 1; sa.tex_alpha = 1; sa.tex_alpha_fmt = 0; }
            }
            /* src * alpha + dst * (1 - alpha) or dst: alpha 0 adds nothing */
            if (sa.blend && sa.srcblend == 5 && (sa.dstblend == 6 || sa.dstblend == 2)) sa.tex_alpha = 1;
            /* MODULATE without an alpha format is GL_MODULATE, as
             * MODULATEALPHA is (apply_state); the format matters to neither */
            if (sa.texblend == 2 && !sa.tex_alpha_fmt) sa.texblend = 4;
            if (sa.texblend != 2) sa.tex_alpha_fmt = 0;
            st = &sa;
            uvk = k;
        }
    }
    if (s_bvalid && memcmp(&s_bst, st, sizeof *st)) batch_why(st, v, n);
    if (!s_bvalid || memcmp(&s_bst, st, sizeof *st) || s_nv + n > MAXV || s_ni + ntri * 3 > MAXV * 3) {
        rnd_flush();
        s_bst = *st;
        s_bvalid = 1;
    }
    put_verts(v, n, st, uvk, a255);
#define IX(k) ((uint16_t)(s_nv + (idx ? idx[k] : (k))))
    for (i = 0; i < ntri; i++) {
        uint16_t *o = s_idx + s_ni + i * 3;
        if (prim == RP_TRIANGLES) { o[0] = IX(i * 3); o[1] = IX(i * 3 + 1); o[2] = IX(i * 3 + 2); }
        else if (prim == RP_TRIFAN) { o[0] = IX(0); o[1] = IX(i + 1); o[2] = IX(i + 2); }
        else if (i & 1) { o[0] = IX(i + 1); o[1] = IX(i); o[2] = IX(i + 2); }   /* strip: keep the winding */
        else { o[0] = IX(i); o[1] = IX(i + 1); o[2] = IX(i + 2); }
    }
#undef IX
    s_ni += ntri * 3;
    s_nv += n;
}

uint32_t rnd_tex_new(void)
{
    GLuint t;
    glGenTextures(1, &t);
    return t;
}

void rnd_tex_upload(uint32_t tex, int w, int h, const uint32_t *rgba)
{
    perf_upload(w, h);
    rnd_flush();
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
}

/* a D3D texture: into the atlas, and its own GL texture only when a draw
 * needs it (tex_realize) or the atlas has no room. While a course loads
 * that is ~350 glTexImage2D less, and ~12 MB of texture memory. */
void rnd_tex_upload_3d(uint32_t tex, int w, int h, const uint32_t *rgba)
{
    if (tex && tex < ATL_MAXNAME) {
        if (s_atl[tex].w) rnd_flush();                /* drawn this frame with what it was */
        atlas_put(tex, w, h, rgba);
        if (s_atl_on > 0 && s_atl[tex].w == w && s_atl[tex].h == h) {
            perf_upload(w, h);
            s_lazy[tex] = 1;
            return;
        }
        s_lazy[tex] = 0;
    }
    rnd_tex_upload(tex, w, h, rgba);
}

static void tex_realize(uint32_t tex)
{
    static uint32_t *buf;
    const uint32_t *src;
    int w, h, y;
    static unsigned made;
    if (tex >= ATL_MAXNAME || !s_lazy[tex]) return;
    s_lazy[tex] = 0;
    if (!(++made & (made - 1)) && made >= 16) rt_log("render: %u textures given their own GL texture\n", made);
    w = s_atl[tex].w; h = s_atl[tex].h;
    if (!w || !h) return;
    if (!buf) buf = (uint32_t *)malloc(256 * 256 * 4);
    if (!buf) return;
#if defined(__vita__)
    glBindTexture(GL_TEXTURE_2D, s_atl_tex);
    src = (const uint32_t *)vglGetTexDataPointer(GL_TEXTURE_2D);
#else
    src = s_atl_cpu;
#endif
    if (!src) return;
    src += (size_t)(s_atl[tex].y + ATL_G) * s_atl_stride + s_atl[tex].x + ATL_G;
    for (y = 0; y < h; y++) memcpy(buf + (size_t)y * w, src + (size_t)y * s_atl_stride, (size_t)w * 4);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, buf);
}

void rnd_tex_free(uint32_t tex)
{
    GLuint t = tex;
    rnd_flush();
    atlas_release(tex);
    if (tex < ATL_MAXNAME) s_lazy[tex] = 0;
    if (t) glDeleteTextures(1, &t);
}

/* Screen quads through vertex arrays (vitaGL has no working immediate
 * mode, begin/end). Corners in order top-left, top-right, bottom-right,
 * bottom-left; xy in clip space; rgba NULL = white. */
#define QUAD_MAX 160
static void draw_quads(const float *xy, const float *uv, const uint8_t *rgba, int n)
{
    static float vxy[QUAD_MAX * 6 * 2], vuv[QUAD_MAX * 6 * 2];
    static uint8_t vc[QUAD_MAX * 6 * 4];
    static const int order[6] = { 0, 1, 2, 0, 2, 3 };
    int q, k;
    if (n > QUAD_MAX) n = QUAD_MAX;
    for (q = 0; q < n; q++)
        for (k = 0; k < 6; k++) {
            int c = q * 4 + order[k], o = q * 6 + k;
            vxy[o * 2] = xy[c * 2]; vxy[o * 2 + 1] = xy[c * 2 + 1];
            vuv[o * 2] = uv[c * 2]; vuv[o * 2 + 1] = uv[c * 2 + 1];
            if (rgba) memcpy(vc + o * 4, rgba + q * 4, 4);
            else vc[o * 4] = vc[o * 4 + 1] = vc[o * 4 + 2] = vc[o * 4 + 3] = 255;
        }
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_TEXTURE_COORD_ARRAY);
    glEnableClientState(GL_COLOR_ARRAY);
    glVertexPointer(2, GL_FLOAT, 0, vxy);
    glTexCoordPointer(2, GL_FLOAT, 0, vuv);
    glColorPointer(4, GL_UNSIGNED_BYTE, 0, vc);
    glDrawArrays(GL_TRIANGLES, 0, n * 6);
    perf_draw(n * 2);
    glDisableClientState(GL_COLOR_ARRAY);
    glDisableClientState(GL_TEXTURE_COORD_ARRAY);
    glDisableClientState(GL_VERTEX_ARRAY);
}

/* one quad over x0..x1, y0..y1 (clip space, y0 the top) */
static void draw_quad(float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1, const uint8_t *rgba)
{
    const float xy[8] = { x0, y0, x1, y0, x1, y1, x0, y1 };
    const float uv[8] = { u0, v0, u1, v0, u1, v1, u0, v1 };
    draw_quads(xy, uv, rgba, 1);
}

/* WIDE HUD: in a widescreen race the HUD (2D drawn over the 3D, in s_conv
 * as RGBA5551) is cut into its pieces - groups of drawn pixels, on a grid of
 * cells - and the pieces in the top and bottom bands that lie wholly in the
 * left or right 42% (times, position, tachometer, speed) go to the
 * picture's edges (the tachometer's needle with them, dx_d3d.c);
 * the rest (messages, the countdown, result tables) stays in place. */
#define HUD_MAXBOX 128
static void hud_pieces(int w, int h)
{
    uint8_t (*occ)[HUD_CELL_X] = s_occ;      /* cells with pixels: frame_overlay */
    static int16_t lab[HUD_CELL_Y][HUD_CELL_X];
    static int box[HUD_MAXBOX][4];          /* cells: x0 y0 x1 y1 (exclusive) */
    static int16_t stk[HUD_CELL_X * HUD_CELL_Y][2];
    static float qxy[HUD_MAXBOX * 8], quv[HUD_MAXBOX * 8];
    int cw = (w + HUD_CELL_X - 1) / HUD_CELL_X, ch = (h + HUD_CELL_Y - 1) / HUD_CELL_Y;
    int nb = 0, cx, cy, i, j, merged;
    float sx = 2.0f / (s_gw + 2 * s_ext), sy = 2.0f / s_gh, kx = (float)s_gw / w, ky = (float)s_gh / h;
    /* groups: cells up to one empty cell apart belong together */
    memset(lab, 0, sizeof lab);
    for (cy = 0; cy < HUD_CELL_Y; cy++)
        for (cx = 0; cx < HUD_CELL_X; cx++) {
            int sp = 0, *b;
            if (!occ[cy][cx] || lab[cy][cx]) continue;
            if (nb == HUD_MAXBOX) { box[nb - 1][0] = 0; box[nb - 1][1] = 0; box[nb - 1][2] = HUD_CELL_X; box[nb - 1][3] = HUD_CELL_Y; goto grouped; }
            b = box[nb++];
            b[0] = cx; b[1] = cy; b[2] = cx + 1; b[3] = cy + 1;
            lab[cy][cx] = (int16_t)nb;
            stk[sp][0] = (int16_t)cx; stk[sp][1] = (int16_t)cy; sp++;
            while (sp) {
                int ux, uy, dx, dy;
                sp--;
                ux = stk[sp][0]; uy = stk[sp][1];
                if (ux < b[0]) b[0] = ux;
                if (uy < b[1]) b[1] = uy;
                if (ux + 1 > b[2]) b[2] = ux + 1;
                if (uy + 1 > b[3]) b[3] = uy + 1;
                for (dy = -2; dy <= 2; dy++)
                    for (dx = -2; dx <= 2; dx++) {
                        int nx = ux + dx, ny = uy + dy;
                        if (nx < 0 || ny < 0 || nx >= HUD_CELL_X || ny >= HUD_CELL_Y) continue;
                        if (!occ[ny][nx] || lab[ny][nx]) continue;
                        lab[ny][nx] = (int16_t)nb;
                        stk[sp][0] = (int16_t)nx; stk[sp][1] = (int16_t)ny; sp++;
                    }
            }
        }
grouped:
    /* overlapping boxes become one, so no pixel is drawn twice */
    do {
        merged = 0;
        for (i = 0; i < nb; i++)
            for (j = i + 1; j < nb; j++) {
                int *a = box[i], *b = box[j];
                if (a[0] >= b[2] || b[0] >= a[2] || a[1] >= b[3] || b[1] >= a[3]) continue;
                if (b[0] < a[0]) a[0] = b[0];
                if (b[1] < a[1]) a[1] = b[1];
                if (b[2] > a[2]) a[2] = b[2];
                if (b[3] > a[3]) a[3] = b[3];
                box[j][0] = box[nb - 1][0]; box[j][1] = box[nb - 1][1]; box[j][2] = box[nb - 1][2]; box[j][3] = box[nb - 1][3];
                nb--; j--; merged = 1;
            }
    } while (merged);
    view_3d();
    for (i = 0; i < nb; i++) {
        int x0 = box[i][0] * cw, y0 = box[i][1] * ch, x1 = box[i][2] * cw, y1 = box[i][3] * ch;
        float off = 0, gx0, gx1, gy0, gy1;
        int band;
        if (x1 > w) x1 = w;
        if (y1 > h) y1 = h;
        band = y1 * 100 <= h * 42 || y0 * 100 >= h * 68;
        /* wholly in the left or right half; at the top, clear of the
         * middle too: the time limit's digits sit beside the centre (one
         * digit lies wholly in the right half from 9 down) and stay */
        {
            int top = y1 * 100 <= h * 42, l = top ? 42 : 50, r = top ? 58 : 50;
            if (band && x1 * 100 <= w * l) off = -s_ext;
            else if (band && x0 * 100 >= w * r) off = s_ext;
        }
        gx0 = x0 * kx + off; gx1 = x1 * kx + off; gy0 = y0 * ky; gy1 = y1 * ky;
        {
            float *q = qxy + i * 8, *t = quv + i * 8;
            float ax = (gx0 + s_ext) * sx - 1, bx = (gx1 + s_ext) * sx - 1, ay = 1 - gy0 * sy, by = 1 - gy1 * sy;
            float u0 = (float)x0 / w, u1 = (float)x1 / w, v0 = (float)y0 / h, v1 = (float)y1 / h;
            q[0] = ax; q[1] = ay; q[2] = bx; q[3] = ay; q[4] = bx; q[5] = by; q[6] = ax; q[7] = by;
            t[0] = u0; t[1] = v0; t[2] = u1; t[3] = v0; t[4] = u1; t[5] = v1; t[6] = u0; t[7] = v1;
        }
    }
    draw_quads(qxy, quv, NULL, nb);
}

/* overlay rows [0,h): 565 -> 5551 (or RGBA8888), the sentinel transparent,
 * and the HUD grid's cells holding pixels */
/* Most of the overlay is empty (the HUD): the cells holding pixels are found
 * first (reads of the game's surface, cached), then only the cells holding
 * pixels now or when this destination was last written (prev; all set when
 * unknown) are converted, a row run at a time through a buffer (the texture
 * memory is slow to write in small pieces). */
static uint64_t s_t2d[6];   /* 2D time (perf.c): flush, convert, quads, the cell scan; overlay cells with pixels;
                               the texture's memory (bind, data pointer) */
#if defined(__GNUC__)
#define PREFETCH(p) __builtin_prefetch(p)
#else
#define PREFETCH(p) ((void)0)
#endif
static uint8_t s_occ_prev[NFRAME + 1][HUD_CELL_Y][HUD_CELL_X];

static void frame_overlay(void *dst, int dstride, int fmt16, const uint16_t *px, int pitch_px, int w, int h,
                          uint16_t sentinel, uint8_t (*prev)[HUD_CELL_X], uint8_t (*occ_out)[HUD_CELL_X])
{
    static uint32_t row16w[1024];          /* word-aligned: written two pixels at a time */
    uint16_t *row16 = (uint16_t *)row16w;
    static uint32_t row32[2048];
    int cw = (w + HUD_CELL_X - 1) / HUD_CELL_X, ch = (h + HUD_CELL_Y - 1) / HUD_CELL_Y, x, y, cx, ncx;
    uint32_t pair = sentinel | ((uint32_t)sentinel << 16);
    if (w > 2048) return;
    ncx = (w + cw - 1) / cw;
    if (ncx > HUD_CELL_X) ncx = HUD_CELL_X;
    uint64_t t_scan = plat_time_us();
    memset(occ_out, 0, sizeof s_occ);
    for (y = 0; y < h; y++) {
        const uint16_t *s = px + y * pitch_px;
        uint8_t *occ = occ_out[y / ch];
        int words = !(cw & 1) && !((uintptr_t)s & 3);
        if (cw == 8 && !((uintptr_t)s & 7) && ncx * 8 <= w) {
            /* 8-pixel cells (640 wide): a cell row is two 64-bit words */
            const uint64_t *q = (const uint64_t *)s;
            uint64_t p64 = (uint64_t)pair | (uint64_t)pair << 32;
            /* the surface is read once a frame (614 KB): memory latency,
             * not the compares - the next rows asked for ahead */
            PREFETCH((const uint8_t *)s + 2 * (size_t)pitch_px * 2);
            for (cx = 0; cx < ncx; cx++, q += 2) {
                if (!(cx & 1)) PREFETCH((const uint8_t *)q + 512);
                if ((q[0] ^ p64) | (q[1] ^ p64)) occ[cx] = 1;
            }
            continue;
        }
        for (cx = 0; cx < ncx; cx++) {
            int x0 = cx * cw, x1 = x0 + cw > w ? w : x0 + cw;
            if (occ[cx]) continue;
            if (words && x1 - x0 == cw) {
                const uint32_t *q = (const uint32_t *)(s + x0);
                for (x = 0; x < cw / 2; x++) if (q[x] != pair) { occ[cx] = 1; break; }
            } else {
                for (x = x0; x < x1; x++) if (s[x] != sentinel) { occ[cx] = 1; break; }
            }
        }
    }
    s_t2d[3] += plat_time_us() - t_scan;
    for (y = 0; y < HUD_CELL_Y; y++)
        for (x = 0; x < HUD_CELL_X; x++) s_t2d[4] += occ_out[y][x];
    for (y = 0; y < h; y++) {
        const uint16_t *s = px + y * pitch_px;
        const uint8_t *occ = occ_out[y / ch], *was = prev[y / ch];
        cx = 0;
        while (cx < ncx) {
            int ca, x0, x1;
            if (!occ[cx] && !was[cx]) { cx++; continue; }
            ca = cx;
            while (cx < ncx && (occ[cx] || was[cx])) cx++;
            x0 = ca * cw; x1 = cx * cw > w ? w : cx * cw;
            if (fmt16) {
                x = x0;
                if (!(x & 1) && !((uintptr_t)(s + x) & 3)) {
                    /* two pixels at a time: 565 -> 5551, the sentinel's half 0 */
                    for (; x + 1 < x1; x += 2) {
                        uint32_t p = *(const uint32_t *)(s + x);
                        uint32_t v = (p & 0xFFC0FFC0u) | ((p & 0x001F001Fu) << 1) | 0x00010001u;
                        if ((p & 0xFFFFu) == sentinel) v &= 0xFFFF0000u;
                        if ((p >> 16) == sentinel) v &= 0x0000FFFFu;
                        *(uint32_t *)(row16 + x) = v;
                    }
                }
                for (; x < x1; x++) {
                    uint32_t c = s[x];
                    row16[x] = c == sentinel ? 0 : (uint16_t)((c & 0xFFC0) | ((c & 0x1F) << 1) | 1);
                }
                memcpy((uint16_t *)dst + (size_t)y * dstride + x0, row16 + x0, (size_t)(x1 - x0) * 2);
            } else {
                for (x = x0; x < x1; x++) {
                    uint32_t c = s[x], r, g, b;
                    if (c == sentinel) { row32[x] = 0; continue; }
                    r = (c >> 11) & 31; g = (c >> 5) & 63; b = c & 31;
                    row32[x] = ((r << 3) | (r >> 2)) | (((g << 2) | (g >> 4)) << 8) | (((b << 3) | (b >> 2)) << 16) | 0xFF000000u;
                }
                memcpy((uint32_t *)dst + (size_t)y * dstride + x0, row32 + x0, (size_t)(x1 - x0) * 4);
            }
        }
    }
    memcpy(prev, occ_out, sizeof s_occ);
}

static void frame_opaque(void *dst, int dstride, int fmt16, const uint16_t *px, int pitch_px, int w, int h)
{
    int x, y;
    for (y = 0; y < h; y++) {
        const uint16_t *s = px + y * pitch_px;
        if (fmt16) memcpy((uint16_t *)dst + (size_t)y * dstride, s, (size_t)w * 2);
        else {
            uint32_t *d = (uint32_t *)dst + (size_t)y * dstride;
            for (x = 0; x < w; x++) {
                uint32_t c = s[x], r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
                d[x] = ((r << 3) | (r >> 2)) | (((g << 2) | (g >> 4)) << 8) | (((b << 3) | (b >> 2)) << 16) | 0xFF000000u;
            }
        }
    }
}

#if defined(__vita__)
/* (re)create a frame texture, 16-bit when vitaGL gives the GXM format
 * expected (checked: another mapping falls back to RGBA8888). Written
 * straight into its memory: vitaGL's glTexSubImage2D waits for the GPU
 * and converts pixel by pixel. */
static int s_try16[2] = { 1, 1 };
static void frame_tex_create(int cur, int set, int w, int h)
{
    int ok16 = 0;
    if (s_try16[set]) {
        if (set == 0) glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, w, h, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, NULL);
        else glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_SHORT_5_5_5_1, NULL);
        {
            SceGxmTexture *gt = vglGetGxmTexture(GL_TEXTURE_2D);
            unsigned int want = set == 0 ? SCE_GXM_TEXTURE_FORMAT_U5U6U5_RGB : SCE_GXM_TEXTURE_FORMAT_U5U5U5U1_RGBA;
            ok16 = gt && vglGetTexDataPointer(GL_TEXTURE_2D) && (unsigned int)sceGxmTextureGetFormat(gt) == want;
        }
        if (!ok16) {
            rt_log("render: 16-bit %s frame texture unavailable, RGBA8888\n", set ? "overlay" : "opaque");
            s_try16[set] = 0;
        }
    }
    if (!ok16) glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    memset(s_occ_prev[cur], 1, sizeof s_occ_prev[cur]);   /* its pixels unknown */
    s_frame_fmt16[cur] = ok16;
    s_frame_w[cur] = w; s_frame_h[cur] = h;
}
#endif

/* where the 2D time goes (perf.c): the 3D batches sent first, the
 * conversion, the quads */
/* s_t2d: declared before frame_overlay */
void rnd_perf_2d(uint64_t out[6])
{
    int i;
    for (i = 0; i < 6; i++) { out[i] = s_t2d[i]; s_t2d[i] = 0; }
}

static void frame_show(int overlay, int w, int h);
static void draw_frame16(const uint16_t *px, int w, int h, int pitch_px, int overlay, uint16_t sentinel)
{
    int set = overlay ? 1 : 0, cur;
    uint64_t t0 = plat_time_us(), t1;
    rnd_flush();
    t1 = plat_time_us();
    s_t2d[0] += t1 - t0;
    s_frame_next[set] = (s_frame_next[set] + 1) % FRAME_RING;
    cur = set * FRAME_RING + s_frame_next[set];
    glBindTexture(GL_TEXTURE_2D, s_frame_tex[cur]);
#if defined(__vita__)
    {
        void *dst;
        int dstride, fmt16;
        uint64_t ta = plat_time_us();
        if (s_frame_w[cur] != w || s_frame_h[cur] != h) frame_tex_create(cur, set, w, h);
        dst = vglGetTexDataPointer(GL_TEXTURE_2D);
        if (!dst) return;
        fmt16 = s_frame_fmt16[cur];
        {   /* a plain linear texture's rows: the width rounded up to 8 */
            SceGxmTexture *gt = vglGetGxmTexture(GL_TEXTURE_2D);
            unsigned int st = gt && sceGxmTextureGetType(gt) == SCE_GXM_TEXTURE_LINEAR_STRIDED ? sceGxmTextureGetStride(gt) : 0;
            dstride = st ? (int)(st / (fmt16 ? 2 : 4)) : ((w + 7) & ~7);
        }
        s_t2d[5] += plat_time_us() - ta;
        if (overlay) frame_overlay(dst, dstride, fmt16, px, pitch_px, w, h, sentinel, s_occ_prev[cur], s_occ);
        else frame_opaque(dst, dstride, fmt16, px, pitch_px, w, h);
    }
#else
    if (s_conv_size < w * h) {
        free(s_conv);
        s_conv = (uint16_t *)malloc((size_t)w * h * 2);
        s_conv_size = s_conv ? w * h : 0;
        if (!s_conv) return;
        memset(s_occ_prev[NFRAME], 1, sizeof s_occ_prev[NFRAME]);
    }
    if (overlay) {
        static int conv_w, conv_h;
        if (conv_w != w || conv_h != h) { memset(s_occ_prev[NFRAME], 1, sizeof s_occ_prev[NFRAME]); conv_w = w; conv_h = h; }
        frame_overlay(s_conv, w, 1, px, pitch_px, w, h, sentinel, s_occ_prev[NFRAME], s_occ);
        if (s_frame_w[cur] != w || s_frame_h[cur] != h)
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_SHORT_5_5_5_1, s_conv);
        else
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_SHORT_5_5_5_1, s_conv);
    } else {
        const uint16_t *src = px;
        if (pitch_px != w) {
            frame_opaque(s_conv, w, 1, px, pitch_px, w, h);
            src = s_conv;
            memset(s_occ_prev[NFRAME], 1, sizeof s_occ_prev[NFRAME]);   /* the overlay's pixels gone */
        }
        if (s_frame_w[cur] != w || s_frame_h[cur] != h)
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, w, h, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, src);
        else
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, src);
    }
    s_frame_w[cur] = w; s_frame_h[cur] = h;
#endif
    t0 = plat_time_us();
    s_t2d[1] += t0 - t1;
    frame_show(overlay, w, h);
    s_t2d[2] += plat_time_us() - t0;
}

/* the frame texture bound: drawn over the 3D (overlay) or as the picture */
static void frame_show(int overlay, int w, int h)
{
    glEnable(GL_TEXTURE_2D);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    if (overlay) { glEnable(GL_ALPHA_TEST); glAlphaFunc(GL_GREATER, 0.5f); }
    else glDisable(GL_ALPHA_TEST);
    if (s_stretch && !overlay && s_ext > 0) {
        /* a widescreen race's backdrop: the 4:3 picture in the middle, its
         * edges mirrored out to the sides (not stretched) */
        float e = s_ext / s_gw;
        view_3d();
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_MIRRORED_REPEAT);
        draw_quad(-1, 1, 1, -1, -e, 0, 1 + e, 1, NULL);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    } else if (overlay && s_hud) {
        hud_pieces(w, h);
    } else {
        view_game();
        draw_quad(-1, 1, 1, -1, 0, 0, 1, 1, NULL);
    }
    s_stretch = 0;
    glDisable(GL_ALPHA_TEST);
    s_bvalid = 0;
}

/* ---- the overlay converted on another core --------------------------------
 * In a 3D frame the game's software layer (the HUD) is converted to its
 * texture by a worker thread while the game runs the next frame: the game
 * draws the next frame into the other back buffer (Flip swaps them), and the
 * converted HUD is drawn one frame late (33 ms). The buffer being read is
 * not written meanwhile: the frame start's sentinel fill, Lock and Blt on it
 * wait for the job (rnd_overlay_wait_for). On by default on the Vita (the
 * conversion was ~4 ms of the game's thread); RALLY_ASYNC2D=1 on the PC. */
typedef struct { const uint16_t *px; int w, h, pitch, cur; uint16_t sentinel; void *dst; int dstride, fmt16; } OvlJob;
static OvlJob s_ovl;                      /* the job given to the worker, then the one to show */
static int s_ovl_busy;                    /* given to the worker, its done not taken yet (the game's thread only) */
static int s_ovl_ready;                   /* converted, not shown yet */
static uint8_t s_occ_job[HUD_CELL_Y][HUD_CELL_X];
static void *s_ovl_go, *s_ovl_done;
static int s_ovl_on = -1;
#if !defined(__vita__)
static uint16_t *s_conv_async;
static int s_conv_async_size;
#endif

static void ovl_worker(void *arg)
{
    (void)arg;
    for (;;) {
        plat_sem_wait(s_ovl_go);
        frame_overlay(s_ovl.dst, s_ovl.dstride, s_ovl.fmt16, s_ovl.px, s_ovl.pitch, s_ovl.w, s_ovl.h, s_ovl.sentinel,
                      s_occ_prev[s_ovl.cur], s_occ_job);
        plat_sem_post(s_ovl_done);
    }
}

static int ovl_async(void)
{
    if (s_ovl_on < 0) {
#if defined(__vita__)
        s_ovl_on = 1;
#else
        s_ovl_on = getenv("RALLY_ASYNC2D") != NULL;
#endif
        if (s_ovl_on) {
            s_ovl_go = plat_sem_new(0);
            s_ovl_done = plat_sem_new(0);
            if (!s_ovl_go || !s_ovl_done) s_ovl_on = 0;
            else plat_thread_start(ovl_worker, NULL);
            rt_log("render: the HUD is converted on another thread%s\n", s_ovl_on ? "" : " - not available");
        }
    }
    return s_ovl_on;
}

/* wait for the job in flight (if it reads px, or any when px is NULL) */
void rnd_overlay_wait_for(const void *px)
{
    if (s_ovl_on <= 0 || !s_ovl_busy) return;
    if (px && (const void *)s_ovl.px != px) return;
    plat_sem_wait(s_ovl_done);
    s_ovl_busy = 0;
    s_ovl_ready = 1;
}

/* the overlay of a 3D frame: the last frame's converted HUD drawn, this one
 * given to the worker; 0 when not done this way */
static int overlay_async(const uint16_t *px, int w, int h, int pitch_px, uint16_t sentinel)
{
    int cur;
    uint64_t t0 = plat_time_us(), t1;
    if (!ovl_async()) return 0;
    rnd_flush();
    t1 = plat_time_us();
    s_t2d[0] += t1 - t0;
    if (s_ovl_busy) { plat_sem_wait(s_ovl_done); s_ovl_busy = 0; s_ovl_ready = 1; }
    t0 = plat_time_us();
    s_t2d[1] += t0 - t1;
    if (s_ovl_ready) {                    /* the last frame's HUD */
        s_ovl_ready = 0;
        memcpy(s_occ, s_occ_job, sizeof s_occ);
        glBindTexture(GL_TEXTURE_2D, s_frame_tex[s_ovl.cur]);
#if !defined(__vita__)
        if (s_frame_w[s_ovl.cur] != s_ovl.w || s_frame_h[s_ovl.cur] != s_ovl.h)
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, s_ovl.w, s_ovl.h, 0, GL_RGBA, GL_UNSIGNED_SHORT_5_5_5_1, s_conv_async);
        else
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, s_ovl.w, s_ovl.h, GL_RGBA, GL_UNSIGNED_SHORT_5_5_5_1, s_conv_async);
        s_frame_w[s_ovl.cur] = s_ovl.w; s_frame_h[s_ovl.cur] = s_ovl.h;
#endif
        frame_show(1, s_ovl.w, s_ovl.h);
    }
    s_t2d[2] += plat_time_us() - t0;
    /* this frame's: the next texture of the ring */
    s_frame_next[1] = (s_frame_next[1] + 1) % FRAME_RING;
    cur = FRAME_RING + s_frame_next[1];
    s_ovl.px = px; s_ovl.w = w; s_ovl.h = h; s_ovl.pitch = pitch_px; s_ovl.cur = cur; s_ovl.sentinel = sentinel;
#if defined(__vita__)
    {
        uint64_t ta = plat_time_us();
        glBindTexture(GL_TEXTURE_2D, s_frame_tex[cur]);
        if (s_frame_w[cur] != w || s_frame_h[cur] != h) frame_tex_create(cur, 1, w, h);
        s_ovl.dst = vglGetTexDataPointer(GL_TEXTURE_2D);
        if (!s_ovl.dst) return 1;
        s_ovl.fmt16 = s_frame_fmt16[cur];
        {
            SceGxmTexture *gt = vglGetGxmTexture(GL_TEXTURE_2D);
            unsigned int st = gt && sceGxmTextureGetType(gt) == SCE_GXM_TEXTURE_LINEAR_STRIDED ? sceGxmTextureGetStride(gt) : 0;
            s_ovl.dstride = st ? (int)(st / (s_ovl.fmt16 ? 2 : 4)) : ((w + 7) & ~7);
        }
        s_t2d[5] += plat_time_us() - ta;
    }
#else
    if (s_conv_async_size < w * h) {
        free(s_conv_async);
        s_conv_async = (uint16_t *)malloc((size_t)w * h * 2);
        s_conv_async_size = s_conv_async ? w * h : 0;
        if (!s_conv_async) return 1;
        memset(s_occ_prev, 1, sizeof s_occ_prev);
    }
    if (s_frame_w[cur] != w || s_frame_h[cur] != h) memset(s_occ_prev[cur], 1, sizeof s_occ_prev[cur]);
    s_ovl.dst = s_conv_async; s_ovl.dstride = w; s_ovl.fmt16 = 1;
#endif
    s_ovl_busy = 1;
    plat_sem_post(s_ovl_go);
    return 1;
}

/* ---- UI (the port's menu): window pixels, drawn over everything ---------- */
void rnd_window_size(int *w, int *h) { *w = s_ww; *h = s_wh; }

void rnd_ui_begin(void)
{
    rnd_flush();
    glDisable(GL_SCISSOR_TEST);
    glViewport(0, 0, s_ww, s_wh);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    glDisable(GL_ALPHA_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
}

void rnd_ui_quad(uint32_t tex, float u0, float v0, float u1, float v1,
                 float x0, float y0, float x1, float y1, uint32_t argb)
{
    if (tex) {
        glEnable(GL_TEXTURE_2D);
        glBindTexture(GL_TEXTURE_2D, tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    } else {
        glDisable(GL_TEXTURE_2D);
    }
    if (x1 <= x0 || y1 <= y0) return;
    {
        const uint8_t c[4] = { (uint8_t)(argb >> 16), (uint8_t)(argb >> 8), (uint8_t)argb, (uint8_t)(argb >> 24) };
        draw_quad(x0 * 2.0f / s_ww - 1.0f, 1.0f - y0 * 2.0f / s_wh, x1 * 2.0f / s_ww - 1.0f, 1.0f - y1 * 2.0f / s_wh,
                  u0, v0, u1, v1, c);
    }
}

void rnd_ui_end(void)
{
    glDisable(GL_BLEND);
    view_game();
    s_bvalid = 0;
}

/* the finished picture, kept to be shown again while the game is paused */
static GLuint s_cap_tex;
static int s_cap_w, s_cap_h;

void rnd_capture(void)
{
    rnd_flush();
    if (!s_cap_tex) {
        glGenTextures(1, &s_cap_tex);
        glBindTexture(GL_TEXTURE_2D, s_cap_tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    glBindTexture(GL_TEXTURE_2D, s_cap_tex);
    glReadBuffer(GL_BACK);
    glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 0, 0, s_ww, s_wh, 0);
    s_cap_w = s_ww; s_cap_h = s_wh;
}

void rnd_draw_capture(uint32_t argb)
{
    if (!s_cap_tex) return;
    /* the picture as captured, stretched to the window (bottom-up texture) */
    rnd_ui_quad(s_cap_tex, 0, 1, 1, 0, 0, 0, (float)s_ww, (float)s_wh, argb);
}

/* the game's software frame (2D, or the HUD over the 3D): timed for perf.c */
void rnd_draw_frame16(const uint16_t *px, int w, int h, int pitch_px, int overlay, uint16_t sentinel)
{
    uint64_t t = plat_time_us();
    int ph = g_perf_phase;
    g_perf_phase = PH_2D;
    if (!overlay) rnd_overlay_wait_for(NULL);    /* nothing in flight while a whole picture goes up */
    if (!overlay || !overlay_async(px, w, h, pitch_px, sentinel))
        draw_frame16(px, w, h, pitch_px, overlay, sentinel);
    g_perf_phase = ph;
    perf_add(PERF_2D, plat_time_us() - t);
}

/* the 3D, timed for perf.c (PERF_GL: building the batches and the GL calls) */
void rnd_draw(int prim, const RVertex *v, int n, const uint16_t *idx, int nidx, const RState *st)
{
    perf_gl_begin();
    draw_prims(prim, v, n, idx, nidx, st);
    perf_gl_end();
}

void rnd_clear(int color, int depth, uint32_t argb, const int32_t *rects, int nrects)
{
    perf_gl_begin();
    clear_rects(color, depth, argb, rects, nrects);
    perf_gl_end();
}
