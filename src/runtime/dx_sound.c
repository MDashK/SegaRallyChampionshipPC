/* dx_sound.c - DirectSound (IDirectSound, IDirectSoundBuffer,
 * IDirectSound3DBuffer) on the software mixer (audio.c).
 *
 * Secondary buffers are voices; duplicates share their bytes. 3D buffers
 * are attenuated and panned by distance from a listener at the origin (the
 * game has no IDirectSound3DListener: it places sounds relative to the
 * camera), as DirectSound's default rolloff does: gain = min / distance.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "dx.h"
#include "audio.h"

#define IID_DSB   "279AFA85-4981-11CE-A521-0020AF0BE560"
#define IID_DS3DB "279AFA86-4981-11CE-A521-0020AF0BE560"

typedef struct {
    uint8_t *data;
    uint32_t len;
    int refs;
} SndData;

typedef struct {
    Face face, face3d;
    int refs;
    int primary;
    uint32_t flags;
    SndData *sd;
    AVoice v;
    uint32_t base_freq;
    int32_t volume, pan;        /* hundredths of dB */
    uint8_t wfx[18];
    int is3d;                   /* DSBCAPS_CTRL3D */
    int mode3d;                 /* 0 normal, 1 head-relative, 2 disabled */
    float pos3d[3], mindist, maxdist;
} DSBuf;

typedef struct { Face face; int refs; } DSObj;

static vtbl_t s_vt_ds, s_vt_buf, s_vt_3d;
static int s_ready;

static int db_to_lin(int32_t hdb)   /* 0..256 */
{
    if (hdb <= -10000) return 0;
    if (hdb >= 0) return 256;
    return (int)(256.0 * pow(10.0, hdb / 2000.0) + 0.5);
}

static void update_gains(DSBuf *b)
{
    int g = db_to_lin(b->volume);
    int lg = b->pan > 0 ? db_to_lin(-b->pan) : 256;
    int rg = b->pan < 0 ? db_to_lin(b->pan) : 256;
    if (b->is3d && b->mode3d != 2) {
        float x = b->pos3d[0], y = b->pos3d[1], z = b->pos3d[2];
        float d = (float)sqrt(x * x + y * y + z * z), att = 1.0f, side;
        float mn = b->mindist > 0 ? b->mindist : 1.0f;
        if (b->maxdist > 0 && d > b->maxdist) d = b->maxdist;
        if (d > mn) att = mn / d;
        g = (int)(g * att);
        side = d > 1e-6f ? x / d : 0.0f;          /* -1 left .. +1 right */
        lg = (int)(256 * (side > 0 ? 1.0f - 0.7f * side : 1.0f));
        rg = (int)(256 * (side < 0 ? 1.0f + 0.7f * side : 1.0f));
    }
    b->v.lvol = g * lg >> 8;
    b->v.rvol = g * rg >> 8;
}

static DSBuf *buf_new(uint32_t flags, const uint8_t *wfx, uint32_t bytes, SndData *share)
{
    DSBuf *b = (DSBuf *)calloc(1, sizeof *b);
    if (!b) return NULL;
    face_init(&b->face, &s_vt_buf, b);
    face_init(&b->face3d, &s_vt_3d, b);
    b->refs = 1;
    b->flags = flags;
    b->is3d = (flags & 0x10) != 0;
    b->mindist = 1.0f;
    b->maxdist = 1e9f;
    if (wfx) memcpy(b->wfx, wfx, 16);
    else { /* 22050 Hz 16-bit stereo */
        uint16_t t[8] = { 1, 2, 0x5622, 0, 0x5888, 1, 4, 16 };
        memcpy(b->wfx, t, 16);
    }
    b->v.channels = *(const uint16_t *)(b->wfx + 2);
    b->v.freq = b->base_freq = *(const uint32_t *)(b->wfx + 4);
    b->v.bits = *(const uint16_t *)(b->wfx + 14);
    if (b->v.channels < 1) b->v.channels = 1;
    if (b->v.bits != 8 && b->v.bits != 16) b->v.bits = 16;
    if (share) { b->sd = share; share->refs++; }
    else {
        b->sd = (SndData *)calloc(1, sizeof *b->sd);
        if (!b->sd) { free(b); return NULL; }
        b->sd->len = bytes;
        b->sd->refs = 1;
        b->sd->data = (uint8_t *)calloc(1, bytes ? bytes : 4);
        if (!b->sd->data) { free(b->sd); free(b); return NULL; }
        if (b->v.bits == 8) memset(b->sd->data, 0x80, bytes);
    }
    b->v.data = b->sd->data;
    b->v.len = b->sd->len;
    update_gains(b);
    return b;
}

/* ---- IDirectSoundBuffer ------------------------------------------------------- */
static void b_QueryInterface(void)
{
    DSBuf *b = THIS_OBJ(DSBuf);
    if (guid_eq(ARG(1), IID_DS3DB)) { b->refs++; MEM32(ARG(2)) = FACE_PTR(&b->face3d); g_eax = 0; }
    else if (guid_eq(ARG(1), IID_DSB)) { b->refs++; MEM32(ARG(2)) = FACE_PTR(&b->face); g_eax = 0; }
    else { MEM32(ARG(2)) = 0; g_eax = E_NOINTERFACE_; }
    SHIM_RET(3);
}
static void b_AddRef(void) { DSBuf *b = THIS_OBJ(DSBuf); g_eax = (uint32_t)++b->refs; SHIM_RET(1); }
static void b_Release(void)
{
    DSBuf *b = THIS_OBJ(DSBuf);
    if (--b->refs <= 0) {
        audio_voice_remove(&b->v);
        if (b->sd && --b->sd->refs <= 0) { free(b->sd->data); free(b->sd); }
        b->sd = NULL;
        b->v.data = NULL;
        b->refs = 0;
        /* the struct stays: the game may still hold the pointer */
    }
    g_eax = (uint32_t)b->refs;
    SHIM_RET(1);
}

static void b_GetCaps(void)
{
    DSBuf *b = THIS_OBJ(DSBuf);
    uint32_t *c = ARGP(uint32_t *, 1);   /* DSBCAPS: size, flags, bytes, unlock rate, cpu */
    c[1] = b->flags; c[2] = b->sd ? b->sd->len : 0; c[3] = 0; c[4] = 0;
    g_eax = 0;
    SHIM_RET(2);
}

static void b_GetCurrentPosition(void)
{
    DSBuf *b = THIS_OBJ(DSBuf);
    uint32_t bpf = (uint32_t)(b->v.bits / 8 * b->v.channels), pos = (uint32_t)(b->v.pos >> 16) * bpf;
    if (b->sd && pos >= b->sd->len) pos = 0;
    if (ARG(1)) MEM32(ARG(1)) = pos;
    if (ARG(2)) MEM32(ARG(2)) = b->sd && b->sd->len ? (pos + bpf * 512) % b->sd->len : 0;
    g_eax = 0;
    SHIM_RET(3);
}

static void b_GetFormat(void)
{
    DSBuf *b = THIS_OBJ(DSBuf);
    uint32_t n = ARG(2) < 18 ? ARG(2) : 18;
    if (ARG(1)) memcpy(ARGP(void *, 1), b->wfx, n);
    if (ARG(3)) MEM32(ARG(3)) = 18;
    g_eax = 0;
    SHIM_RET(4);
}

static void b_GetVolume(void) { MEM32(ARG(1)) = (uint32_t)THIS_OBJ(DSBuf)->volume; g_eax = 0; SHIM_RET(2); }
static void b_GetPan(void) { MEM32(ARG(1)) = (uint32_t)THIS_OBJ(DSBuf)->pan; g_eax = 0; SHIM_RET(2); }
static void b_GetFrequency(void) { MEM32(ARG(1)) = THIS_OBJ(DSBuf)->v.freq; g_eax = 0; SHIM_RET(2); }
static void b_GetStatus(void)
{
    DSBuf *b = THIS_OBJ(DSBuf);
    uint32_t ra = rally_va(MEM32(g_esp));
    MEM32(ARG(1)) = b->v.playing ? (1u | (b->v.looping ? 4u : 0u)) : 0u;
    /* The PC version stops the game until some voices end, polling here:
     * 0x475AB0 for the race's "GO!" and the title's "SEGA RALLY" (sound
     * 0x42; ~0.3 s at every race start, then only it asks for the music;
     * ~2 s on the title), and 0x477A60 for the pause jingle (~0.9 s). The
     * Saturn game does not wait: told they have ended, the game goes on
     * while they play. */
    switch (ra) {
    case 0x00475C22u: case 0x00475C3Cu:                         /* 0x475AB0 */
    case 0x00477AA1u: case 0x00477AC0u: case 0x00477AE7u: case 0x00477B06u:   /* 0x477A60 */
        MEM32(ARG(1)) = 0;
        break;
    }
    g_eax = 0;
    SHIM_RET(2);
}
static void b_Initialize(void) { g_eax = 0; SHIM_RET(3); }

/* Lock(offset, bytes, p1, l1, p2, l2, flags) */
static void b_Lock(void)
{
    DSBuf *b = THIS_OBJ(DSBuf);
    uint32_t off = ARG(1), n = ARG(2), len = b->sd ? b->sd->len : 0;
    if (!b->sd || !len) { g_eax = DDERR_GENERIC; SHIM_RET(8); return; }
    if (ARG(7) & 2) { off = 0; n = len; }      /* DSBLOCK_ENTIREBUFFER */
    if (ARG(7) & 1) {                          /* DSBLOCK_FROMWRITECURSOR */
        uint32_t bpf = (uint32_t)(b->v.bits / 8 * b->v.channels);
        off = ((uint32_t)(b->v.pos >> 16) * bpf) % len;
    }
    off %= len;
    if (n > len) n = len;
    MEM32(ARG(3)) = (uint32_t)(uintptr_t)(b->sd->data + off);
    if (off + n <= len) {
        MEM32(ARG(4)) = n;
        if (ARG(5)) MEM32(ARG(5)) = 0;
        if (ARG(6)) MEM32(ARG(6)) = 0;
    } else {
        MEM32(ARG(4)) = len - off;
        if (ARG(5)) MEM32(ARG(5)) = (uint32_t)(uintptr_t)b->sd->data;
        if (ARG(6)) MEM32(ARG(6)) = n - (len - off);
    }
    g_eax = 0;
    SHIM_RET(8);
}

static void b_Unlock(void) { g_eax = 0; SHIM_RET(5); }

/* Play(reserved, priority, flags) */
static int snd_log(void)
{
    static int on = -1;
    if (on < 0) on = getenv("RALLY_LOG_SOUND") != NULL;
    return on;
}

static void b_Play(void)
{
    DSBuf *b = THIS_OBJ(DSBuf);
    if (snd_log()) rt_log("%7u snd %p Play flags %u (len %u, %s, from 0x%08X)\n",
                          (unsigned)(plat_time_us() / 1000u), (void *)b, ARG(3),
                          b->sd ? b->sd->len : 0, b->is3d ? "3D" : "2D", g_cur_func);
    if (!b->primary && b->sd) {
        audio_init();
        audio_lock();
        b->v.looping = (ARG(3) & 1) != 0;
        b->v.playing = 1;
        audio_unlock();
        audio_voice_add(&b->v);
    }
    g_eax = 0;
    SHIM_RET(4);
}

static void b_Stop(void)
{
    DSBuf *b = THIS_OBJ(DSBuf);
    if (snd_log()) rt_log("%7u snd %p Stop (from 0x%08X)\n", (unsigned)(plat_time_us() / 1000u), (void *)b, g_cur_func);
    audio_lock();
    b->v.playing = 0;
    audio_unlock();
    g_eax = 0;
    SHIM_RET(1);
}

static void b_SetCurrentPosition(void)
{
    DSBuf *b = THIS_OBJ(DSBuf);
    uint32_t bpf = (uint32_t)(b->v.bits / 8 * b->v.channels);
    if (snd_log()) rt_log("%7u snd %p SetCurrentPosition %u (playing %d, from 0x%08X)\n",
                          (unsigned)(plat_time_us() / 1000u), (void *)b, ARG(1), b->v.playing, g_cur_func);
    audio_lock();
    b->v.pos = bpf ? (uint64_t)(ARG(1) / bpf) << 16 : 0;
    audio_unlock();
    g_eax = 0;
    SHIM_RET(2);
}

static void b_SetFormat(void) { g_eax = 0; SHIM_RET(2); }
static void b_SetVolume(void)
{
    DSBuf *b = THIS_OBJ(DSBuf);
    b->volume = (int32_t)ARG(1);
    audio_lock(); update_gains(b); audio_unlock();
    g_eax = 0;
    SHIM_RET(2);
}
static void b_SetPan(void)
{
    DSBuf *b = THIS_OBJ(DSBuf);
    b->pan = (int32_t)ARG(1);
    audio_lock(); update_gains(b); audio_unlock();
    g_eax = 0;
    SHIM_RET(2);
}
static void b_SetFrequency(void)
{
    DSBuf *b = THIS_OBJ(DSBuf);
    uint32_t f = ARG(1);
    b->v.freq = f ? f : b->base_freq;
    g_eax = 0;
    SHIM_RET(2);
}
static void b_Restore(void) { g_eax = 0; SHIM_RET(1); }

/* ---- IDirectSound3DBuffer: parameters kept, not applied ---------------------- */
static void d3_AddRef(void) { DSBuf *b = THIS_OBJ(DSBuf); g_eax = (uint32_t)++b->refs; SHIM_RET(1); }
static void d3_Release(void) { DSBuf *b = THIS_OBJ(DSBuf); g_eax = (uint32_t)(b->refs > 1 ? --b->refs : 1); SHIM_RET(1); }
static void d3_Set2(void) { g_eax = 0; SHIM_RET(3); }      /* (value, apply) */
static void d3_Set3(void) { g_eax = 0; SHIM_RET(4); }      /* (a, b, apply) */
static float arg_f(int n) { float f; uint32_t u = ARG(n); memcpy(&f, &u, 4); return f; }
static void d3_SetMinDistance(void)
{
    DSBuf *b = THIS_OBJ(DSBuf);
    b->mindist = arg_f(1);
    audio_lock(); update_gains(b); audio_unlock();
    g_eax = 0;
    SHIM_RET(3);
}
static void d3_SetMaxDistance(void)
{
    DSBuf *b = THIS_OBJ(DSBuf);
    b->maxdist = arg_f(1);
    audio_lock(); update_gains(b); audio_unlock();
    g_eax = 0;
    SHIM_RET(3);
}
static void d3_SetMode(void)
{
    DSBuf *b = THIS_OBJ(DSBuf);
    b->mode3d = (int)ARG(1);
    audio_lock(); update_gains(b); audio_unlock();
    g_eax = 0;
    SHIM_RET(3);
}
static void d3_SetVec(void)
{
    DSBuf *b = THIS_OBJ(DSBuf);
    b->pos3d[0] = arg_f(1); b->pos3d[1] = arg_f(2); b->pos3d[2] = arg_f(3);
    audio_lock(); update_gains(b); audio_unlock();
    g_eax = 0;
    SHIM_RET(5);
}
static void d3_SetVecOnly(void) { g_eax = 0; SHIM_RET(5); }  /* SetVelocity / SetConeOrientation (x, y, z, apply) */
static void d3_Get1(void) { MEM32(ARG(1)) = 0; g_eax = 0; SHIM_RET(2); }

/* ---- IDirectSound ----------------------------------------------------------------- */
static void ds_QueryInterface(void) { MEM32(ARG(2)) = 0; g_eax = E_NOINTERFACE_; SHIM_RET(3); }
static void ds_AddRef(void) { DSObj *o = THIS_OBJ(DSObj); g_eax = (uint32_t)++o->refs; SHIM_RET(1); }
static void ds_Release(void) { DSObj *o = THIS_OBJ(DSObj); g_eax = (uint32_t)(o->refs > 0 ? --o->refs : 0); SHIM_RET(1); }

/* CreateSoundBuffer(desc, lplpBuf, outer) */
static void ds_CreateSoundBuffer(void)
{
    const uint32_t *d = ARGP(const uint32_t *, 1);
    uint32_t flags = d[1], bytes = d[2];
    const uint8_t *wfx = (const uint8_t *)(uintptr_t)d[4];
    DSBuf *b = buf_new(flags, wfx, (flags & 1) ? 4096 : bytes, NULL);
    if (!b) { g_eax = DDERR_OUTOFMEMORY; SHIM_RET(4); return; }
    b->primary = (flags & 1) != 0;
    if (snd_log()) rt_log("snd %p Create flags %X bytes %u: %u Hz %d bit %d ch (from 0x%08X)\n", (void *)b, flags, bytes,
                          b->v.freq, b->v.bits, b->v.channels, g_cur_func);
    MEM32(ARG(2)) = FACE_PTR(&b->face);
    g_eax = 0;
    SHIM_RET(4);
}

static void ds_GetCaps(void)
{
    uint32_t *c = ARGP(uint32_t *, 1);
    uint32_t size = c[0] ? c[0] : 96;
    memset(c, 0, size);
    c[0] = size;
    c[1] = 0x1 | 0x2 | 0x4 | 0x8 | 0x100 | 0x200 | 0x400 | 0x800;   /* continuous rate, emulated off, 8/16 mono/stereo */
    c[2] = 4000; c[3] = 48000;
    g_eax = 0;
    SHIM_RET(2);
}

static void ds_DuplicateSoundBuffer(void)
{
    DSBuf *o = (DSBuf *)ARGP(Face *, 1)->obj, *b;
    b = buf_new(o->flags, o->wfx, 0, o->sd);
    if (!b) { g_eax = DDERR_OUTOFMEMORY; SHIM_RET(3); return; }
    b->volume = o->volume; b->pan = o->pan; b->v.freq = o->v.freq;
    update_gains(b);
    MEM32(ARG(2)) = FACE_PTR(&b->face);
    g_eax = 0;
    SHIM_RET(3);
}

static void ds_Zero1(void) { g_eax = 0; SHIM_RET(1); }
static void ds_Zero2(void) { g_eax = 0; SHIM_RET(2); }
static void ds_Zero3(void) { g_eax = 0; SHIM_RET(3); }
static void ds_GetSpeakerConfig(void) { MEM32(ARG(1)) = 4; g_eax = 0; SHIM_RET(2); }   /* stereo */

static void init_vtables(void)
{
    vtbl_t *v;
    if (s_ready) return;
    s_ready = 1;
    v = &s_vt_ds;
    com_vtbl_init(v, "IDirectSound");
    VT_SET(v, 0x00, ds_QueryInterface);
    VT_SET(v, 0x04, ds_AddRef);
    VT_SET(v, 0x08, ds_Release);
    VT_SET(v, 0x0C, ds_CreateSoundBuffer);
    VT_SET(v, 0x10, ds_GetCaps);
    VT_SET(v, 0x14, ds_DuplicateSoundBuffer);
    VT_SET(v, 0x18, ds_Zero3);         /* SetCooperativeLevel */
    VT_SET(v, 0x1C, ds_Zero1);         /* Compact */
    VT_SET(v, 0x20, ds_GetSpeakerConfig);
    VT_SET(v, 0x24, ds_Zero2);         /* SetSpeakerConfig */
    VT_SET(v, 0x28, ds_Zero2);         /* Initialize */

    v = &s_vt_buf;
    com_vtbl_init(v, "IDirectSoundBuffer");
    VT_SET(v, 0x00, b_QueryInterface);
    VT_SET(v, 0x04, b_AddRef);
    VT_SET(v, 0x08, b_Release);
    VT_SET(v, 0x0C, b_GetCaps);
    VT_SET(v, 0x10, b_GetCurrentPosition);
    VT_SET(v, 0x14, b_GetFormat);
    VT_SET(v, 0x18, b_GetVolume);
    VT_SET(v, 0x1C, b_GetPan);
    VT_SET(v, 0x20, b_GetFrequency);
    VT_SET(v, 0x24, b_GetStatus);
    VT_SET(v, 0x28, b_Initialize);
    VT_SET(v, 0x2C, b_Lock);
    VT_SET(v, 0x30, b_Play);
    VT_SET(v, 0x34, b_SetCurrentPosition);
    VT_SET(v, 0x38, b_SetFormat);
    VT_SET(v, 0x3C, b_SetVolume);
    VT_SET(v, 0x40, b_SetPan);
    VT_SET(v, 0x44, b_SetFrequency);
    VT_SET(v, 0x48, b_Stop);
    VT_SET(v, 0x4C, b_Unlock);
    VT_SET(v, 0x50, b_Restore);

    v = &s_vt_3d;
    com_vtbl_init(v, "IDirectSound3DBuffer");
    VT_SET(v, 0x00, b_QueryInterface);
    VT_SET(v, 0x04, d3_AddRef);
    VT_SET(v, 0x08, d3_Release);
    VT_SET(v, 0x24, d3_Get1);          /* GetMode */
    VT_SET(v, 0x34, d3_Set3);          /* SetConeAngles */
    VT_SET(v, 0x38, d3_SetVecOnly);    /* SetConeOrientation */
    VT_SET(v, 0x3C, d3_Set2);          /* SetConeOutsideVolume */
    VT_SET(v, 0x40, d3_SetMaxDistance);
    VT_SET(v, 0x44, d3_SetMinDistance);
    VT_SET(v, 0x48, d3_SetMode);
    VT_SET(v, 0x4C, d3_SetVec);        /* SetPosition */
    VT_SET(v, 0x50, d3_SetVecOnly);    /* SetVelocity */
}

/* DSOUND!DirectSoundCreate(guid, lplpDS, outer) */
static void x_DirectSoundCreate(void)
{
    DSObj *o;
    init_vtables();
    o = (DSObj *)calloc(1, sizeof *o);
    face_init(&o->face, &s_vt_ds, o);
    o->refs = 1;
    MEM32(ARG(1)) = FACE_PTR(&o->face);
    audio_init();
    rt_log("dsound: DirectSoundCreate\n");
    g_eax = 0;
    SHIM_RET(3);
}

static const rally_shim_t s_dsound[] = {
    { "DSOUND", "DirectSoundCreate", x_DirectSoundCreate },
};

void imports_dsound_init(void)
{
    imports_register(s_dsound, (int)(sizeof s_dsound / sizeof s_dsound[0]));
}
