/* dx.h - the DirectX 5 objects the game uses, as portable runtime data.
 *
 * A COM interface pointer the game holds is a Face: its first word is the
 * vtable (an array of host shim pointers with the lifted ABI), the second
 * the object behind it. Objects with several interfaces (DirectDraw +
 * Direct3D2, a surface + its Direct3DTexture2) embed one Face per interface.
 * Unimplemented methods stop the game naming the interface and the method.
 */
#ifndef DX_H
#define DX_H
#include <stdint.h>
#include "rally.h"

#define DD_OK               0u
#define DDERR_GENERIC       0x80004005u
#define DDERR_UNSUPPORTED   0x80004001u
#define E_NOINTERFACE_      0x80004002u
#define DDERR_INVALIDPARAMS 0x80070057u
#define DDERR_OUTOFMEMORY   0x8007000Eu
#define DDERR_NOTFOUND      0x887600FFu

/* ---- COM plumbing (dx_com.c) ------------------------------------------- */
#define VT_MAX 48
typedef struct { uint32_t fn[VT_MAX]; } vtbl_t;
typedef struct Face { uint32_t vtbl; void *obj; } Face;

#define THIS_FACE()  ARGP(Face *, 0)
#define THIS_OBJ(T)  ((T *)ARGP(Face *, 0)->obj)

/* Fill a vtable with stubs that name iface and the slot when called. */
void com_vtbl_init(vtbl_t *v, const char *iface);
#define VT_SET(v, off, f) ((v)->fn[(off) / 4] = (uint32_t)(uintptr_t)(f))
void face_init(Face *f, vtbl_t *v, void *obj);
#define FACE_PTR(f) ((uint32_t)(uintptr_t)(f))

int guid_eq(uint32_t guid_ptr, const char *text);   /* text "6C14DB80-A733-11CE-A521-0020AF0BE560" */

/* ---- DirectDraw (dx_ddraw.c) ---------------------------------------------- */
typedef struct DDPal {
    Face face;
    int refs;
    uint32_t caps;
    uint32_t entries[256];        /* PALETTEENTRY: r, g, b, flags */
} DDPal;

typedef struct DDSurf DDSurf;
struct DDSurf {
    Face face;                    /* IDirectDrawSurface / 2 / 3 (one vtable) */
    Face tex;                     /* IDirect3DTexture2 */
    int refs, dead;
    uint32_t caps;
    int w, h, pitch, bpp;
    uint32_t pf_flags, rmask, gmask, bmask, amask;
    uint8_t *pixels;
    DDSurf *back;                 /* primary: its back buffer */
    DDSurf *zbuf;
    DDPal *pal;
    int has_ckey;
    uint32_t ckey_lo, ckey_hi;
    int locked;
    /* texture */
    uint32_t gltex;               /* GL texture name, 0 = none yet */
    int tex_dirty;
    int tex_has_alpha;            /* alpha channel or colour key */
    uint32_t handle;              /* D3DTEXTUREHANDLE */
    /* the back buffer: 2D written since the frame started / since the 3D
     * started (then over a sentinel fill, drawn as an overlay) */
    int touched;
    int overlay;
};

int  ddraw_create(uint32_t guid, uint32_t *out);
DDSurf *dd_surf(uint32_t face_ptr);            /* surface or texture interface -> surface */
DDSurf *dd_back_buffer(void);                  /* the render target, or NULL */
void dd_touch(DDSurf *s);                      /* CPU wrote to s */
uint16_t dd_sentinel(void);
uint32_t dd_flip_count(void);                  /* Flips so far (hooks.c: frames that showed something) */

/* ---- Direct3D (dx_d3d.c) --------------------------------------------------- */
void d3d_init_vtables(void);
void d3d_face_on_ddraw(Face *f, void *ddraw);   /* IDirect3D2 */
void d3d_texture_face(DDSurf *s);               /* IDirect3DTexture2 */
void d3d_frame_start(DDSurf *target);           /* 3D about to be drawn into target */
void d3d_frame_end(void);                       /* Flip: the frame is complete */
int  d3d_drew(void);
int  d3d_sky_seen(void);                         /* a course's sky drawn lately (widescreen frames) */
void rally_trace_frame(void);                   /* trace_prof.c: per-frame call counts (trace builds) */
void d3d_surface_freed(DDSurf *s);

#endif
