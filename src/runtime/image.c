/* image.c - load RALLYD3D.EXE's image at run time.
 *
 * The user's exe is read from the game folder, its sections copied into
 * g_image[] (laid out as in the original address space) and its base
 * relocations applied:
 *   - every relocated value becomes the host address of what it points at
 *     (guest pointers are host pointers), code addresses included: the game
 *     reads tables and strings stored inside .text, and calls through code
 *     pointers go through rally_resolve(), which maps them back to VAs.
 * The import address table is then filled with host shims (imports.c), so
 * `call [__imp_X]` in the lifted code calls the shim directly.
 *
 * The exe the original 2012 Direct3D patch made, and the same file with its
 * WINMM import renamed to _INMM (the _inmm.dll CD-audio wrapper), both work:
 * their code and data are identical.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "rally.h"

#if defined(__XBOX360__)
/* reserved at RALLY_IMAGE_FIXED by xbox360/plat_x360.cpp (rally_config.h) */
typedef char rally_assert_image_fits[(RALLY_IMAGE_SIZE <= RALLY_IMAGE_FIXED_BYTES) ? 1 : -1];
#elif defined(_MSC_VER)
__declspec(align(4096)) unsigned char g_image[RALLY_IMAGE_SIZE];
#else
unsigned char g_image[RALLY_IMAGE_SIZE] __attribute__((aligned(4096)));
#endif

static uint32_t s_entry;

static uint32_t rd32(const uint8_t *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint32_t rd16(const uint8_t *p) { return p[0] | (p[1] << 8); }

uint32_t image_entry(void) { return s_entry; }

/* "_INMM.dll" -> "WINMM", "kernel32.dll" -> "KERNEL32" */
static void norm_dll(const char *in, char *out, int n)
{
    int i = 0;
    for (; *in && *in != '.' && i < n - 1; in++)
        out[i++] = (char)toupper((unsigned char)*in);
    out[i] = 0;
    if (!strcmp(out, "_INMM")) strcpy(out, "WINMM");
}

/* The _inmm wrapper patch replaced the first letter of each WINMM name with
 * '_' (timeGetTime -> _imeGetTime). Put it back. */
static const char *norm_name(const char *dll, const char *name)
{
    static const char *const winmm[] = {
        "timeGetTime", "mciSendCommandA", "mmioAscend", "mmioClose", "mmioDescend",
        "mmioOpenA", "mmioRead", "joyGetDevCapsA", "joyGetNumDevs", "joyGetPosEx",
    };
    size_t i;
    if (strcmp(dll, "WINMM") || name[0] != '_')
        return name;
    for (i = 0; i < sizeof winmm / sizeof winmm[0]; i++)
        if (!strcmp(winmm[i] + 1, name + 1))
            return winmm[i];
    return name;
}

static int bind_imports(uint32_t idata_rva)
{
    const uint8_t *d;
    int unresolved = 0, bound = 0;
    for (d = g_image + idata_rva; rd32(d + 12); d += 20) {
        char dll[64];
        uint32_t lookup = rd32(d) ? rd32(d) : rd32(d + 16);
        uint32_t iat = rd32(d + 16);
        uint32_t k;
        norm_dll((const char *)g_image + rd32(d + 12), dll, sizeof dll);
        for (k = 0;; k++) {
            uint32_t t = rd32(g_image + lookup + 4 * k);
            char ordname[16];
            const char *name;
            rally_fn_t fn;
            if (!t) break;
            if (t & 0x80000000u) {
                snprintf(ordname, sizeof ordname, "#%u", t & 0xFFFFu);
                name = ordname;
            } else {
                name = norm_name(dll, (const char *)g_image + t + 2);
            }
            fn = imports_lookup(dll, name);
            if (!fn) { unresolved++; continue; }
            memcpy(g_image + iat + 4 * k, &fn, 4);
            bound++;
        }
    }
    rt_log("image: %d imports bound%s\n", bound, unresolved ? " (some unresolved!)" : "");
    return unresolved == 0;
}

int image_load(const char *path)
{
    FILE *f = fopen(path, "rb");
    uint8_t *buf;
    long len;
    uint32_t pe, nsec, optsz, opt, sec, i, base, size, relrva, relsize, nreloc = 0, ncode = 0;

    if (!f) { rt_log("image: cannot open %s\n", path); return 0; }
    fseek(f, 0, SEEK_END);
    len = ftell(f);
    fseek(f, 0, SEEK_SET);
    buf = (uint8_t *)malloc((size_t)len);
    if (!buf || fread(buf, 1, (size_t)len, f) != (size_t)len) { fclose(f); free(buf); return 0; }
    fclose(f);

    pe = rd32(buf + 0x3c);
    if (rd32(buf + pe) != 0x4550) { rt_log("image: %s is not a PE file\n", path); free(buf); return 0; }
    nsec = rd16(buf + pe + 6);
    optsz = rd16(buf + pe + 20);
    opt = pe + 24;
    base = rd32(buf + opt + 28);
    size = rd32(buf + opt + 56);
    if (rd32(buf + pe + 8) != RALLY_EXE_STAMP || base != RALLY_IMAGE_BASE || size != RALLY_IMAGE_SIZE) {
        rt_log("image: %s is not the RALLYD3D.EXE this build was lifted from\n", path);
        free(buf);
        return 0;
    }
    memset(g_image, 0, RALLY_IMAGE_SIZE);
    memcpy(g_image, buf, rd32(buf + opt + 60));            /* headers */
    sec = opt + optsz;
    for (i = 0; i < nsec; i++) {
        const uint8_t *s = buf + sec + i * 40;
        uint32_t vsize = rd32(s + 8), va = rd32(s + 12), rsize = rd32(s + 16), rptr = rd32(s + 20);
        uint32_t n = rsize < vsize ? rsize : vsize;
        if (va + n > size) n = size - va;
        memcpy(g_image + va, buf + rptr, n);
    }
    s_entry = base + rd32(buf + opt + 16);
    free(buf);

    relrva = rd32(g_image + opt + 96 + 5 * 8);
    relsize = rd32(g_image + opt + 96 + 5 * 8 + 4);
    {
        uint32_t off = 0;
        uint32_t delta = (uint32_t)(uintptr_t)g_image - base;
        while (off + 8 <= relsize) {
            uint32_t page = rd32(g_image + relrva + off);
            uint32_t bsize = rd32(g_image + relrva + off + 4);
            uint32_t k;
            if (bsize < 8) break;
            for (k = 8; k + 2 <= bsize; k += 2) {
                uint32_t e = rd16(g_image + relrva + off + k), v;
                uint8_t *slot;
                if ((e >> 12) != 3) continue;            /* HIGHLOW only */
                slot = g_image + page + (e & 0xfff);
                v = rd32(slot);
                nreloc++;
                if (v >= base && v < base + size) {
                    int code = rally_is_guest_code(v);
                    ncode += code;
                    v += delta;
                    if (code) v ^= RALLY_CODE_FLIP;      /* a code pointer as kept (rally_config.h) */
                    memcpy(slot, &v, 4);
                }
            }
            off += bsize;
        }
    }
    rt_log("image: %s loaded at %p, %u relocations (%u to code)\n",
           path, (void *)g_image, nreloc, ncode);
    return bind_imports(rd32(g_image + opt + 96 + 1 * 8));
}
