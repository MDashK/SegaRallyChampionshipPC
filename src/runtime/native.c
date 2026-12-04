/* native.c - hot game functions rewritten in C, for functions the game only
 * reaches through pointers: rally_resolve (rt_core.c) hands these out
 * instead of the lifted ones (rally_native). Same lifted ABI as hooks.c:
 * arguments at ARG(n), result in g_eax, the function pops its return
 * address.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "rally.h"

#define G32(va) MEM32(IMG(va))

int user32_key_down(int vk);    /* imports_user32.c */
void sub_004CF330(void);        /* the lifted original */

/* ---------------------------------------------------------------------------
 * The texture converter (0x004CF330, entry 1 of the table at 0x5DFF68 that
 * 0x508670 runs for each texture while a course loads).
 *
 * The game's textures are 4-bit with a 16-colour palette of 16-bit colours;
 * the converter scales one to the D3D surface (desc +8 height, +0xC width,
 * +0x10 pitch, +0x24 pixels) and turns each texel into the surface's pixel
 * format through a packer picked by format (0x5DFF60 -> 0x4CF970..) - a
 * call per texel, through a pointer: lifted, 70% of a course load on the
 * Vita. A texture has only 16 colours, so here they are packed once and the
 * texel loop is a lookup.
 *
 * info (ARG 3): [0] width, [1] height, [2] texels (two per byte, high
 * nibble first, rows of width/2 bytes), [3] palette, [4] colour 0 is opaque,
 * [5] set to 1 when a transparent texel was written, [6] a tag (the set the
 * texture belongs to). Below 0x10 it is not a pointer: the surface is
 * filled from a 15-bit picture in the image (0x5DFF80, else 0x5E1F80).
 *
 * While Shift+Ctrl are held the original also writes each texture to a BMP
 * (a debugging aid): then the lifted function runs instead.
 * ------------------------------------------------------------------------- */
#define PAL_TAB    0x00848A10u   /* int[32]: 5-bit level -> packer input */
#define PACKER     0x005DFF60u   /* the packer for the surface format */
#define SHIFT_R    0x00849308u   /* shifts of the palette colours' fields */
#define SHIFT_G    0x00849304u
#define SHIFT_B    0x00849300u

static uint32_t pack(uint32_t fn, uint32_t a, uint32_t b, uint32_t c)
{
    uint32_t v;
    switch (fn) {
    case 0x004CF970u: v = c | b << 5 | a << 10; return v ? v | 0x8000u : 0x8421u;
    case 0x004CF9A0u: v = a | b << 5 | c << 10; return v ? v | 0x8000u : 0x8421u;
    case 0x004CF9D0u: v = (c & 0x1E) >> 1 | (b & 0x1E) << 3 | (a & 0x1E) << 7; return v ? v | 0xF000u : 0xF111u;
    case 0x004CFA00u: v = (a & 0x1E) >> 1 | (b & 0x1E) << 3 | (c & 0x1E) << 7; return v ? v | 0xF000u : 0xF111u;
    case 0x004CFA30u: v = c | b << 5 | a << 10; return v ? v : 0x421u;
    case 0x004CFA50u: v = a | b << 5 | c << 10; return v ? v : 0x421u;
    case 0x004CFA70u: v = c | b << 6 | a << 11; return v ? v : 0x841u;
    case 0x004CFA90u: v = a | b << 6 | c << 11; return v ? v : 0x841u;
    default: {
        uint32_t args[3];
        args[0] = a; args[1] = b; args[2] = c;
        return guest_call(fn, 3, args);
    }
    }
}

static void native_tex_convert(void)
{
    uint32_t id = ARG(0), desc = ARG(1), info = ARG(3);
    uint32_t fn = rally_va(G32(PACKER));
    int dw = (int)MEM32(desc + 0xC), dh = (int)MEM32(desc + 8), pitch = (int)MEM32(desc + 0x10);
    uint8_t *dst = (uint8_t *)(uintptr_t)MEM32(desc + 0x24);
    int x, y;

    if (info < 0x10) {
        const uint16_t *src = (const uint16_t *)(uintptr_t)IMG(info ? 0x005E1F80u : 0x005DFF80u);
        for (y = 0; y < dh; y++, dst += pitch) {
            uint16_t *o = (uint16_t *)dst;
            for (x = 0; x < dw; x++, src++)
                o[x] = (uint16_t)pack(fn, (*src & 0x7C00u) >> 10, (*src & 0x3E0u) >> 5, *src & 0x1Fu);
        }
        g_eax = 0;
        SHIM_RET_CDECL();
        return;
    }
    if (user32_key_down(0x10) && user32_key_down(0x11)) {
        sub_004CF330();
        return;
    }
    {
        /* the game's structures through MEM32 / MEM16 (alignment 1 on ARM:
         * two plain uint32_t reads may become one LDRD, which faults) */
        uint32_t sw = MEM32(info), sh = MEM32(info + 4), row_bytes = sw >> 1, pal = MEM32(info + 12);
        const uint8_t *texels = (const uint8_t *)(uintptr_t)MEM32(info + 8);
        int key0 = MEM32(info + 16) == 0, mode = 0, sx, sy, ay, transparent = 0;
        unsigned sr = MEM8(IMG(SHIFT_R)) & 31, sg = MEM8(IMG(SHIFT_G)) & 31, sb = MEM8(IMG(SHIFT_B)) & 31;
        uint16_t lut[16];
        int i;
        if (MEM32(info + 24) == 0x454C4553u && id > 0x300) {             /* 'SELE': the car select's colours */
            if (id == 0x38A || id == 0x38C || id == 0x38E) mode = 1;   /* darker */
            else mode = 2;                                    /* brighter */
        }
        for (i = 0; i < 16; i++) {
            uint32_t c = MEM16(pal + 2u * (uint32_t)i), r = c >> sr & 31, g = c >> sg & 31, b = c >> sb & 31;
            if (mode == 1) {
                r = (r >> 1) + (r >> 2); g = (g >> 1) + (g >> 2); b = (b >> 1) + (b >> 2);
            } else if (mode == 2) {
                r = r < 16 ? r * 2 : 31; g = g < 16 ? g * 2 : 31; b = b < 16 ? b * 2 : 31;
            }
            lut[i] = (uint16_t)pack(fn, G32(PAL_TAB + 4 * r), G32(PAL_TAB + 4 * g), G32(PAL_TAB + 4 * b));
        }
        if (key0) lut[0] = 0;
        if (dw <= 0 || dh <= 0) { g_eax = 0; SHIM_RET_CDECL(); return; }
        sx = (int)(sw << 12) / dw;
        sy = (int)(sh << 12) / dh;
        for (y = 0, ay = 0x800; y < dh; y++, ay += sy, dst += pitch) {
            int ry = ay >> 12, ax = 0x800;
            const uint8_t *row;
            uint16_t *o = (uint16_t *)dst;
            if ((int)sh <= ry) ry = (int)sh - 1;
            row = texels + row_bytes * (uint32_t)ry;
            if (sx == 0x1000 && dw <= (int)sw) {              /* unscaled: two texels a byte */
                for (x = 0; x + 1 < dw; x += 2) {
                    uint8_t t = row[x >> 1];
                    o[x] = lut[t >> 4];
                    o[x + 1] = lut[t & 15];
                    if (key0 && (!(t >> 4) || !(t & 15))) transparent = 1;
                }
                if (x < dw) {
                    uint8_t t = row[x >> 1] >> 4;
                    o[x] = lut[t];
                    if (key0 && !t) transparent = 1;
                }
                continue;
            }
            for (x = 0; x < dw; x++, ax += sx) {
                int rx = ax >> 12;
                uint8_t t;
                if ((int)sw <= rx) rx = (int)sw - 1;
                t = row[rx >> 1];
                t = (rx & 1) ? t & 15 : t >> 4;
                o[x] = lut[t];
                if (!t && key0) transparent = 1;
            }
        }
        if (transparent) MEM32(info + 0x14) = 1;
    }
    g_eax = 0;
    SHIM_RET_CDECL();
}

/* ---------------------------------------------------------------------------
 * The ending's staff roll, first state (0x0046D98B: the Saturn's state_end_a
 * 0x0601F230, the state word 0xA7B120 = 0x060D0020).
 *
 * It counts its passes (0xA7B19C) and goes on when the count is past 60 - but
 * the original's test compares the counter's ADDRESS (the Saturn's code
 * does; the PSP port notes it: "it always goes on"), signed. On the Saturn
 * and the PC the address is positive, so the roll starts at once; on the
 * Vita the game's memory is above 0x80000000, negative: the test failed on
 * every pass, the roll never started (no credits over the ending's replay)
 * and never ended (no name entry after it). Here it always goes on, as on
 * the PC: the length from the run's time (0x46DCC2), the roll's set-up
 * (0x46DFC4), then the next state (0x46DA3F).
 * ------------------------------------------------------------------------- */
#define SH_R0   0x005D88F8u   /* the script module's registers (docs/RECON.md) */
#define SH_R1   0x005D88FCu
#define SH_R2   0x005D8900u
#define SH_R4   0x005D8908u
#define SH_T    0x005D8940u
#define SH_PR   0x005D893Cu

static void native_staff_start(void)
{
    uint32_t pr = G32(SH_PR);
    g_tail_ra = 0;                                        /* reached by a computed jump: returns as a plain call */
    G32(SH_R1) = IMG(0x00A7B19Cu);
    G32(SH_R0) = G32(0x00A7B19Cu) + 1;
    G32(0x00A7B19Cu) = G32(SH_R0);
    G32(SH_R2) = 0x3C;
    G32(SH_T) = (G32(SH_T) & 0xFFFFFF00u) | 1;           /* "greater": the PC's (and the Saturn's) outcome */
    G32(SH_R1) = IMG(0x00A7B19Cu);
    G32(SH_R0) = 0;
    G32(0x00A7B19Cu) = 0;
    guest_call(IMGC(0x0046DCC2u), 0, NULL);               /* the roll's length: R0 */
    G32(SH_R4) = G32(SH_R0);
    guest_call(IMGC(0x0046DFC4u), 0, NULL);               /* staff_act_init */
    G32(SH_R1) = IMG(0x00A7B120u);
    G32(SH_R0) = IMGC(0x0046DA3Fu);
    G32(0x00A7B120u) = IMGC(0x0046DA3Fu);                 /* state_end_b */
    G32(SH_PR) = pr;
    {
        static int told;
        if (!told++) rt_log("ending: staff roll started (%d frames a page)\n", (int)G32(0x00A7B2C8u));
    }
    g_eax = IMGC(0x0046DA3Fu);
    SHIM_RET_CDECL();
}

/* RALLY_NATIVE_CHECK=1: both, the native one then the lifted one over it,
 * and a log line for each texture where they differ (debug) */
static void native_tex_check(void)
{
    static unsigned n, bad;
    uint32_t id = ARG(0), desc = ARG(1), info = ARG(3), esp0 = g_esp, f5 = 0, f5n = 0;
    int dh = (int)MEM32(desc + 8), pitch = (int)MEM32(desc + 0x10);
    uint8_t *dst = (uint8_t *)(uintptr_t)MEM32(desc + 0x24), *a;
    size_t len = dh > 0 && pitch > 0 ? (size_t)dh * (size_t)pitch : 0;
    if (info >= 0x10) f5 = MEM32(info + 0x14);
    native_tex_convert();
    a = (uint8_t *)malloc(len ? len : 1);
    if (a) memcpy(a, dst, len);
    if (info >= 0x10) { f5n = MEM32(info + 0x14); MEM32(info + 0x14) = f5; }
    g_esp = esp0;
    sub_004CF330();
    n++;
    if (a && (memcmp(a, dst, len) || (info >= 0x10 && f5n != MEM32(info + 0x14)))) {
        size_t i = 0;
        while (i < len && a[i] == dst[i]) i++;
        if (bad++ < 20)
            rt_log("native check: texture %u (%dx%d) differs at byte %u, flag %u/%u\n", id,
                   (int)MEM32(desc + 0xC), dh, (unsigned)i, f5n, info >= 0x10 ? MEM32(info + 0x14) : 0);
    }
    if ((n & 63) == 0) rt_log("native check: %u textures, %u differ\n", n, bad);
    free(a);
}

/* 0 native, 1 the lifted functions (RALLY_NONATIVE=1, or a file NONATIVE in
 * the data folder: the Vita has no environment), 2 both and compared
 * (RALLY_NATIVE_CHECK=1, or a file NATIVECHECK) */
static int data_file(const char *name)
{
    char p[600];
    FILE *f;
    snprintf(p, sizeof p, "%s%s", plat_data_dir(), name);
    f = fopen(p, "rb");
    if (f) fclose(f);
    return f != NULL;
}

int rally_native_mode(void)
{
    static int mode = -1;
    if (mode < 0) {
        mode = getenv("RALLY_NONATIVE") || data_file("NONATIVE") ? 1 :
               getenv("RALLY_NATIVE_CHECK") || data_file("NATIVECHECK") ? 2 : 0;
        if (mode) rt_log("native: %s\n", mode == 1 ? "off, the lifted functions run" : "each compared with the lifted one");
    }
    return mode;
}

/* ---------------------------------------------------------------------------
 * A sprite quad (0x00462980, called for each VDP1 sprite command the PC
 * renderer turns into a D3D quad; ~1200 a frame in a race). Lifted, it and
 * its helpers were ~17% of a race frame on the Vita (x87 through the lifted
 * stack, a lifted call per piece). Inlined here: 0x449E90 (colour and fog)
 * with 0x412640 (the colour through the level table), the projection
 * (0x462600 / 0x462650 / 0x4626D0 through the table at 0x573618) and
 * 0x4658E0 (the four corners in the command's order, rhw from the depth).
 * The float maths is the x87's: doubles, rounded to float where it stores.
 *
 * Command (0x9930F8): +0 flags (bits 4-5: the corner order), +4 bit 2:
 * gouraud, +8 the texture slot (0x83BB90), +0xC 4 x (x, y) shorts, +0x1C
 * the gouraud entry (0xA6B100, 4 x 5-bit levels), +0x1E the sprite's entry
 * (0xAAB100, 32 bytes: flags, the fog index, 4 depths).
 * Out: 4 TL vertices at 0xBBB160 (32 bytes each: x y z rhw colour specular
 * u v; z is left as it is), the quad's texture and kind at 0xBBB16C (8
 * bytes), the quad count 0x573624.
 * ------------------------------------------------------------------------- */
void sub_00462980_lifted(void);

static inline float gf32(uint32_t addr) { uint32_t u = MEM32(addr); float f; memcpy(&f, &u, 4); return f; }
static inline uint32_t fbits(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }

/* the corner (and depth, and gouraud level) each vertex takes, by order */
static const uint8_t s_corner[4][4] = { { 0, 1, 3, 2 }, { 1, 0, 2, 3 }, { 3, 2, 0, 1 }, { 2, 3, 1, 0 } };

static void quad_sprite(void)
{
    uint32_t cmd = G32(0x009930F8u), ent, color, spec, fl, fn, qs, vb, kind;
    float p[8];
    int i;
    ent = IMG(0x00AAB100u) + (uint32_t)MEM16(cmd + 0x1E) * 32u;
    {   /* 0x449E90 */
        int32_t mode = (int32_t)G32(0x005747D8u);
        uint32_t lv = G32(0x0053604Cu);
        if ((mode > 7 && mode != 0x49) || !lv) {
            spec = 0xFF000000u;
            color = 0xFFFFFFFFu;
        } else {
            uint32_t v = MEM32(G32(0x00536048u) + lv * 0x14u + 0xCu), t = G32(0x005DFF78u);
            spec = MEM32(IMG(0x0068C078u) + MEM32(ent + 4) * 4u);
            color = MEM32(t + ((v & 0xFF0000u) >> 16) * 4u) << 16 | MEM32(t + ((v & 0xFF00u) >> 6)) << 8 |
                    MEM32(t + (v & 0xFFu) * 4u) | (v & 0xFF000000u);
        }
    }
    fl = MEM32(ent);
    if (((fl >> 8) & 9u) == 1u) color = (color >> 1 & 0x7F7F7Fu) | 0xFF000000u;
    if (fl & 0x200u) color &= 0x88FFFFFFu;
    if (fl & 0x400u) {
        color = 0xFFFFFFFFu;
        spec = 0xFF000000u;
        for (i = 1; i <= 5; i++) MEM32(ent + 4u * (uint32_t)i) = 0x100000u;
    }
    /* the projection: the command's corners as floats at 0x68C818 */
    fn = MEM32(IMG(0x00573618u) + G32(0x00573608u) * 4u);
    switch (rally_va(fn)) {
    case 0x00462600u: case 0x00462650u: case 0x004626D0u: {
        uint32_t va = rally_va(fn), c = G32(0x009930F8u);
        double k = va == 0x00462600u ? 1.0 : va == 0x00462650u ? 0.5 : (double)gf32(IMG(0x0057360Cu));
        for (i = 0; i < 8; i++)
            MEM32(IMG(0x0068C818u) + 4u * (uint32_t)i) = fbits((float)((double)(int16_t)MEM16(c + 0xCu + 2u * (uint32_t)i) * k));
        break;
    }
    default:
        guest_call(fn, 0, NULL);
        break;
    }
    {
        double sx = gf32(IMG(0x00573638u)), sy = gf32(IMG(0x0057363Cu));
        double ox = gf32(IMG(0x00573640u)), oy = gf32(IMG(0x00573644u));
        for (i = 0; i < 4; i++) {
            p[2 * i] = (float)((double)gf32(IMG(0x0068C818u) + 8u * (uint32_t)i) * sx + ox);
            p[2 * i + 1] = (float)((double)gf32(IMG(0x0068C81Cu) + 8u * (uint32_t)i) * sy + oy);
        }
    }
    cmd = G32(0x009930F8u);
    qs = G32(0x00BBB16Cu);
    MEM32(qs) = MEM32(IMG(0x0083BB90u) + (uint32_t)MEM16(cmd + 8) * 4u);
    vb = G32(0x00BBB160u);
    kind = ((uint32_t)MEM16(cmd) & 0x30u) >> 4;
    {   /* 0x4658E0(vb, p, ent + 8, kind) */
        uint32_t zon = G32(0x005AA278u);
        double c = gf32(IMG(0x005200DCu));
        for (i = 0; i < 4; i++) {
            int k = s_corner[kind][i];
            uint32_t v = vb + 32u * (uint32_t)i;
            MEM32(v) = fbits(p[2 * k]);
            MEM32(v + 4) = fbits(p[2 * k + 1]);
            if (zon) {
                float z = (float)MEM32(ent + 8u + 4u * (uint32_t)k);
                MEM32(v + 0xC) = fbits((float)(c / (double)z));
            } else {
                MEM32(v + 0xC) = 0x3F800000u;
            }
        }
    }
    MEM32(vb + 0x18) = 0; MEM32(vb + 0x1C) = 0;
    MEM32(vb + 0x38) = 0x3F800000u; MEM32(vb + 0x3C) = 0;
    MEM32(vb + 0x58) = 0; MEM32(vb + 0x5C) = 0x3F800000u;
    MEM32(vb + 0x78) = 0x3F800000u; MEM32(vb + 0x7C) = 0x3F800000u;
    cmd = G32(0x009930F8u);
    if (!(MEM8(cmd + 4) & 4u)) {
        for (i = 0; i < 4; i++) {
            MEM32(vb + 32u * (uint32_t)i + 0x10) = color;
            MEM32(vb + 32u * (uint32_t)i + 0x14) = spec;
        }
        MEM32(G32(0x00BBB16Cu) + 4) = 0;
    } else {   /* gouraud: a grey level per corner */
        uint32_t g = IMG(0x00A6B100u) + (uint32_t)MEM16(cmd + 0x1C) * 8u;
        for (i = 0; i < 4; i++) {
            uint32_t c5 = ((uint32_t)MEM16(g + 2u * s_corner[kind][i]) & 0x1Fu) << 3;
            MEM32(vb + 32u * (uint32_t)i + 0x10) = 0xFF000000u | c5 << 16 | c5 << 8 | c5;
            MEM32(vb + 32u * (uint32_t)i + 0x14) = 0xFF000000u;
        }
        MEM32(G32(0x00BBB16Cu) + 4) = 1;
    }
    g_eax = G32(0x00BBB160u) + 0x80u;
    g_ecx = G32(0x00BBB16Cu) + 8u;
    g_edx = G32(0x00573624u) + 1u;
    G32(0x00BBB160u) = g_eax;
    G32(0x00BBB16Cu) = g_ecx;
    G32(0x00573624u) = g_edx;
}

/* RALLY_NATIVE_CHECK=1: the native quad, then the lifted one from the same
 * state; a log line where what they wrote differs */
static void quad_sprite_check(void)
{
    uint32_t cmd = G32(0x009930F8u), ent = IMG(0x00AAB100u) + (uint32_t)MEM16(cmd + 0x1E) * 32u;
    uint32_t vb = G32(0x00BBB160u), qs = G32(0x00BBB16Cu), n = G32(0x00573624u), esp0 = g_esp;
    uint32_t ent0[6], vtx0[32], qs0[2], vtx1[32], qs1[2], ent1[6], proj1[8];
    static unsigned calls, bad;
    int i;
    for (i = 0; i < 6; i++) ent0[i] = MEM32(ent + 4u * (uint32_t)i);
    for (i = 0; i < 32; i++) vtx0[i] = MEM32(vb + 4u * (uint32_t)i);
    qs0[0] = MEM32(qs); qs0[1] = MEM32(qs + 4);
    quad_sprite();
    for (i = 0; i < 6; i++) { ent1[i] = MEM32(ent + 4u * (uint32_t)i); MEM32(ent + 4u * (uint32_t)i) = ent0[i]; }
    for (i = 0; i < 32; i++) { vtx1[i] = MEM32(vb + 4u * (uint32_t)i); MEM32(vb + 4u * (uint32_t)i) = vtx0[i]; }
    for (i = 0; i < 8; i++) proj1[i] = MEM32(IMG(0x0068C818u) + 4u * (uint32_t)i);
    qs1[0] = MEM32(qs); qs1[1] = MEM32(qs + 4);
    MEM32(qs) = qs0[0]; MEM32(qs + 4) = qs0[1];
    G32(0x00BBB160u) = vb; G32(0x00BBB16Cu) = qs; G32(0x00573624u) = n;
    g_esp = esp0;
    sub_00462980_lifted();
    calls++;
    {
        int d = -1;
        for (i = 0; i < 32 && d < 0; i++) if (vtx1[i] != MEM32(vb + 4u * (uint32_t)i)) d = i;
        if (d < 0) for (i = 0; i < 6 && d < 0; i++) if (ent1[i] != MEM32(ent + 4u * (uint32_t)i)) d = 100 + i;
        if (d < 0) for (i = 0; i < 8 && d < 0; i++) if (proj1[i] != MEM32(IMG(0x0068C818u) + 4u * (uint32_t)i)) d = 200 + i;
        if (d < 0 && (qs1[0] != MEM32(qs) || qs1[1] != MEM32(qs + 4))) d = 300;
        if (d < 0 && (G32(0x00BBB160u) != vb + 0x80u || G32(0x00BBB16Cu) != qs + 8u || G32(0x00573624u) != n + 1u)) d = 400;
        if (d >= 0 && bad++ < 30)
            rt_log("native check: quad %u differs at %d (native %08X lifted %08X), order %u, flags %08X\n", calls, d,
                   d < 32 ? vtx1[d] : d < 200 ? ent1[d - 100] : d < 300 ? proj1[d - 200] : 0,
                   d < 32 ? MEM32(vb + 4u * (uint32_t)d) : d < 200 ? MEM32(ent + 4u * (uint32_t)(d - 100)) :
                   d < 300 ? MEM32(IMG(0x0068C818u) + 4u * (uint32_t)(d - 200)) : 0,
                   ((uint32_t)MEM16(cmd) & 0x30u) >> 4, ent0[0]);
    }
    if ((calls & 0x3FFFu) == 0) rt_log("native check: %u quads, %u differ\n", calls, bad);
}

void rally_native_quad_sprite(void)
{
    int mode = rally_native_mode();
    if (mode == 1) { sub_00462980_lifted(); return; }
    g_cur_func = 0x00462980u;
    if (mode == 2) { quad_sprite_check(); return; }   /* the lifted one popped the return address */
    quad_sprite();
    SHIM_RET_CDECL();
}

/* ---------------------------------------------------------------------------
 * The course renderer's fixed-point divide (0x004D643A, from the SH-2 code:
 * [0xBBB170] = ([0x5D88F8] << 32) / [0x5D8904], saturated to 0x7FFFFFFF /
 * 0x80000000). Lifted, its x86 `div` is a 64-bit C division: on the Vita,
 * whose CPU has no divide instruction, a slow library call (~5% of a race
 * frame). Here a double-precision divide, made exact by its remainder. */
void sub_004D643A_lifted(void);

/* (hi << 32) / d and its remainder, for hi < d (the quotient fits) */
static uint32_t udiv_hi(uint32_t hi, uint32_t d, uint32_t *rem)
{
    uint64_t n = (uint64_t)hi << 32, p;
    /* within 1 of the quotient; hi * 2^32 as a double exactly, from a 32-bit
     * conversion (a 64-bit one is a library call on the Vita) */
    double qd = (double)hi * 4294967296.0 / (double)d;
    uint32_t q = qd >= 4294967295.0 ? 0xFFFFFFFFu : (uint32_t)qd;
    p = (uint64_t)q * d;
    if (p > n) { q--; p -= d; }
    while (n - p >= d) { q++; p += d; }
    *rem = (uint32_t)(n - p);
    return q;
}

static void sh_div(void)
{
    uint32_t ebx = G32(0x005D8904u), edx = G32(0x005D88F8u), eax;
    if ((int32_t)edx < (int32_t)ebx) {             /* jl: the divide */
        if (!ebx) eax = edx = 0;                    /* as the lift does (the x86 faults) */
        else if (edx < ebx) eax = udiv_hi(edx, ebx, &edx);
        else { uint64_t n = (uint64_t)edx << 32; eax = (uint32_t)(n / ebx); edx = (uint32_t)(n % ebx); }
        g_flag_k = FK_TEST; g_flag_a = eax; g_flag_b = 0x80000000u; g_flag_cf = 0;   /* test eax, 0x80000000 */
        if (eax & 0x80000000u) eax = 0x7FFFFFFFu;
    } else {
        g_flag_k = FK_CMP; g_flag_a = ebx; g_flag_b = 0; g_flag_cf = 0;                /* cmp ebx, 0 */
        eax = (int32_t)ebx >= 0 ? 0x7FFFFFFFu : 0x80000000u;
    }
    G32(0x00BBB170u) = eax;
    g_eax = eax;
    g_ebx = IMG(0x00BBB170u);
    g_edx = edx;
}

/* RALLY_NATIVE_CHECK=1: both, from the same state; a log line where they differ */
static void sh_div_check(void)
{
    uint32_t e0 = g_eax, b0 = g_ebx, d0 = g_edx, m0 = G32(0x00BBB170u), r[8];
    static unsigned calls, bad;
    sh_div();
    r[0] = g_eax; r[1] = g_ebx; r[2] = g_edx; r[3] = G32(0x00BBB170u);
    r[4] = g_flag_k; r[5] = g_flag_a; r[6] = g_flag_b; r[7] = g_flag_cf;
    g_eax = e0; g_ebx = b0; g_edx = d0; G32(0x00BBB170u) = m0;
    sub_004D643A_lifted();
    calls++;
    if ((r[0] != g_eax || r[1] != g_ebx || r[2] != g_edx || r[3] != G32(0x00BBB170u) || r[4] != g_flag_k ||
         r[5] != g_flag_a || r[6] != g_flag_b || r[7] != g_flag_cf) && bad++ < 30)
        rt_log("native check: divide %u differs: %08X / %08X: native %08X rem %08X flags %u/%08X, lifted %08X rem %08X flags %u/%08X\n",
               calls, G32(0x005D88F8u), G32(0x005D8904u), r[0], r[2], r[4], r[5], g_eax, g_edx, g_flag_k, g_flag_a);
    if ((calls & 0xFFFFFu) == 0) rt_log("native check: %u divides, %u differ\n", calls, bad);
}

void rally_native_sh_div(void)
{
    int mode = rally_native_mode();
    /* entered by a jump whose return address is not the one on the stack:
     * the lifted one's return handling */
    if (mode == 1 || (g_tail_ra && g_tail_ra != MEM32(g_esp))) { sub_004D643A_lifted(); return; }
    g_tail_ra = 0;
    g_cur_func = 0x004D643Au;
    if (mode == 2) { sh_div_check(); return; }       /* the lifted one popped the return address */
    sh_div();
    SHIM_RET_CDECL();
}

/* ---------------------------------------------------------------------------
 * The course renderer's vertex transform (0x004D69D0, SH-2 code: its
 * registers live in memory at 0x5D88F8..). For each of a block's vertices
 * (int16 x, y, z): three rows of the matrix at [0x5D8930] + 0x220 (64-bit
 * products, >> 16, + translation), the perspective divide (0x4D643A, its
 * [0xBBB170]), the projected x, y packed, and a clip code. Lifted, every
 * step went through the memory registers (~5% of a race frame on the Vita).
 * Here in locals; at the end every register, the stack slots and the x86
 * registers and flags are left as the lifted one leaves them. */
void sub_004D69D0_lifted(void);
#define SX16(a) ((uint32_t)(int32_t)(int16_t)MEM16(a))
#define R(o) G32(0x005D88F8u + (o))

static uint32_t sh_div_val(uint32_t hi, uint32_t d)   /* 0x4D643A's [0xBBB170] */
{
    uint32_t q, rem;
    if ((int32_t)hi >= (int32_t)d) return (int32_t)d >= 0 ? 0x7FFFFFFFu : 0x80000000u;
    if (!d) return 0;
    if (hi < d) q = udiv_hi(hi, d, &rem);
    else q = (uint32_t)(((uint64_t)hi << 32) / d);
    return q & 0x80000000u ? 0x7FFFFFFFu : q;
}

static inline uint64_t row3(uint32_t row, uint32_t x, uint32_t y, uint32_t z)   /* the MAC: wraps as add / adc */
{
    return (uint64_t)((int64_t)(int32_t)MEM32(row) * (int32_t)x) + (uint64_t)((int64_t)(int32_t)MEM32(row + 4) * (int32_t)y) +
           (uint64_t)((int64_t)(int32_t)MEM32(row + 8) * (int32_t)z);
}

static void course_xform(void)
{
    uint32_t esp0 = g_esp, p, cnt, r2c, r20, r1c, r14, r08, r0c, r30, r48;
    uint32_t r28 = R(0x30), rfc = R(0x04), r00 = R(0x08), r04 = R(0x0C), rf8 = R(0x00), bbb = G32(0x00BBB170u);
    uint32_t eax = g_eax, ebx = g_ebx, ecx = g_ecx, edx = g_edx, esi = g_esi, y0, z0;
    uint64_t mac = (uint64_t)R(0x40) << 32 | R(0x3C);
    MEM32(esp0 - 4u) = R(0x38);                      /* push [0x5D8930] */
    p = R(0x04);
    r2c = MEM32(p + 4u);
    cnt = SX16(p);
    r30 = R(0x38);
    r20 = MEM32(r30 + 0x1Cu);
    r1c = MEM32(r30);
    r48 = R(0x50);
    r14 = SX16(r48 + 0x8Cu);
    r0c = esp0 - 12u;
    r08 = 0x220u + r30;
    do {
        r28 = SX16(r2c);
        y0 = rfc = SX16(r2c + 2u);
        z0 = r00 = SX16(r2c + 4u);
        r2c += 6u;
        MEM32(r0c) = y0;
        MEM32(r0c + 4u) = z0;
        mac = row3(r08, r28, y0, z0);
        ecx = MEM32(r08 + 0xCu);
        r08 -= 0x20u;
        r04 = (uint32_t)(mac >> 16) + ecx;           /* depth */
        rf8 = r14;
        bbb = sh_div_val(r14, r04);                  /* call 0x4D643A */
        MEM32(r0c - 4u) = IMGC(0x004D6AE3u);          /* its return address, as pushed */
        r04 &= 0xFFFFFF00u;
        MEM32(r20 + 4u) = r04;
        r00 = MEM32(r08);
        mac = row3(r08, r28, y0, z0);
        ecx = MEM32(r08 + 0xCu);
        r08 += 0x10u;
        rfc = (uint32_t)(mac >> 16) + ecx;
        MEM32(r20 + 8u) = rfc;
        esi = r08;
        mac = row3(r08, r28, y0, z0);
        ecx = MEM32(r08 + 0xCu);
        edx = r00 = (uint32_t)(mac >> 16) + ecx;
        r08 += 0x10u;
        MEM32(r20 + 0xCu) = r00;
        if ((int32_t)r04 <= 0x80000) {
            eax = MEM32(r30 + 8u);
            if ((int32_t)rfc > (int32_t)eax || (int32_t)r00 > (int32_t)eax) goto clip1;
            eax = 0u - eax;
            if ((int32_t)rfc < (int32_t)eax || (int32_t)r00 < (int32_t)eax) goto clip1;
        }
        if ((int32_t)r1c > (int32_t)r04) {           /* nearer than the near plane */
            r04 += 2u; eax = r04; ebx = r20; MEM32(ebx + 4u) = eax;
            goto next;
        }
        r04 = bbb;
        edx = (uint32_t)((uint64_t)((int64_t)(int32_t)r04 * (int32_t)rfc) >> 32);
        rfc = edx;
        ecx = edx << 16;
        r00 = 0u - r00;
        edx = (uint32_t)((uint64_t)((int64_t)(int32_t)r04 * (int32_t)r00) >> 32);
        r00 = edx;
        edx &= 0xFFFFu;
        ecx |= edx;
        rf8 = ecx;
        ecx = ecx << 16 | ecx >> 16;
        MEM32(r20) = ecx;
        eax = SX16(r48 + 0x18u);
        if ((int32_t)rfc > (int32_t)eax) goto clip4;
        eax = 0u - eax;
        if ((int32_t)rfc < (int32_t)eax) goto clip4;
        eax = SX16(r48 + 0x1Au);
        if ((int32_t)r00 > (int32_t)eax) goto clip4;
        eax = 0u - eax;
        if ((int32_t)r00 < (int32_t)eax) goto clip4;
        ebx = r48;
        goto next;
    clip1:                                           /* outside the side planes */
        r04 += 1u; eax = r04; ebx = r20; MEM32(ebx + 4u) = eax;
        goto next;
    clip4:                                           /* off the screen */
        ebx = r20; r04 = MEM32(ebx + 4u) + 4u; eax = r04; MEM32(ebx + 4u) = eax;
    next:
        r20 += 0x10u;
    } while (--cnt);
    R(0x00) = rf8; R(0x04) = rfc; R(0x08) = r00; R(0x0C) = r04; R(0x10) = r08; R(0x14) = r0c;
    R(0x1C) = r14; R(0x24) = r1c; R(0x28) = r20; R(0x2C) = 0; R(0x30) = r28; R(0x34) = r2c;
    R(0x3C) = (uint32_t)mac; R(0x40) = (uint32_t)(mac >> 32);
    R(0x38) = MEM32(esp0 - 4u);                      /* pop [0x5D8930] */
    G32(0x00BBB170u) = bbb;
    g_flag_k = FK_ADD; g_flag_a = r0c; g_flag_b = 8; g_flag_cf = r0c + 8u < r0c;   /* add esp, 8 */
    g_eax = eax; g_ebx = ebx; g_ecx = ecx; g_edx = edx; g_esi = esi; g_edi = r0c;
}

/* RALLY_NATIVE_CHECK=1: both from the same state; what they wrote compared */
static void course_xform_check(void)
{
    enum { NREG = 23, NSTK = 5 };
    uint32_t esp0 = g_esp, cnt = (uint32_t)(uint16_t)MEM16(G32(0x005D88FCu)), out = MEM32(G32(0x005D8930u) + 0x1Cu);
    uint32_t reg0[NREG], stk0[NSTK], g0[7], bbb0 = G32(0x00BBB170u), reg1[NREG], stk1[NSTK], g1[11], bbb1, n, i, d = 0;
    static uint32_t *out0, *out1;
    static unsigned calls, bad;
    if (!cnt) cnt = 0x10000u;
    n = cnt * 4u;
    if (!out0) { out0 = (uint32_t *)malloc(0x10000u * 16u); out1 = (uint32_t *)malloc(0x10000u * 16u); }
    for (i = 0; i < NREG; i++) reg0[i] = R(4u * i);
    for (i = 0; i < NSTK; i++) stk0[i] = MEM32(esp0 - 16u + 4u * i);
    for (i = 0; i < n; i++) out0[i] = MEM32(out + 4u * i);
    g0[0] = g_eax; g0[1] = g_ebx; g0[2] = g_ecx; g0[3] = g_edx; g0[4] = g_esi; g0[5] = g_edi; g0[6] = g_ebp;
    course_xform();
    for (i = 0; i < NREG; i++) { reg1[i] = R(4u * i); R(4u * i) = reg0[i]; }
    for (i = 0; i < NSTK; i++) { stk1[i] = MEM32(esp0 - 16u + 4u * i); MEM32(esp0 - 16u + 4u * i) = stk0[i]; }
    for (i = 0; i < n; i++) { out1[i] = MEM32(out + 4u * i); MEM32(out + 4u * i) = out0[i]; }
    bbb1 = G32(0x00BBB170u); G32(0x00BBB170u) = bbb0;
    g1[0] = g_eax; g1[1] = g_ebx; g1[2] = g_ecx; g1[3] = g_edx; g1[4] = g_esi; g1[5] = g_edi;
    g1[6] = g_flag_k; g1[7] = g_flag_a; g1[8] = g_flag_b; g1[9] = g_flag_cf; g1[10] = g_esp;
    g_eax = g0[0]; g_ebx = g0[1]; g_ecx = g0[2]; g_edx = g0[3]; g_esi = g0[4]; g_edi = g0[5]; g_ebp = g0[6];
    sub_004D69D0_lifted();
    calls++;
    for (i = 0; i < n && !d; i++) if (out1[i] != MEM32(out + 4u * i)) d = 1000u + i;
    for (i = 0; i < NREG && !d; i++) if (reg1[i] != R(4u * i)) d = 100u + i;
    for (i = 0; i < NSTK && !d; i++) if (stk1[i] != MEM32(esp0 - 16u + 4u * i)) d = 200u + i;
    if (!d && bbb1 != G32(0x00BBB170u)) d = 300;
    if (!d && (g1[0] != g_eax || g1[1] != g_ebx || g1[2] != g_ecx || g1[3] != g_edx || g1[4] != g_esi || g1[5] != g_edi)) d = 400;
    if (!d && (g1[6] != g_flag_k || g1[7] != g_flag_a || g1[8] != g_flag_b || g1[9] != g_flag_cf)) d = 500;
    if (d && bad++ < 30)
        rt_log("native check: transform %u (%u vertices) differs at %u; regs native %08X %08X %08X %08X %08X %08X lifted %08X %08X %08X %08X %08X %08X\n",
               calls, cnt, d, g1[0], g1[1], g1[2], g1[3], g1[4], g1[5], g_eax, g_ebx, g_ecx, g_edx, g_esi, g_edi);
    if ((calls & 0x7FFu) == 0) rt_log("native check: %u transforms, %u differ\n", calls, bad);
    (void)g1[10];
}

void rally_native_course_xform(void)
{
    int mode = rally_native_mode();
    if (mode == 1 || (g_tail_ra && g_tail_ra != MEM32(g_esp))) { sub_004D69D0_lifted(); return; }
    g_tail_ra = 0;
    g_cur_func = 0x004D69D0u;
    if (mode == 2) { course_xform_check(); return; }   /* the lifted one popped the return address */
    course_xform();
    SHIM_RET_CDECL();
}
#undef R
#undef SX16

/* ---- the table rally_resolve looks in ----------------------------------- */
rally_fn_t rally_native(uint32_t va)
{
    int mode = rally_native_mode();
    if (mode == 1) return NULL;
    switch (va) {
    case 0x004CF330u: return mode == 2 ? native_tex_check : native_tex_convert;
    case 0x0046D98Bu: return native_staff_start;
    default: return NULL;
    }
}
