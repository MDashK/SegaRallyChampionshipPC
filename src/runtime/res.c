/* res.c - Win32 resource directories, read from mapped PE images. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "rally.h"
#include "res.h"


static uint32_t rd32(const uint8_t *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint32_t rd16(const uint8_t *p) { return p[0] | (p[1] << 8); }

const res_module_t *res_exe(void)
{
    static res_module_t m;
    m.image = g_image;
    m.size = RALLY_IMAGE_SIZE;
    return &m;
}

/* Map a PE file's headers and sections into a fresh buffer. */
static int map_pe(const char *path, res_module_t *m)
{
    FILE *f = fopen(path, "rb");
    uint8_t *buf, *img;
    long len;
    uint32_t pe, nsec, optsz, opt, size, i;
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    len = ftell(f);
    fseek(f, 0, SEEK_SET);
    buf = (uint8_t *)malloc((size_t)len);
    if (!buf || fread(buf, 1, (size_t)len, f) != (size_t)len) { fclose(f); free(buf); return 0; }
    fclose(f);
    pe = rd32(buf + 0x3c);
    if ((long)pe + 248 > len || rd32(buf + pe) != 0x4550) { free(buf); return 0; }
    nsec = rd16(buf + pe + 6);
    optsz = rd16(buf + pe + 20);
    opt = pe + 24;
    size = rd32(buf + opt + 56);
    img = (uint8_t *)calloc(1, size);
    if (!img) { free(buf); return 0; }
    memcpy(img, buf, rd32(buf + opt + 60) < size ? rd32(buf + opt + 60) : size);
    for (i = 0; i < nsec; i++) {
        const uint8_t *s = buf + opt + optsz + i * 40;
        uint32_t vsize = rd32(s + 8), va = rd32(s + 12), rsize = rd32(s + 16), rptr = rd32(s + 20);
        uint32_t n = rsize < vsize ? rsize : vsize;
        if (!vsize) n = rsize;
        if (va >= size || rptr + n > (uint32_t)len) continue;
        if (va + n > size) n = size - va;
        memcpy(img + va, buf + rptr, n);
    }
    free(buf);
    m->image = img;
    m->size = size;
    return 1;
}

const res_module_t *res_localize(void)
{
    static res_module_t m;
    static int tried;
    if (!tried) {
        char path[512];
        tried = 1;
        snprintf(path, sizeof path, "%sLOCALIZE.DLL", plat_data_dir());
        if (!map_pe(path, &m)) rt_log("res: %s not found, no localized resources\n", path);
    }
    return m.image ? &m : NULL;
}

static uint32_t rsrc_rva(const res_module_t *m)
{
    uint32_t pe = rd32(m->image + 0x3c);
    return rd32(m->image + pe + 24 + 96 + 2 * 8);
}

/* name matches a directory entry (id, or UTF-16 name) */
static int entry_match(const uint8_t *root, const uint8_t *e, uint32_t name)
{
    uint32_t n = rd32(e);
    if (name <= 0xFFFF) return !(n & 0x80000000u) && n == name;
    {
        const char *s = (const char *)(uintptr_t)name;
        const uint8_t *u;
        uint32_t len, i;
        if (!(n & 0x80000000u)) return 0;
        u = root + (n & 0x7FFFFFFFu);
        len = rd16(u);
        if (strlen(s) != len) return 0;
        for (i = 0; i < len; i++)
            if (toupper((unsigned char)s[i]) != toupper(rd16(u + 2 + 2 * i) & 0xFF)) return 0;
        return 1;
    }
}

/* the subdirectory/leaf offset for name in dir (name 0xFFFFFFFF = first) */
static int dir_find(const uint8_t *root, uint32_t dir, uint32_t name, uint32_t *out)
{
    const uint8_t *d = root + dir;
    uint32_t n = rd16(d + 12) + rd16(d + 14), i;
    for (i = 0; i < n; i++) {
        const uint8_t *e = d + 16 + 8 * i;
        if (name == 0xFFFFFFFFu || entry_match(root, e, name)) {
            *out = rd32(e + 4);
            return 1;
        }
    }
    return 0;
}

const uint8_t *res_find(const res_module_t *m, uint32_t type, uint32_t name, uint32_t *size)
{
    const uint8_t *root;
    uint32_t rva, off, leaf;
    if (!m || !m->image) return NULL;
    rva = rsrc_rva(m);
    if (!rva) return NULL;
    root = m->image + rva;
    if (name > 0xFFFF) {
        const char *s = (const char *)(uintptr_t)name;
        if (s[0] == '#') name = (uint32_t)atoi(s + 1);
    }
    if (!dir_find(root, 0, type, &off) || !(off & 0x80000000u)) return NULL;
    if (!dir_find(root, off & 0x7FFFFFFFu, name, &off) || !(off & 0x80000000u)) return NULL;
    if (!dir_find(root, off & 0x7FFFFFFFu, 0xFFFFFFFFu, &leaf) || (leaf & 0x80000000u)) return NULL;
    if (size) *size = rd32(root + leaf + 4);
    return m->image + rd32(root + leaf);
}

int res_load_string(const res_module_t *m, uint32_t id, char *out, int n)
{
    uint32_t size, i, k = 0;
    const uint8_t *p = res_find(m, RT_STRING_, (id >> 4) + 1, &size);
    if (n > 0) out[0] = 0;
    if (!p) return 0;
    for (i = 0; i < (id & 15); i++) p += 2 + 2 * rd16(p);
    {
        uint32_t len = rd16(p);
        for (i = 0; i < len; i++) {
            uint32_t c = rd16(p + 2 + 2 * i);
            if ((int)k < n - 1) out[k++] = (char)(c < 256 ? c : '?');
        }
        if (n > 0) out[k] = 0;
        return (int)len;
    }
}
