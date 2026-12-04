/* vfs.c - files, RALLY.INI and module handles for the game, on the C library.
 *
 * Paths: the game opens files by relative name ("MODELS\\DESE00.BIN") and,
 * in a few places the 2012 Direct3D patch left, by absolute ones from the
 * original install ("C:\\SEGA\\SRALLY\\..."). Every path is looked up in the
 * data folder: first as given (drive removed), then with its leading folders
 * dropped one at a time, until a file exists. Separators become '/' where
 * the host wants them. The Vita's exFAT and Windows are case-insensitive, so
 * case is left alone.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "rally.h"
#include "vfs.h"
#include "perf.h"

#if defined(_WIN32) || defined(__XBOX360__)   /* the 360's kernel wants back slashes */
#define SEP '\\'
#else
#define SEP '/'
#endif

int strncasecmp_portable(const char *a, const char *b, size_t n)
{
    for (; n; n--, a++, b++) {
        int d = tolower((unsigned char)*a) - tolower((unsigned char)*b);
        if (d || !*a) return d;
    }
    return 0;
}

int strcasecmp_portable(const char *a, const char *b)
{
    return strncasecmp_portable(a, b, (size_t)-1);
}

static int exists(const char *p)
{
    FILE *f = fopen(p, "rb");
    if (f) fclose(f);
    return f != NULL;
}

/* Names already looked up (each lookup tries a file or several: slow on the
 * Vita's memory card). Cleared whenever a file is created or written. */
#define MAP_CACHE 128
static struct { char in[160]; char out[512]; int found; } s_map[MAP_CACHE];
static int s_map_n, s_map_next;
static void map_cache_clear(void) { s_map_n = 0; s_map_next = 0; }

static int vfs_map_uncached(const char *in, char *out, int outsz);

int vfs_map(const char *in, char *out, int outsz)
{
    int i, r;
    if (!in) { out[0] = 0; return 0; }
    if (strlen(in) < sizeof s_map[0].in)
        for (i = 0; i < s_map_n; i++)
            if (!strcmp(s_map[i].in, in)) { snprintf(out, (size_t)outsz, "%s", s_map[i].out); return s_map[i].found; }
    r = vfs_map_uncached(in, out, outsz);
    if (strlen(in) < sizeof s_map[0].in) {
        i = s_map_next;
        s_map_next = (s_map_next + 1) % MAP_CACHE;
        if (s_map_n < MAP_CACHE) s_map_n++;
        snprintf(s_map[i].in, sizeof s_map[i].in, "%s", in);
        snprintf(s_map[i].out, sizeof s_map[i].out, "%s", out);
        s_map[i].found = r;
    }
    return r;
}

static int vfs_map_uncached(const char *in, char *out, int outsz)
{
    char rel[512];
    const char *p = in;
    int i;
    if (isalpha((unsigned char)p[0]) && p[1] == ':') p += 2;
    while (*p == '\\' || *p == '/') p++;
    if (p[0] == '.' && (p[1] == '\\' || p[1] == '/')) p += 2;
    for (i = 0; p[i] && i < (int)sizeof rel - 1; i++)
        rel[i] = (p[i] == '\\' || p[i] == '/') ? SEP : p[i];
    rel[i] = 0;
    /* as given, then dropping leading folders (an absolute install path) */
    for (p = rel; p && *p;) {
        snprintf(out, outsz, "%s%s", plat_data_dir(), p);
        if (exists(out)) return 1;
        p = strchr(p, SEP);
        if (p) p++;
    }
    snprintf(out, outsz, "%s%s", plat_data_dir(), rel);  /* new file: as given */
    return 0;
}

/* ---- handles ------------------------------------------------------------- */
#define MAX_FILES 64
#define HANDLE_BASE 0x100u
/* a file opened only to read is read whole at open and served from memory
 * (the game reads in small pieces; the Vita's card is slow per access) */
typedef struct { int used; FILE *fp; char path[512]; uint8_t *mem; uint32_t size, pos; int cache; } vfile_t;

/* Files opened to read are read whole, and kept: the game opens the same
 * file again and again (scroll\archive.bin, 3.6 MB, ~100 times per course
 * loaded: read whole each time that was ~375 MB, a minute on the Vita's
 * card). A file written is dropped from here. */
#define FCACHE 12
#if defined(__vita__)
#define FCACHE_BYTES (16u << 20)   /* the heap is 192 MB, and vitaGL spills into it */
#else
#define FCACHE_BYTES (48u << 20)
#endif
static struct { char path[512]; uint8_t *mem; uint32_t size; int refs; unsigned last; } s_fc[FCACHE];
static unsigned s_fc_tick;

static uint32_t fc_total(void)
{
    uint32_t t = 0;
    int i;
    for (i = 0; i < FCACHE; i++) if (s_fc[i].mem) t += s_fc[i].size;
    return t;
}

/* A time attack's stored run (DESERT.GST ...): a 104-byte header, then the
 * input words of the run, one a pass, which repeat most of the time (90-96 %
 * of the first 512 in the four GHOST_x.DAT). A file saved with something
 * else in that buffer (console test 8: the attract demo's ADSAFARI.MAD data,
 * 24 %) drives the ghost into a wall, and stays until a better time replaces
 * it: such a file is read as empty, as the game's own empty .GST files (no
 * stored run), and the next time attack stores a real one. */
static int ghost_damaged(const char *path, const uint8_t *mem, uint32_t n)
{
    size_t len = strlen(path);
    uint32_t i, same = 0;
    if (len < 4 || strcasecmp_portable(path + len - 4, ".GST") || n < 0x68u + 1026u) return 0;
    for (i = 0; i < 511; i++) {
        const uint8_t *w = mem + 0x68 + 2 * i;
        same += w[0] == w[2] && w[1] == w[3];
    }
    if (same * 2 >= 511) return 0;
    rt_log("ghost: %s holds no recorded run (%u of 511 words repeat): read as empty\n", path, same);
    return 1;
}

static int fc_find(const char *path)
{
    int i;
    for (i = 0; i < FCACHE; i++) if (s_fc[i].mem && s_fc[i].path[0] && !strcmp(s_fc[i].path, path)) return i;
    return -1;
}

static void fc_free(int i)
{
    free(s_fc[i].mem);
    s_fc[i].mem = NULL;
    s_fc[i].path[0] = 0;
    s_fc[i].refs = 0;
}

/* keep mem (size bytes of path, held by one open file): the slot, or -1
 * (then the file owns the buffer) */
static int fc_add(const char *path, uint8_t *mem, uint32_t size)
{
    int i, slot = -1;
    if (size > FCACHE_BYTES / 2) return -1;
    for (;;) {
        int lru = -1;
        for (i = 0; i < FCACHE; i++) if (!s_fc[i].mem) { slot = i; break; }
        if (slot >= 0 && fc_total() + size <= FCACHE_BYTES) break;
        for (i = 0; i < FCACHE; i++)
            if (s_fc[i].mem && !s_fc[i].refs && (lru < 0 || s_fc[i].last < s_fc[lru].last)) lru = i;
        if (lru < 0) return -1;              /* all in use */
        fc_free(lru);
        slot = -1;
    }
    strncpy(s_fc[slot].path, path, sizeof s_fc[slot].path - 1);
    s_fc[slot].path[sizeof s_fc[slot].path - 1] = 0;
    s_fc[slot].mem = mem;
    s_fc[slot].size = size;
    s_fc[slot].refs = 1;
    s_fc[slot].last = ++s_fc_tick;
    return slot;
}

/* the file at path is being written: what was kept of it is stale */
void vfs_cache_drop(const char *path)
{
    int i = fc_find(path);
    if (i < 0) return;
    if (s_fc[i].refs) s_fc[i].path[0] = 0;   /* freed at its last close */
    else fc_free(i);
}
static vfile_t s_files[MAX_FILES];

static vfile_t *vf(uint32_t h)
{
    uint32_t i = (h - HANDLE_BASE) / 4;
    if (h < HANDLE_BASE || (h - HANDLE_BASE) % 4 || i >= MAX_FILES || !s_files[i].used) return NULL;
    return &s_files[i];
}

int vfs_is_file(uint32_t h) { return vf(h) != NULL; }

uint32_t vfs_open(const char *game_path, uint32_t access, uint32_t disp)
{
    char path[512];
    const char *mode;
    int have = vfs_map(game_path, path, sizeof path), i;
    FILE *fp;
    int write = (access & 0x40000000u) != 0;
    uint64_t t0;
    port_file_opened(game_path);   /* port.c: what is loaded (the ceremony's models) */
    switch (disp) {
    case 1: if (have) return 0xFFFFFFFFu; mode = "w+b"; break;            /* CREATE_NEW */
    case 2: mode = write ? "w+b" : "w+b"; break;                          /* CREATE_ALWAYS */
    case 4: mode = have ? (write ? "r+b" : "rb") : "w+b"; break;          /* OPEN_ALWAYS */
    case 5: if (!have) return 0xFFFFFFFFu; mode = "w+b"; break;           /* TRUNCATE_EXISTING */
    default: if (!have) { rt_log("open: %s not found (from 0x%08X)\n", game_path, g_cur_func); return 0xFFFFFFFFu; }
             mode = write ? "r+b" : "rb"; break;                         /* OPEN_EXISTING */
    }
    if (strcmp(mode, "rb")) { map_cache_clear(); vfs_cache_drop(path); }   /* a file may be created or changed */
    t0 = plat_time_us();
    if (!strcmp(mode, "rb")) {                     /* read before and kept: no need to open it */
        int c = fc_find(path);
        if (c >= 0) {
            for (i = 0; i < MAX_FILES && s_files[i].used; i++) {}
            if (i < MAX_FILES) {
                memset(&s_files[i], 0, sizeof s_files[i]);
                s_files[i].used = 1;
                s_fc[c].refs++;
                s_fc[c].last = ++s_fc_tick;
                s_files[i].mem = s_fc[c].mem;
                s_files[i].size = s_fc[c].size;
                s_files[i].cache = c;
                strncpy(s_files[i].path, path, sizeof s_files[i].path - 1);
                perf_add(PERF_FILE, plat_time_us() - t0);
                return HANDLE_BASE + 4u * (uint32_t)i;
            }
        }
    }
    g_perf_phase = PH_FILE;
    fp = fopen(path, mode);
    if (!fp) { g_perf_phase = PH_GAME; rt_log("open: %s (%s) failed\n", game_path, path); return 0xFFFFFFFFu; }
    for (i = 0; i < MAX_FILES; i++) {
        if (!s_files[i].used) {
            s_files[i].used = 1;
            s_files[i].fp = fp;
            s_files[i].mem = NULL;
            s_files[i].size = s_files[i].pos = 0;
            s_files[i].cache = -1;
            if (!strcmp(mode, "rb")) {
                {
                    long n;
                    setvbuf(fp, NULL, _IONBF, 0);   /* one read straight into the buffer */
                    fseek(fp, 0, SEEK_END);
                    n = ftell(fp);
                    fseek(fp, 0, SEEK_SET);
                    if (n > 0 && n < (64L << 20)) {
                        s_files[i].mem = (uint8_t *)malloc((size_t)n);
                        if (s_files[i].mem && fread(s_files[i].mem, 1, (size_t)n, fp) == (size_t)n) {
                            s_files[i].size = (uint32_t)n;
                            press_start_patch(path, s_files[i].mem, (uint32_t)n);   /* "Press Start Button" */
                            if (ghost_damaged(path, s_files[i].mem, (uint32_t)n)) s_files[i].size = 0;   /* read as empty */
                            else s_files[i].cache = fc_add(path, s_files[i].mem, (uint32_t)n);
                        } else { free(s_files[i].mem); s_files[i].mem = NULL; fseek(fp, 0, SEEK_SET); }
                    }
                    if (s_files[i].mem) { fclose(fp); s_files[i].fp = NULL; }   /* all in memory now */
                }
            }
            strncpy(s_files[i].path, path, sizeof s_files[i].path - 1);
            perf_add(PERF_FILE, plat_time_us() - t0);
            g_perf_phase = PH_GAME;
            {
                static int verbose = -1;
                if (verbose < 0) verbose = getenv("RALLY_LOG_FILES") != NULL;
                if (verbose) rt_log("%7u open: %s -> %s (%s, from 0x%08X)\n", (unsigned)(plat_time_us() / 1000u),
                                    game_path, path, mode, g_cur_func);
            }
            return HANDLE_BASE + 4u * (uint32_t)i;
        }
    }
    fclose(fp);
    rt_log("open: too many files\n");
    return 0xFFFFFFFFu;
}

int32_t vfs_read(uint32_t h, void *buf, uint32_t n)
{
    vfile_t *f = vf(h);
    if (!f) return -1;
    if (f->mem) {
        uint32_t left = f->pos < f->size ? f->size - f->pos : 0;
        if (n > left) n = left;
        memcpy(buf, f->mem + f->pos, n);
        f->pos += n;
        return (int32_t)n;
    }
    return (int32_t)fread(buf, 1, n, f->fp);
}

int32_t vfs_write(uint32_t h, const void *buf, uint32_t n)
{
    vfile_t *f = vf(h);
    return f && f->fp ? (int32_t)fwrite(buf, 1, n, f->fp) : -1;
}

uint32_t vfs_seek(uint32_t h, int32_t off, int whence)
{
    vfile_t *f = vf(h);
    if (!f) return 0xFFFFFFFFu;
    if (f->mem) {
        int64_t p = whence == 1 ? (int64_t)f->pos + off : whence == 2 ? (int64_t)f->size + off : (int64_t)off;
        if (p < 0) p = 0;
        f->pos = (uint32_t)p;
        return f->pos;
    }
    fseek(f->fp, off, whence == 1 ? SEEK_CUR : whence == 2 ? SEEK_END : SEEK_SET);
    return (uint32_t)ftell(f->fp);
}

uint32_t vfs_size(uint32_t h)
{
    vfile_t *f = vf(h);
    long cur, end;
    if (!f) return 0xFFFFFFFFu;
    if (f->mem) return f->size;
    cur = ftell(f->fp);
    fseek(f->fp, 0, SEEK_END);
    end = ftell(f->fp);
    fseek(f->fp, cur, SEEK_SET);
    return (uint32_t)end;
}

int vfs_close(uint32_t h)
{
    vfile_t *f = vf(h);
    if (!f) return -1;
    if (f->fp) fclose(f->fp);
    f->fp = NULL;
    f->used = 0;
    if (f->cache >= 0) {
        int c = f->cache;
        if (--s_fc[c].refs <= 0) {
            s_fc[c].refs = 0;
            if (!s_fc[c].path[0]) fc_free(c);   /* dropped while open */
        }
    } else {
        free(f->mem);
    }
    f->mem = NULL;
    f->cache = -1;
    return 0;
}

int vfs_truncate(uint32_t h)
{
    (void)h;      /* the game only truncates files it has just rewritten */
    return 0;
}

/* ---- profile strings ----------------------------------------------------- */
/* A tiny INI store: the whole file in memory, rewritten on every change. */
typedef struct { char *text; size_t len; char path[512]; } ini_t;
static ini_t s_ini[4];

static ini_t *ini_load(const char *file)
{
    char path[512];
    FILE *f;
    int i;
    vfs_map(file ? file : "WIN.INI", path, sizeof path);
    for (i = 0; i < 4; i++)
        if (s_ini[i].text && !strcmp(s_ini[i].path, path)) return &s_ini[i];
    for (i = 0; i < 4 && s_ini[i].text; i++) {}
    if (i == 4) { free(s_ini[0].text); s_ini[0].text = NULL; i = 0; }
    f = fopen(path, "rb");
    s_ini[i].len = 0;
    s_ini[i].text = NULL;
    if (f) {
        fseek(f, 0, SEEK_END);
        s_ini[i].len = (size_t)ftell(f);
        fseek(f, 0, SEEK_SET);
        s_ini[i].text = (char *)malloc(s_ini[i].len + 1);
        s_ini[i].len = fread(s_ini[i].text, 1, s_ini[i].len, f);
        fclose(f);
    } else {
        s_ini[i].text = (char *)malloc(1);
    }
    s_ini[i].text[s_ini[i].len] = 0;
    strcpy(s_ini[i].path, path);
    return &s_ini[i];
}

/* Find "key=" inside [sec]: returns pointer to the value and its length. */
static const char *ini_find(ini_t *ini, const char *sec, const char *key, size_t *vlen,
                            const char **sec_end)
{
    const char *p = ini->text, *line;
    int in_sec = 0;
    *sec_end = NULL;
    while (*p) {
        size_t n;
        line = p;
        while (*p && *p != '\n') p++;
        n = (size_t)(p - line);
        if (*p) p++;
        while (n && (line[n - 1] == '\r' || line[n - 1] == ' ')) n--;
        while (n && (*line == ' ' || *line == '\t')) { line++; n--; }
        if (n && line[0] == '[') {
            const char *e = memchr(line, ']', n);
            if (in_sec) { *sec_end = line; return NULL; }
            in_sec = e && (size_t)(e - line - 1) == strlen(sec) && !strncasecmp_portable(line + 1, sec, strlen(sec));
            continue;
        }
        if (in_sec && key) {
            const char *eq = memchr(line, '=', n);
            size_t kl = eq ? (size_t)(eq - line) : 0;
            while (kl && line[kl - 1] == ' ') kl--;
            if (eq && kl == strlen(key) && !strncasecmp_portable(line, key, kl)) {
                const char *v = eq + 1;
                while (v < line + n && *v == ' ') v++;
                *vlen = (size_t)(line + n - v);
                return v;
            }
        }
    }
    if (in_sec) *sec_end = ini->text + ini->len;
    return NULL;
}

uint32_t ini_get_string(const char *sec, const char *key, const char *def,
                        char *out, uint32_t size, const char *file)
{
    ini_t *ini = ini_load(file);
    size_t vlen = 0;
    const char *end, *v;
    if (!size) return 0;
    v = (sec && key) ? ini_find(ini, sec, key, &vlen, &end) : NULL;
    if (!v) { v = def ? def : ""; vlen = strlen(v); }
    if (vlen > size - 1) vlen = size - 1;
    memcpy(out, v, vlen);
    out[vlen] = 0;
    return (uint32_t)vlen;
}

int ini_get_int(const char *sec, const char *key, int def, const char *file)
{
    char buf[64];
    if (!ini_get_string(sec, key, "", buf, sizeof buf, file)) return def;
    return (int)strtol(buf, NULL, 10);
}

int ini_put_string(const char *sec, const char *key, const char *val, const char *file)
{
    ini_t *ini = ini_load(file);
    size_t vlen = 0, pre, post_off;
    const char *end, *v = ini_find(ini, sec, key, &vlen, &end);
    char *nt, line[600];
    FILE *f;
    if (!key) return 1;                     /* deleting sections: not used by the game */
    if (v) {
        pre = (size_t)(v - ini->text);
        post_off = pre + vlen;
        snprintf(line, sizeof line, "%s", val ? val : "");
    } else if (end) {
        pre = post_off = (size_t)(end - ini->text);
        snprintf(line, sizeof line, "%s=%s\r\n", key, val ? val : "");
    } else {
        pre = post_off = ini->len;
        snprintf(line, sizeof line, "%s[%s]\r\n%s=%s\r\n",
                 (ini->len && ini->text[ini->len - 1] != '\n') ? "\r\n" : "", sec, key, val ? val : "");
    }
    nt = (char *)malloc(ini->len - (post_off - pre) + strlen(line) + 1);
    memcpy(nt, ini->text, pre);
    memcpy(nt + pre, line, strlen(line));
    memcpy(nt + pre + strlen(line), ini->text + post_off, ini->len - post_off);
    ini->len = ini->len - (post_off - pre) + strlen(line);
    nt[ini->len] = 0;
    free(ini->text);
    ini->text = nt;
    vfs_cache_drop(ini->path);
    f = fopen(ini->path, "wb");
    if (f) { fwrite(ini->text, 1, ini->len, f); fclose(f); }
    return 1;
}

/* ---- modules ------------------------------------------------------------- */
/* Handles for the modules the game asks for by name: 0x7FF00000 + 0x10 * n.
 * GetProcAddress on one returns the import shim of that name, if any. */
static const char *const s_modules[] = { "LOCALIZE", "DDRAW", "DSOUND", "DPLAYX", "DXENABLE",
                                         "WINMM", "KERNEL32", "USER32", "GDI32" };   /* not FF: no force feedback */
#define MOD_BASE 0x7FF00000u

static int module_index(const char *name)
{
    char up[64];
    int i;
    const char *b = name;
    for (i = 0; name[i]; i++) if (name[i] == '\\' || name[i] == '/') b = name + i + 1;
    for (i = 0; b[i] && b[i] != '.' && i < 63; i++) up[i] = (char)toupper((unsigned char)b[i]);
    up[i] = 0;
    for (i = 0; i < (int)(sizeof s_modules / sizeof s_modules[0]); i++)
        if (!strcmp(up, s_modules[i])) return i;
    return -1;
}

uint32_t vfs_module_handle(const char *name)
{
    int i = module_index(name);
    return i < 0 ? 0 : MOD_BASE + 0x10u * (uint32_t)i;
}

uint32_t vfs_load_library(const char *name)
{
    uint32_t h = vfs_module_handle(name);
    rt_log("LoadLibrary(%s) -> 0x%08X\n", name, h);
    return h;
}

uint32_t vfs_get_proc(uint32_t module, uint32_t name)
{
    uint32_t i = (module - MOD_BASE) / 0x10u;
    char ord[16];
    const char *n;
    rally_fn_t fn;
    if (module < MOD_BASE || i >= sizeof s_modules / sizeof s_modules[0]) return 0;
    if (name < 0x10000u) { snprintf(ord, sizeof ord, "#%u", name); n = ord; }
    else n = (const char *)(uintptr_t)name;
    fn = imports_lookup(s_modules[i], n);
    rt_log("GetProcAddress(%s, %s) -> %p\n", s_modules[i], n, (void *)fn);
    return (uint32_t)(uintptr_t)fn;
}
