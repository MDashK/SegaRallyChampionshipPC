/* dx_com.c - vtables, stubs for unimplemented methods, GUIDs. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "dx.h"

#define MAX_VT 32
static struct { vtbl_t *v; const char *name; } s_vts[MAX_VT];
static int s_nvt;

static void com_unimpl(int slot)
{
    Face *f = ARGP(Face *, 0);
    const char *name = "?";
    int i;
    if ((uintptr_t)f >= 0x10000)
        for (i = 0; i < s_nvt; i++)
            if ((uint32_t)(uintptr_t)s_vts[i].v == f->vtbl) name = s_vts[i].name;
    rt_fatal("COM method not implemented: %s slot %d (vtable offset 0x%X), called from 0x%08X",
             name, slot, slot * 4, g_cur_func);
}

#define S(n) static void stub_##n(void) { com_unimpl(n); }
S(0) S(1) S(2) S(3) S(4) S(5) S(6) S(7) S(8) S(9) S(10) S(11) S(12) S(13) S(14) S(15)
S(16) S(17) S(18) S(19) S(20) S(21) S(22) S(23) S(24) S(25) S(26) S(27) S(28) S(29) S(30) S(31)
S(32) S(33) S(34) S(35) S(36) S(37) S(38) S(39) S(40) S(41) S(42) S(43) S(44) S(45) S(46) S(47)
#undef S
static void (*const s_stubs[VT_MAX])(void) = {
    stub_0, stub_1, stub_2, stub_3, stub_4, stub_5, stub_6, stub_7, stub_8, stub_9, stub_10, stub_11,
    stub_12, stub_13, stub_14, stub_15, stub_16, stub_17, stub_18, stub_19, stub_20, stub_21, stub_22, stub_23,
    stub_24, stub_25, stub_26, stub_27, stub_28, stub_29, stub_30, stub_31, stub_32, stub_33, stub_34, stub_35,
    stub_36, stub_37, stub_38, stub_39, stub_40, stub_41, stub_42, stub_43, stub_44, stub_45, stub_46, stub_47,
};

void com_vtbl_init(vtbl_t *v, const char *iface)
{
    int i;
    for (i = 0; i < VT_MAX; i++) v->fn[i] = (uint32_t)(uintptr_t)s_stubs[i];
    if (s_nvt < MAX_VT) { s_vts[s_nvt].v = v; s_vts[s_nvt].name = iface; s_nvt++; }
}

void face_init(Face *f, vtbl_t *v, void *obj)
{
    f->vtbl = (uint32_t)(uintptr_t)v;
    f->obj = obj;
}

static int hexv(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return 0;
}

/* GUID text -> its 16 bytes in memory order */
static void guid_bytes(const char *t, uint8_t out[16])
{
    uint8_t raw[16];
    int i, k = 0;
    for (i = 0; t[i] && k < 16; i++) {
        if (t[i] == '-') continue;
        raw[k++] = (uint8_t)(hexv(t[i]) << 4 | hexv(t[i + 1]));
        i++;
    }
    out[0] = raw[3]; out[1] = raw[2]; out[2] = raw[1]; out[3] = raw[0];
    out[4] = raw[5]; out[5] = raw[4];
    out[6] = raw[7]; out[7] = raw[6];
    memcpy(out + 8, raw + 8, 8);
}

int guid_eq(uint32_t p, const char *text)
{
    uint8_t g[16];
    if (!p) return 0;
    guid_bytes(text, g);
    return !memcmp((const void *)(uintptr_t)p, g, 16);
}
