/* imports_misc.c - the game's LOCALIZE.DLL, and the small system modules:
 * ADVAPI32 (registry), LZ32, DPLAYX (network play: absent), DXENABLE.DLL.
 *
 * LOCALIZE.DLL picks the language from the user's locale and loads menus,
 * strings and dialogs from its own resources. It is reimplemented here on
 * the DLL's resources (res.c), English by default; RALLY_LANG=0..4 picks
 * Japanese, English, French, Spanish or German.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "rally.h"
#include "res.h"
#include "vfs.h"
#include "win.h"

/* ---- LOCALIZE.DLL ---------------------------------------------------------- */
static int lang_id(void)
{
    static int lang = -1;
    if (lang < 0) {
        const char *e = getenv("RALLY_LANG");
        lang = e ? atoi(e) : 1;
        if (lang < 0 || lang > 4) lang = 1;
    }
    return lang;
}

uint32_t localize_hmodule(void) { return vfs_module_handle("LOCALIZE"); }

/* #1 WW_GetLangID(void), cdecl */
static void l_GetLangID(void) { g_eax = (uint32_t)lang_id(); SHIM_RET_CDECL(); }

/* #2 WW_LoadMenu(void), cdecl: the menu bar in the user's language */
static void l_LoadMenu(void)
{
    static const uint16_t menus[5] = { 103, 104, 106, 107, 108 };
    g_eax = user_load_menu(res_localize(), menus[lang_id()]);
    SHIM_RET_CDECL();
}

/* #3 WW_LoadString(id, buf, n), stdcall: each language is 200 ids on */
static void l_LoadString(void)
{
    char *buf = ARGP(char *, 1);
    int n = (int)ARG(2);
    res_load_string(res_localize(), ARG(0) + 200u * (uint32_t)lang_id(), buf, n);
    g_eax = n > 0 ? (uint32_t)strlen(buf) : 0;
    SHIM_RET(3);
}

/* #4 WW_LoadResource(name, type), stdcall: the resource's data */
static void l_LoadResource(void)
{
    const uint8_t *p = res_find(res_localize(), ARG(1), ARG(0), NULL);
    g_eax = (uint32_t)(uintptr_t)p;
    if (!p) rt_log("localize: resource %u/%u not found\n", ARG(1), ARG(0));
    SHIM_RET(2);
}

/* ---- ADVAPI32: no registry; the game falls back to its defaults ---------- */
#define ERROR_FILE_NOT_FOUND_ 2
static void a_RegOpenKeyExA(void)
{
    rt_log("registry: open %s -> not found\n", ARG(1) ? ARGP(const char *, 1) : "");
    g_eax = ERROR_FILE_NOT_FOUND_;
    SHIM_RET(5);
}
static void a_RegCreateKeyExA(void)
{
    if (ARG(7)) MEM32(ARG(7)) = 0x00080001u;   /* a key handle */
    if (ARG(8)) MEM32(ARG(8)) = 1;             /* REG_CREATED_NEW_KEY */
    g_eax = 0;
    SHIM_RET(9);
}
static void a_RegQueryValueExA(void) { g_eax = ERROR_FILE_NOT_FOUND_; SHIM_RET(6); }
static void a_RegCloseKey(void) { g_eax = 0; SHIM_RET(1); }

/* ---- LZ32: files compressed by COMPRESS.EXE ("SZDD", models\*.MD_ ...) ------
 * The whole file is read and expanded into memory when it is opened (plain
 * files are read as they are), so LZRead is a copy. */
typedef struct { uint8_t *data; uint32_t size, pos; } lzfile_t;
#define LZ_MAX 16
#define LZ_BASE 0x700u
static lzfile_t s_lz[LZ_MAX];

static uint8_t *szdd_expand(const uint8_t *in, uint32_t n, uint32_t *outn)
{
    uint8_t win[4096], *out;
    uint32_t size = in[10] | (in[11] << 8) | (in[12] << 16) | ((uint32_t)in[13] << 24);
    uint32_t i = 14, o = 0, wp = 4096 - 16;
    memset(win, ' ', sizeof win);
    out = (uint8_t *)malloc(size ? size : 1);
    if (!out) return NULL;
    while (i < n && o < size) {
        uint32_t ctl = in[i++], bit;
        for (bit = 0; bit < 8 && i < n && o < size; bit++) {
            if (ctl & (1u << bit)) {
                uint8_t c = in[i++];
                out[o++] = c;
                win[wp] = c;
                wp = (wp + 1) & 4095;
            } else {
                uint32_t pos, len, k;
                if (i + 1 >= n) break;
                pos = in[i] | ((in[i + 1] & 0xF0u) << 4);
                len = (in[i + 1] & 0x0Fu) + 3;
                i += 2;
                for (k = 0; k < len && o < size; k++) {
                    uint8_t c = win[(pos + k) & 4095];
                    out[o++] = c;
                    win[wp] = c;
                    wp = (wp + 1) & 4095;
                }
            }
        }
    }
    *outn = o;
    return out;
}

static lzfile_t *lz(uint32_t h)
{
    uint32_t i = h - LZ_BASE;
    return h >= LZ_BASE && i < LZ_MAX && s_lz[i].data ? &s_lz[i] : NULL;
}

/* LZOpenFileA(name, OFSTRUCT*, style) */
static void z_LZOpenFileA(void)
{
    uint32_t h = vfs_open(ARGP(const char *, 0), 0x80000000u, 3), n, i;
    uint8_t *raw;
    g_eax = 0xFFFFFFFFu;   /* LZERROR_BADINHANDLE-ish: the game checks < 0 */
    if (h == 0xFFFFFFFFu) { SHIM_RET(3); return; }
    n = vfs_size(h);
    raw = (uint8_t *)malloc(n ? n : 1);
    if (raw && vfs_read(h, raw, n) == (int32_t)n) {
        for (i = 0; i < LZ_MAX && s_lz[i].data; i++) {}
        if (i < LZ_MAX) {
            lzfile_t *f = &s_lz[i];
            if (n >= 14 && !memcmp(raw, "SZDD\x88\xF0\x27\x33", 8)) {
                f->data = szdd_expand(raw, n, &f->size);
                free(raw);
            } else {
                f->data = raw;
                f->size = n;
            }
            raw = NULL;
            f->pos = 0;
            if (f->data) g_eax = LZ_BASE + i;
        }
    }
    free(raw);
    vfs_close(h);
    SHIM_RET(3);
}

static void z_LZSeek(void)
{
    lzfile_t *f = lz(ARG(0));
    int32_t off = (int32_t)ARG(1), np;
    if (!f) { g_eax = 0xFFFFFFFFu; SHIM_RET(3); return; }
    np = ARG(2) == 1 ? (int32_t)f->pos + off : ARG(2) == 2 ? (int32_t)f->size + off : off;
    if (np < 0) np = 0;
    f->pos = (uint32_t)np;
    g_eax = f->pos;
    SHIM_RET(3);
}

static void z_LZRead(void)
{
    lzfile_t *f = lz(ARG(0));
    uint32_t n = ARG(2);
    if (!f) { g_eax = 0xFFFFFFFFu; SHIM_RET(3); return; }
    if (f->pos >= f->size) n = 0;
    else if (n > f->size - f->pos) n = f->size - f->pos;
    memcpy(ARGP(void *, 1), f->data + f->pos, n);
    f->pos += n;
    g_eax = n;
    SHIM_RET(3);
}

static void z_LZClose(void)
{
    lzfile_t *f = lz(ARG(0));
    if (f) { free(f->data); f->data = NULL; }
    SHIM_RET(1);
}

/* ---- DPLAYX: no network play -------------------------------------------------- */
#define DPERR_UNAVAILABLE 0x88770000u + 1022u
static void d_DirectPlayEnumerate(void) { g_eax = 0; SHIM_RET(2); }          /* #2: no providers */
static void d_DirectPlayCreate(void) { g_eax = DPERR_UNAVAILABLE; SHIM_RET(3); }   /* #1 */

/* ---- DXENABLE.DLL --------------------------------------------------------------
 * #2 _DirectXEnabler2(hwnd, out), stdcall: the DirectDraw driver the user
 * picked (a description string first) and, at +0x3EC, whether to run in a
 * window. Empty and 0: the primary display, full screen. */
static void x_ord2(void)
{
    if (ARG(1)) memset(ARGP(void *, 1), 0, 0x3F0);
    g_eax = 0;
    SHIM_RET(2);
}

static const rally_shim_t s_misc[] = {
    { "LOCALIZE", "#1", l_GetLangID },
    { "LOCALIZE", "#2", l_LoadMenu },
    { "LOCALIZE", "#3", l_LoadString },
    { "LOCALIZE", "#4", l_LoadResource },
    { "ADVAPI32", "RegOpenKeyExA", a_RegOpenKeyExA },
    { "ADVAPI32", "RegCreateKeyExA", a_RegCreateKeyExA },
    { "ADVAPI32", "RegQueryValueExA", a_RegQueryValueExA },
    { "ADVAPI32", "RegCloseKey", a_RegCloseKey },
    { "LZ32", "LZOpenFileA", z_LZOpenFileA },
    { "LZ32", "LZSeek", z_LZSeek },
    { "LZ32", "LZRead", z_LZRead },
    { "LZ32", "LZClose", z_LZClose },
    { "DPLAYX", "#1", d_DirectPlayCreate },
    { "DPLAYX", "#2", d_DirectPlayEnumerate },
    { "DXENABLE", "#2", x_ord2 },
};

void imports_misc_init(void)
{
    imports_register(s_misc, (int)(sizeof s_misc / sizeof s_misc[0]));
}
