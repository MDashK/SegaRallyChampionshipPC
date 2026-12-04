/* gl_d3d9.cpp - the OpenGL 1.x subset used by src/runtime/render.c, on the
 * Xbox 360's D3D9 (Xenos: shaders only, no fixed-function pipeline).
 *
 * render.c is in the little-endian world (xbox360/tools/leswap.py): the
 * arrays it hands over hold little-endian floats, shorts and RGBA bytes.
 * The Xenos GPU is little-endian inside and the standard D3D formats ask it
 * to swap (GPUENDIAN_8IN32 / 8IN16) because the CPU is big-endian; the
 * formats and vertex types below use GPUENDIAN_NONE instead, so render.c's
 * data goes to the GPU byte for byte (interleaved, but never converted).
 *
 * State that render.c sets is kept here and applied at each draw: blending,
 * alpha test, depth, culling, scissor, viewport, the bound texture and its
 * filter / wrap modes.  GL's viewport and scissor count from the bottom. */
#include <xtl.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <vector>
#include "port_gl.h"

#include "shaders/gl_vs.h"
#include "shaders/gl_color_ps.h"
#include "shaders/gl_modulate_ps.h"
#include "shaders/gl_replace_ps.h"
#include "shaders/gl_decal_ps.h"
#include "shaders/gl_modtexalpha_ps.h"

extern "C" void rt_log(const char *fmt, ...);

#define LE_LIN_ABGR8 ((D3DFORMAT)MAKELINFMT(MAKED3DFMT(GPUTEXTUREFORMAT_8_8_8_8, GPUENDIAN_NONE, TRUE, \
                      GPUSIGN_ALL_UNSIGNED, GPUNUMFORMAT_FRACTION, GPUSWIZZLE_ABGR)))
#define LE_LIN_R5G6B5 ((D3DFORMAT)MAKELINFMT(MAKED3DFMT(GPUTEXTUREFORMAT_5_6_5, GPUENDIAN_NONE, TRUE, \
                      GPUSIGN_ALL_UNSIGNED, GPUNUMFORMAT_FRACTION, GPUSWIZZLE_ORGB)))
/* GL's 5551 (red in the top bits, alpha in bit 0) has no Xenos format: its
 * texels are rotated to 1555 (alpha on top) as they go up */
#define LE_LIN_A1R5G5B5 ((D3DFORMAT)MAKELINFMT(MAKED3DFMT(GPUTEXTUREFORMAT_1_5_5_5, GPUENDIAN_NONE, TRUE, \
                         GPUSIGN_ALL_UNSIGNED, GPUNUMFORMAT_FRACTION, GPUSWIZZLE_ARGB)))

/* the vertex the GPU reads: native floats and colour.  The declaration's
 * endian field is not used for vertices drawn from memory (D3D describes
 * the stream itself, always big-endian), so render.c's little-endian floats
 * are converted while they are interleaved (gather) */
struct Vtx { float pos[4], uv[2]; D3DCOLOR col; };

static IDirect3DDevice9 *s_dev;
static int s_bb_w = 1280, s_bb_h = 720;
static IDirect3DVertexDeclaration9 *s_decl;
static IDirect3DVertexShader9 *s_vs;
static IDirect3DPixelShader9 *s_ps_color, *s_ps_mod, *s_ps_rep, *s_ps_decal, *s_ps_modta;

struct Tex {
    IDirect3DTexture9 *t = nullptr;
    int w = 0, h = 0, bpp = 4;
    bool rot5551 = false;                         /* GL 5551 texels, rotated to 1555 */
    bool flip_v = false;                          /* resolved from the screen: top-down */
    D3DFORMAT fmt = D3DFMT_UNKNOWN;
    DWORD minf = D3DTEXF_LINEAR, magf = D3DTEXF_LINEAR, wraps = D3DTADDRESS_WRAP, wrapt = D3DTADDRESS_WRAP;
};
static std::vector<Tex> s_tex(1);                 /* id 0: none */
static GLuint s_bound;

static struct {
    bool tex2d, blend, alpha, depth, cull, scissor;
    GLenum bsrc = GL_ONE, bdst = GL_ZERO, afunc = GL_ALWAYS, dfunc = GL_LESS, cullface = GL_BACK, front = GL_CCW;
    float aref;
    bool dmask = true;
    GLenum envmode = GL_MODULATE;
    float clear[4], cleardepth = 1.0f;
    unsigned char color[4] = { 255, 255, 255, 255 };
    int vp[4], sc[4];
    int row_length;
} g;

struct Arr { bool on; int size; GLenum type; int stride; const unsigned char *p; };
static Arr s_va, s_ca, s_ta;
static std::vector<Vtx> s_verts;

/* ---- diagnostics: every 120 frames (gld3d_frame_end) ---------------------- */
static struct { unsigned draws, tdraws, uploads, clears, frames; } s_st;
static bool s_logged_vtx, s_logged_tex;

/* ---- little-endian helpers ------------------------------------------------ */
static inline unsigned le16(const unsigned char *p) { return p[0] | (p[1] << 8); }
static inline unsigned le32(const unsigned char *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((unsigned)p[3] << 24); }
static inline void put_le32(unsigned char *p, unsigned v) { p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8); p[2] = (unsigned char)(v >> 16); p[3] = (unsigned char)(v >> 24); }
static inline void put_lef(unsigned char *p, float f) { unsigned v; memcpy(&v, &f, 4); put_le32(p, v); }

/* ---- set-up (xbox360/plat_x360.cpp) -------------------------------------- */
extern "C" int gld3d_init(IDirect3DDevice9 *dev, int w, int h)
{
    s_dev = dev;
    s_bb_w = w; s_bb_h = h;
    D3DVERTEXELEMENT9 el[] = {
        { 0, 0, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0 },
        { 0, 16, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0 },
        { 0, 24, D3DDECLTYPE_D3DCOLOR, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_COLOR, 0 },
        D3DDECL_END()
    };
    if (FAILED(dev->CreateVertexDeclaration(el, &s_decl)) ||
        FAILED(dev->CreateVertexShader((const DWORD *)g_glVS, &s_vs)) ||
        FAILED(dev->CreatePixelShader((const DWORD *)g_glColorPS, &s_ps_color)) ||
        FAILED(dev->CreatePixelShader((const DWORD *)g_glModulatePS, &s_ps_mod)) ||
        FAILED(dev->CreatePixelShader((const DWORD *)g_glReplacePS, &s_ps_rep)) ||
        FAILED(dev->CreatePixelShader((const DWORD *)g_glDecalPS, &s_ps_decal)) ||
        FAILED(dev->CreatePixelShader((const DWORD *)g_glModTexAlphaPS, &s_ps_modta))) {
        rt_log("gl_d3d9: shader or declaration creation failed\n");
        return 0;
    }
    g.vp[2] = w; g.vp[3] = h;
    dev->SetRenderState(D3DRS_HALFPIXELOFFSET, TRUE);     /* pixel centres as in GL */
    return 1;
}

/* ---- textures ------------------------------------------------------------- */
extern "C" void glGenTextures(GLsizei n, GLuint *out)
{
    for (int i = 0; i < n; i++) {
        s_tex.push_back(Tex());
        put_le32((unsigned char *)(out + i), (unsigned)(s_tex.size() - 1));   /* into little-endian memory */
    }
}

extern "C" void glDeleteTextures(GLsizei n, const GLuint *ids)
{
    for (int i = 0; i < n; i++) {
        unsigned id = le32((const unsigned char *)(ids + i));
        if (id && id < s_tex.size() && s_tex[id].t) {
            s_tex[id].t->BlockUntilNotBusy();
            s_tex[id].t->Release();
            s_tex[id] = Tex();
        }
    }
}

extern "C" void glBindTexture(GLenum, GLuint t) { s_bound = t < s_tex.size() ? t : 0; }

extern "C" void glTexParameteri(GLenum, GLenum pname, GLint v)
{
    Tex &t = s_tex[s_bound];
    DWORD f = v == GL_NEAREST ? D3DTEXF_POINT : D3DTEXF_LINEAR;
    DWORD a = v == GL_CLAMP_TO_EDGE ? D3DTADDRESS_CLAMP : v == GL_MIRRORED_REPEAT ? D3DTADDRESS_MIRROR : D3DTADDRESS_WRAP;
    if (pname == GL_TEXTURE_MIN_FILTER) t.minf = f;
    else if (pname == GL_TEXTURE_MAG_FILTER) t.magf = f;
    else if (pname == GL_TEXTURE_WRAP_S) t.wraps = a;
    else if (pname == GL_TEXTURE_WRAP_T) t.wrapt = a;
}

extern "C" void glPixelStorei(GLenum pname, GLint v) { if (pname == GL_UNPACK_ROW_LENGTH) g.row_length = v; }

static void upload(Tex &t, int x, int y, int w, int h, const unsigned char *px)
{
    s_st.uploads++;
    if (!s_logged_tex && px && w >= 64) {
        s_logged_tex = true;
        rt_log("gl_d3d9: upload %dx%d at %d,%d bpp %d, first bytes %02x %02x %02x %02x  %02x %02x %02x %02x\n",
               w, h, x, y, t.bpp, px[0], px[1], px[2], px[3], px[4], px[5], px[6], px[7]);
    }
    D3DLOCKED_RECT lr;
    RECT r = { x, y, x + w, y + h };
    int stride = (g.row_length ? g.row_length : w) * t.bpp;
    t.t->BlockUntilNotBusy();                       /* the 360 does not synchronise CPU and GPU */
    if (FAILED(t.t->LockRect(0, &lr, &r, 0))) return;
    for (int row = 0; row < h; row++) {
        unsigned char *d = (unsigned char *)lr.pBits + row * lr.Pitch;
        if (!px) memset(d, 0, w * t.bpp);
        else if (t.rot5551) {                         /* little-endian in, little-endian out */
            const unsigned char *s = px + row * stride;
            for (int x = 0; x < w; x++) {
                unsigned v = s[2 * x] | (s[2 * x + 1] << 8);
                v = (v >> 1) | ((v & 1) << 15);
                d[2 * x] = (unsigned char)v; d[2 * x + 1] = (unsigned char)(v >> 8);
            }
        } else memcpy(d, px + row * stride, w * t.bpp);
    }
    t.t->UnlockRect(0);
}

extern "C" void glTexImage2D(GLenum, GLint level, GLint, GLsizei w, GLsizei h, GLint, GLenum format, GLenum type,
                             const GLvoid *pixels)
{
    if (level != 0 || !s_bound) return;
    Tex &t = s_tex[s_bound];
    D3DFORMAT fmt = LE_LIN_ABGR8;
    int bpp = 4;
    if (type == GL_UNSIGNED_SHORT_5_6_5) { fmt = LE_LIN_R5G6B5; bpp = 2; }
    else if (type == GL_UNSIGNED_SHORT_5_5_5_1) { fmt = LE_LIN_A1R5G5B5; bpp = 2; }
    else if (type != GL_UNSIGNED_BYTE || format != GL_RGBA) {
        rt_log("gl_d3d9: unsupported texture format %x/%x\n", format, type);
    }
    if (!t.t || t.w != w || t.h != h || t.fmt != fmt) {
        if (t.t) { t.t->BlockUntilNotBusy(); t.t->Release(); t.t = nullptr; }
        if (FAILED(s_dev->CreateTexture(w, h, 1, 0, fmt, 0, &t.t, nullptr))) {
            rt_log("gl_d3d9: CreateTexture %dx%d failed\n", w, h);
            t.t = nullptr;
            return;
        }
        t.w = w; t.h = h; t.fmt = fmt; t.bpp = bpp;
    }
    t.rot5551 = type == GL_UNSIGNED_SHORT_5_5_5_1;
    t.flip_v = false;
    upload(t, 0, 0, w, h, (const unsigned char *)pixels);
}

extern "C" void glTexSubImage2D(GLenum, GLint level, GLint x, GLint y, GLsizei w, GLsizei h, GLenum, GLenum,
                                const GLvoid *pixels)
{
    if (level != 0 || !s_bound || !s_tex[s_bound].t) return;
    upload(s_tex[s_bound], x, y, w, h, (const unsigned char *)pixels);
}

/* GL_COMBINE: render.c sets one combination only (colour = texture x
 * vertex, alpha = the texture's), its other parameters are not kept */
extern "C" void glTexEnvi(GLenum, GLenum pname, GLint v) { if (pname == GL_TEXTURE_ENV_MODE) g.envmode = (GLenum)v; }

/* ---- state ---------------------------------------------------------------- */
static bool *cap_flag(GLenum cap)
{
    switch (cap) {
    case GL_TEXTURE_2D: return &g.tex2d;
    case GL_BLEND: return &g.blend;
    case GL_ALPHA_TEST: return &g.alpha;
    case GL_DEPTH_TEST: return &g.depth;
    case GL_CULL_FACE: return &g.cull;
    case GL_SCISSOR_TEST: return &g.scissor;
    }
    return nullptr;
}
extern "C" void glEnable(GLenum cap) { if (bool *f = cap_flag(cap)) *f = true; }
extern "C" void glDisable(GLenum cap) { if (bool *f = cap_flag(cap)) *f = false; }
extern "C" void glBlendFunc(GLenum s, GLenum d) { g.bsrc = s; g.bdst = d; }
extern "C" void glAlphaFunc(GLenum f, GLclampf ref) { g.afunc = f; g.aref = ref; }
extern "C" void glDepthFunc(GLenum f) { g.dfunc = f; }
extern "C" void glDepthMask(GLboolean m) { g.dmask = m != 0; }
extern "C" void glCullFace(GLenum m) { g.cullface = m; }
extern "C" void glFrontFace(GLenum m) { g.front = m; }
extern "C" void glShadeModel(GLenum) {}
extern "C" void glMatrixMode(GLenum) {}
extern "C" void glLoadIdentity(void) {}
extern "C" void glClearColor(GLclampf r, GLclampf gg, GLclampf b, GLclampf a) { g.clear[0] = r; g.clear[1] = gg; g.clear[2] = b; g.clear[3] = a; }
extern "C" void glClearDepth(GLclampd d) { g.cleardepth = (float)d; }
extern "C" void glColor4f(GLfloat r, GLfloat gg, GLfloat b, GLfloat a)
{
    float c[4] = { r, gg, b, a };
    for (int i = 0; i < 4; i++) {
        float v = c[i] < 0 ? 0 : c[i] > 1 ? 1 : c[i];
        g.color[i] = (unsigned char)(v * 255.0f + 0.5f);
    }
}
extern "C" void glViewport(GLint x, GLint y, GLsizei w, GLsizei h) { g.vp[0] = x; g.vp[1] = y; g.vp[2] = w; g.vp[3] = h; }
extern "C" void glScissor(GLint x, GLint y, GLsizei w, GLsizei h) { g.sc[0] = x; g.sc[1] = y; g.sc[2] = w; g.sc[3] = h; }

static Arr *arr_of(GLenum a) { return a == GL_VERTEX_ARRAY ? &s_va : a == GL_COLOR_ARRAY ? &s_ca : a == GL_TEXTURE_COORD_ARRAY ? &s_ta : nullptr; }
extern "C" void glEnableClientState(GLenum a) { if (Arr *p = arr_of(a)) p->on = true; }
extern "C" void glDisableClientState(GLenum a) { if (Arr *p = arr_of(a)) p->on = false; }
extern "C" void glVertexPointer(GLint size, GLenum type, GLsizei stride, const GLvoid *p) { s_va.size = size; s_va.type = type; s_va.stride = stride; s_va.p = (const unsigned char *)p; }
extern "C" void glColorPointer(GLint size, GLenum type, GLsizei stride, const GLvoid *p) { s_ca.size = size; s_ca.type = type; s_ca.stride = stride; s_ca.p = (const unsigned char *)p; }
extern "C" void glTexCoordPointer(GLint size, GLenum type, GLsizei stride, const GLvoid *p) { s_ta.size = size; s_ta.type = type; s_ta.stride = stride; s_ta.p = (const unsigned char *)p; }

static D3DBLEND blend_of(GLenum f)
{
    switch (f) {
    case GL_ZERO: return D3DBLEND_ZERO;
    case GL_ONE: return D3DBLEND_ONE;
    case GL_SRC_COLOR: return D3DBLEND_SRCCOLOR;
    case GL_ONE_MINUS_SRC_COLOR: return D3DBLEND_INVSRCCOLOR;
    case GL_SRC_ALPHA: return D3DBLEND_SRCALPHA;
    case GL_ONE_MINUS_SRC_ALPHA: return D3DBLEND_INVSRCALPHA;
    case GL_DST_ALPHA: return D3DBLEND_DESTALPHA;
    case GL_ONE_MINUS_DST_ALPHA: return D3DBLEND_INVDESTALPHA;
    case GL_DST_COLOR: return D3DBLEND_DESTCOLOR;
    case GL_ONE_MINUS_DST_COLOR: return D3DBLEND_INVDESTCOLOR;
    case GL_SRC_ALPHA_SATURATE: return D3DBLEND_SRCALPHASAT;
    }
    return D3DBLEND_ONE;
}
static D3DCMPFUNC cmp_of(GLenum f) { return (D3DCMPFUNC)(f - GL_NEVER + D3DCMP_NEVER); }

static void viewport_rect(const int *v, RECT *r)
{
    r->left = v[0]; r->right = v[0] + v[2];
    r->top = s_bb_h - (v[1] + v[3]); r->bottom = s_bb_h - v[1];
    if (r->left < 0) r->left = 0;
    if (r->top < 0) r->top = 0;
    if (r->right > s_bb_w) r->right = s_bb_w;
    if (r->bottom > s_bb_h) r->bottom = s_bb_h;
}

static void apply_state(bool textured)
{
    s_st.draws++;
    if (textured) s_st.tdraws++;
    if (!s_logged_vtx && !s_verts.empty()) {
        s_logged_vtx = true;
        const float *f = s_verts[0].pos;
        rt_log("gl_d3d9: first vertex %.3f %.3f %.3f %.3f col %08x tex %d vp %d,%d %dx%d blend %d alpha %d depth %d\n",
               f[0], f[1], f[2], f[3], (unsigned)s_verts[0].col,
               textured, g.vp[0], g.vp[1], g.vp[2], g.vp[3], g.blend, g.alpha, g.depth);
    }
    D3DVIEWPORT9 vp;
    RECT r;
    viewport_rect(g.vp, &r);
    vp.X = r.left; vp.Y = r.top; vp.Width = r.right - r.left; vp.Height = r.bottom - r.top;
    vp.MinZ = 0; vp.MaxZ = 1;
    s_dev->SetViewport(&vp);
    if (g.scissor) {
        viewport_rect(g.sc, &r);
        s_dev->SetScissorRect(&r);
        s_dev->SetRenderState(D3DRS_SCISSORTESTENABLE, TRUE);
    } else s_dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    s_dev->SetRenderState(D3DRS_ALPHABLENDENABLE, g.blend);
    if (g.blend) {
        s_dev->SetRenderState(D3DRS_SRCBLEND, blend_of(g.bsrc));
        s_dev->SetRenderState(D3DRS_DESTBLEND, blend_of(g.bdst));
        s_dev->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    }
    s_dev->SetRenderState(D3DRS_ALPHATESTENABLE, g.alpha);
    if (g.alpha) {
        int ref = (int)(g.aref * 255.0f + 0.5f);
        s_dev->SetRenderState(D3DRS_ALPHAREF, ref < 0 ? 0 : ref > 255 ? 255 : ref);
        s_dev->SetRenderState(D3DRS_ALPHAFUNC, cmp_of(g.afunc));
    }
    s_dev->SetRenderState(D3DRS_ZENABLE, g.depth ? D3DZB_TRUE : D3DZB_FALSE);
    s_dev->SetRenderState(D3DRS_ZFUNC, cmp_of(g.dfunc));
    s_dev->SetRenderState(D3DRS_ZWRITEENABLE, g.depth && g.dmask);
    /* GL culls the given face of counter-clockwise front faces; D3D names the winding to cull */
    if (!g.cull) s_dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    else {
        bool cull_ccw = (g.front == GL_CCW) == (g.cullface == GL_FRONT);
        s_dev->SetRenderState(D3DRS_CULLMODE, cull_ccw ? D3DCULL_CCW : D3DCULL_CW);
    }
    s_dev->SetVertexDeclaration(s_decl);
    s_dev->SetVertexShader(s_vs);
    if (textured) {
        Tex &t = s_tex[s_bound];
        s_dev->SetTexture(0, t.t);
        s_dev->SetSamplerState(0, D3DSAMP_MINFILTER, t.minf);
        s_dev->SetSamplerState(0, D3DSAMP_MAGFILTER, t.magf);
        s_dev->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
        s_dev->SetSamplerState(0, D3DSAMP_ADDRESSU, t.wraps);
        s_dev->SetSamplerState(0, D3DSAMP_ADDRESSV, t.wrapt);
        s_dev->SetPixelShader(g.envmode == GL_REPLACE ? s_ps_rep : g.envmode == GL_DECAL ? s_ps_decal :
                              g.envmode == GL_COMBINE ? s_ps_modta : s_ps_mod);
    } else {
        s_dev->SetTexture(0, nullptr);
        s_dev->SetPixelShader(s_ps_color);
    }
}

/* the vertices [0, n) of the client arrays, interleaved and made native */
static inline float lef(const unsigned char *p) { unsigned v = le32(p); float f; memcpy(&f, &v, 4); return f; }
static inline D3DCOLOR argb(const unsigned char *c) { return (D3DCOLOR)c[3] << 24 | (D3DCOLOR)c[0] << 16 | (D3DCOLOR)c[1] << 8 | c[2]; }

static void gather(int n, bool textured)
{
    s_verts.resize(n);
    int vs = s_va.stride ? s_va.stride : s_va.size * 4;
    int ts = s_ta.stride ? s_ta.stride : s_ta.size * 4;
    int cs = s_ca.stride ? s_ca.stride : 4;
    bool tc = textured && s_ta.on, cc = s_ca.on && s_ca.type == GL_UNSIGNED_BYTE;
    bool flip = textured && s_tex[s_bound].flip_v;
    D3DCOLOR konst = argb(g.color);
    for (int i = 0; i < n; i++) {
        Vtx &v = s_verts[i];
        const unsigned char *p = s_va.p + i * vs;
        v.pos[0] = lef(p); v.pos[1] = lef(p + 4);
        v.pos[2] = s_va.size > 2 ? lef(p + 8) : 0.0f;
        v.pos[3] = s_va.size > 3 ? lef(p + 12) : 1.0f;
        if (tc) { const unsigned char *t = s_ta.p + i * ts; v.uv[0] = lef(t); v.uv[1] = lef(t + 4); if (flip) v.uv[1] = 1.0f - v.uv[1]; }
        else v.uv[0] = v.uv[1] = 0.0f;
        v.col = cc ? argb(s_ca.p + i * cs) : konst;
    }
}

static bool prim_of(GLenum mode, int count, D3DPRIMITIVETYPE *pt, UINT *prims)
{
    switch (mode) {
    case GL_TRIANGLES: *pt = D3DPT_TRIANGLELIST; *prims = count / 3; break;
    case GL_TRIANGLE_STRIP: *pt = D3DPT_TRIANGLESTRIP; *prims = count - 2; break;
    case GL_LINES: *pt = D3DPT_LINELIST; *prims = count / 2; break;
    case GL_LINE_STRIP: *pt = D3DPT_LINESTRIP; *prims = count - 1; break;
    case GL_POINTS: *pt = D3DPT_POINTLIST; *prims = count; break;
    default: return false;
    }
    return (int)*prims > 0;
}

extern "C" void glDrawArrays(GLenum mode, GLint first, GLsizei count)
{
    D3DPRIMITIVETYPE pt;
    UINT prims;
    if (!s_va.on || !s_va.p || !prim_of(mode, count, &pt, &prims)) return;
    bool textured = g.tex2d && s_bound && s_tex[s_bound].t;
    const unsigned char *vp = s_va.p, *tp = s_ta.p, *cp = s_ca.p;
    int vs = s_va.stride ? s_va.stride : s_va.size * 4, ts = s_ta.stride ? s_ta.stride : s_ta.size * 4, cs = s_ca.stride ? s_ca.stride : 4;
    s_va.p += first * vs; s_ta.p += first * ts; s_ca.p += first * cs;
    gather(count, textured);
    s_va.p = vp; s_ta.p = tp; s_ca.p = cp;
    apply_state(textured);
    s_dev->DrawPrimitiveUP(pt, prims, s_verts.data(), sizeof(Vtx));
}

extern "C" void glDrawElements(GLenum mode, GLsizei count, GLenum type, const GLvoid *idx)
{
    D3DPRIMITIVETYPE pt;
    UINT prims;
    if (!s_va.on || !s_va.p || type != GL_UNSIGNED_SHORT || !prim_of(mode, count, &pt, &prims)) return;
    const unsigned char *ix = (const unsigned char *)idx;
    unsigned maxi = 0;
    for (int i = 0; i < count; i++) { unsigned v = le16(ix + 2 * i); if (v > maxi) maxi = v; }
    bool textured = g.tex2d && s_bound && s_tex[s_bound].t;
    gather((int)maxi + 1, textured);
    apply_state(textured);
    s_dev->DrawIndexedPrimitiveUP(pt, 0, maxi + 1, prims, idx, D3DFMT_LE_INDEX16, s_verts.data(), sizeof(Vtx));
}

/* game:\gltest.txt present: a test pattern over each frame through the GL
 * path (little-endian data as render.c gives it): top row vertex colours
 * red / green / blue / white, bottom row a 4x1 texture with the same colours
 * (the last at half alpha, blended) */
static void test_pattern(void)
{
    static int on = -1;
    static GLuint tex;
    if (on < 0) {
        FILE *f = fopen("game:\\gltest.txt", "rb");
        on = f != nullptr;
        if (f) fclose(f);
        rt_log("gl_d3d9: test pattern %s\n", on ? "on" : "off");
        if (on) {
            static const unsigned char texels[16] = { 255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 128 };
            unsigned char id_le[4];
            glGenTextures(1, (GLuint *)id_le);
            tex = le32(id_le);
            glBindTexture(GL_TEXTURE_2D, tex);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 4, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, texels);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        }
    }
    if (!on) return;
    static const unsigned char cols[4][4] = { { 255, 0, 0, 255 }, { 0, 255, 0, 255 }, { 0, 0, 255, 255 }, { 255, 255, 255, 255 } };
    unsigned char pos[6 * 2 * 4], col[6 * 4], uv[6 * 2 * 4];
    glViewport(0, 0, s_bb_w, s_bb_h);
    glDisable(GL_SCISSOR_TEST); glDisable(GL_DEPTH_TEST); glDisable(GL_ALPHA_TEST); glDisable(GL_CULL_FACE);
    glEnableClientState(GL_VERTEX_ARRAY);
    for (int row = 0; row < 2; row++)
        for (int k = 0; k < 4; k++) {
            float x0 = -0.9f + k * 0.45f, x1 = x0 + 0.4f, y0 = row ? -0.1f : 0.6f, y1 = y0 + 0.3f;
            float q[12] = { x0, y0, x1, y0, x0, y1, x1, y0, x1, y1, x0, y1 };
            for (int i = 0; i < 12; i++) put_lef(pos + 4 * i, q[i]);
            for (int i = 0; i < 6; i++) { memcpy(col + 4 * i, cols[k], 4); put_lef(uv + 8 * i, (k + 0.5f) / 4.0f); put_lef(uv + 8 * i + 4, 0.5f); }
            glVertexPointer(2, GL_FLOAT, 0, pos);
            if (row == 0) {
                glDisable(GL_TEXTURE_2D); glDisable(GL_BLEND);
                glEnableClientState(GL_COLOR_ARRAY); glColorPointer(4, GL_UNSIGNED_BYTE, 0, col);
                glDisableClientState(GL_TEXTURE_COORD_ARRAY);
            } else {
                glEnable(GL_TEXTURE_2D); glBindTexture(GL_TEXTURE_2D, tex);
                glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
                glDisableClientState(GL_COLOR_ARRAY); glColor4f(1, 1, 1, 1);
                glEnableClientState(GL_TEXTURE_COORD_ARRAY); glTexCoordPointer(2, GL_FLOAT, 0, uv);
            }
            glDrawArrays(GL_TRIANGLES, 0, 6);
        }
}

extern "C" void gld3d_frame_end(void)
{
    test_pattern();
    if (++s_st.frames % 600 == 0) {
        rt_log("gl_d3d9: 600 frames: %u draws (%u textured), %u uploads, %u clears\n",
               s_st.draws, s_st.tdraws, s_st.uploads, s_st.clears);
        s_st.draws = s_st.tdraws = s_st.uploads = s_st.clears = 0;
        s_logged_vtx = false;
    }
}

extern "C" void glClear(GLbitfield mask)
{
    s_st.clears++;
    DWORD flags = 0;
    if (mask & GL_COLOR_BUFFER_BIT) flags |= D3DCLEAR_TARGET;
    if (mask & GL_DEPTH_BUFFER_BIT) flags |= D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL;
    if (!flags) return;
    D3DCOLOR c = D3DCOLOR_COLORVALUE(g.clear[0], g.clear[1], g.clear[2], g.clear[3]);
    /* D3D's Clear keeps to the scissor rectangle while the scissor test is
     * on: the render state is left by the last draw (the 4:3 area), so a
     * whole-screen clear set it off first, or the sides beside a 4:3
     * picture kept old pixels on the console (Xenia clears it all anyway) */
    if (g.scissor) {
        RECT r;
        viewport_rect(g.sc, &r);
        D3DRECT dr = { r.left, r.top, r.right, r.bottom };
        s_dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
        if (dr.x2 > dr.x1 && dr.y2 > dr.y1) s_dev->Clear(1, &dr, flags, c, g.cleardepth, 0);
    } else {
        D3DVIEWPORT9 vp = { 0, 0, (DWORD)s_bb_w, (DWORD)s_bb_h, 0, 1 };
        s_dev->SetViewport(&vp);
        s_dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
        s_dev->Clear(0, nullptr, flags, c, g.cleardepth, 0);
    }
}

/* the picture so far into the bound texture (render.c rnd_capture: the
 * paused game behind the port's menu): resolved from the eDRAM, so it is
 * top-down where GL's is bottom-up (flip_v, gather) */
extern "C" void glReadBuffer(GLenum) {}
extern "C" void glFinish(void) {}
extern "C" void glCopyTexImage2D(GLenum, GLint level, GLenum, GLint x, GLint y, GLsizei w, GLsizei h, GLint)
{
    if (level != 0 || !s_bound) return;
    Tex &t = s_tex[s_bound];
    if (w > s_bb_w) w = s_bb_w;
    if (h > s_bb_h) h = s_bb_h;
    if (!t.t || t.w != w || t.h != h || t.fmt != D3DFMT_A8R8G8B8) {
        if (t.t) { t.t->BlockUntilNotBusy(); t.t->Release(); t.t = nullptr; }
        if (FAILED(s_dev->CreateTexture(w, h, 1, 0, D3DFMT_A8R8G8B8, 0, &t.t, nullptr))) {
            rt_log("gl_d3d9: CreateTexture %dx%d (copy) failed\n", w, h);
            t.t = nullptr;
            return;
        }
        t.w = w; t.h = h; t.fmt = D3DFMT_A8R8G8B8; t.bpp = 4;
    }
    D3DRECT r = { x, s_bb_h - (y + h), x + w, s_bb_h - y };
    s_dev->Resolve(D3DRESOLVE_RENDERTARGET0, &r, t.t, nullptr, 0, 0, nullptr, 0.0f, 0, nullptr);
    t.rot5551 = false;
    t.flip_v = true;
}

/* not used by render.c (its fades are drawn); black */
extern "C" void glReadPixels(GLint, GLint, GLsizei w, GLsizei h, GLenum, GLenum, GLvoid *pixels)
{
    static int logged;
    if (!logged) { logged = 1; rt_log("gl_d3d9: glReadPixels not implemented yet (fades read black)\n"); }
    memset(pixels, 0, (size_t)w * h * 4);
}
