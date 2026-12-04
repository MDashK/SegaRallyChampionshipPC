/* press_start.c - "Press Start Button" instead of the PC's "Press Enter key".
 *
 * Two pictures say it: the attract demo's (a 224x32 8-bit BMP inside
 * SCROLL/ARCHIVE.BIN, the SCROBJ ADV_PUSH picture) and the title's
 * (TITLE_A.BG, 640x480 8-bit, at 41..256 x 449..469). When the game reads
 * those files (vfs.c, read whole), the text is drawn over them from the
 * masks in press_start.h (tools/make_texts.py, DejaVu fonts), in the
 * pictures' own palette entries. Only the exact pictures of the English PC
 * version are changed (their pixels' FNV-1a hash). */
#include <string.h>
#include <stdint.h>
#include "rally.h"
#include "vfs.h"
#include "press_start.h"

static uint32_t fnv(const uint8_t *p, uint32_t n)
{
    uint32_t h = 0x811C9DC5u;
    while (n--) h = (h ^ *p++) * 0x01000193u;
    return h;
}

static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

/* an 8-bit bottom-up BMP at b (n bytes): its pixels, or NULL */
static uint8_t *bmp8(uint8_t *b, uint32_t n, int w, int h)
{
    uint32_t po;
    if (n < 54 || b[0] != 'B' || b[1] != 'M') return NULL;
    if ((int)rd32(b + 18) != w || (int)rd32(b + 22) != h || rd16(b + 28) != 8) return NULL;
    po = rd32(b + 10);
    if (po > n || n - po < (uint32_t)(w * h)) return NULL;
    return b + po;
}

/* the mask's characters as palette entries; rows top-down at (x0, y0) */
static void draw(uint8_t *px, int w, int h, const char *const *rows, int nrows, int x0, int y0,
                 int bg, int outline, int fill, int shade)
{
    int x, y;
    for (y = 0; y < nrows; y++) {
        const char *r = rows[y];
        uint8_t *row = px + (size_t)(h - 1 - (y0 + y)) * (size_t)w;
        for (x = 0; r[x]; x++) {
            int c = r[x], v = c == 'o' ? outline : c == 'f' ? fill : c == 's' ? shade : c == ' ' ? bg : -1;
            if (v >= 0 && x0 + x < w) row[x0 + x] = (uint8_t)v;
        }
    }
}

static int ends_with(const char *s, const char *tail)
{
    size_t a = strlen(s), b = strlen(tail);
    return a >= b && !strcasecmp_portable(s + a - b, tail);
}

void press_start_patch(const char *path, uint8_t *mem, uint32_t size)
{
    uint32_t i;
    if (ends_with(path, "ARCHIVE.BIN")) {
        for (i = 0; i + 54 < size; i++) {
            uint8_t *px;
            if (mem[i] != 'B' || mem[i + 1] != 'M') continue;
            px = bmp8(mem + i, size - i, 224, 32);
            if (!px || fnv(px, 224u * 32u) != 0xBFB757DFu) continue;
            /* transparent 0, outline 195 (black), fill 188 (0,248,0), shade 52 */
            draw(px, 224, 32, s_adv_text, (int)(sizeof s_adv_text / sizeof s_adv_text[0]), 0, 0, 0, 195, 188, 52);
            rt_log("press start: the attract demo's text\n");
            break;
        }
    } else if (ends_with(path, "TITLE_A.BG")) {
        uint8_t *px = bmp8(mem, size, 640, 480);
        int x, y;
        if (!px || fnv(px, 640u * 480u) != 0x5BA7B7B4u) return;
        for (y = 447; y < 476; y++)                 /* the old text away: white (1) */
            for (x = 38; x < 290; x++) px[(size_t)(479 - y) * 640u + (size_t)x] = 1;
        /* outline 252, fill 79 (0,248,24), shade 140 */
        draw(px, 640, 480, s_title_text, (int)(sizeof s_title_text / sizeof s_title_text[0]), 41, 447, -1, 252, 79, 140);
        rt_log("press start: the title's text\n");
    }
}
