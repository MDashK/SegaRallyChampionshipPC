/* ui_font.c - a small 5x7 bitmap font for the port's menu (upper case,
 * digits, punctuation), drawn scaled with a dark shadow. Written for this
 * project: no game asset holds a full alphabet that is always loaded. */
#include <string.h>
#include "rally.h"
#include "render.h"

typedef struct { char c; uint8_t rows[7]; } glyph_t;

#define R(a, b, c, d, e, f, g) { 0x##a, 0x##b, 0x##c, 0x##d, 0x##e, 0x##f, 0x##g }
/* each row: 5 bits, bit 4 = leftmost pixel (written in hex) */
static const glyph_t s_glyphs[] = {
    { 'A', R(0E, 11, 11, 1F, 11, 11, 11) }, { 'B', R(1E, 11, 11, 1E, 11, 11, 1E) },
    { 'C', R(0E, 11, 10, 10, 10, 11, 0E) }, { 'D', R(1C, 12, 11, 11, 11, 12, 1C) },
    { 'E', R(1F, 10, 10, 1E, 10, 10, 1F) }, { 'F', R(1F, 10, 10, 1E, 10, 10, 10) },
    { 'G', R(0E, 11, 10, 17, 11, 11, 0F) }, { 'H', R(11, 11, 11, 1F, 11, 11, 11) },
    { 'I', R(0E, 04, 04, 04, 04, 04, 0E) }, { 'J', R(07, 02, 02, 02, 02, 12, 0C) },
    { 'K', R(11, 12, 14, 18, 14, 12, 11) }, { 'L', R(10, 10, 10, 10, 10, 10, 1F) },
    { 'M', R(11, 1B, 15, 15, 11, 11, 11) }, { 'N', R(11, 11, 19, 15, 13, 11, 11) },
    { 'O', R(0E, 11, 11, 11, 11, 11, 0E) }, { 'P', R(1E, 11, 11, 1E, 10, 10, 10) },
    { 'Q', R(0E, 11, 11, 11, 15, 12, 0D) }, { 'R', R(1E, 11, 11, 1E, 14, 12, 11) },
    { 'S', R(0F, 10, 10, 0E, 01, 01, 1E) }, { 'T', R(1F, 04, 04, 04, 04, 04, 04) },
    { 'U', R(11, 11, 11, 11, 11, 11, 0E) }, { 'V', R(11, 11, 11, 11, 11, 0A, 04) },
    { 'W', R(11, 11, 11, 15, 15, 15, 0A) }, { 'X', R(11, 11, 0A, 04, 0A, 11, 11) },
    { 'Y', R(11, 11, 11, 0A, 04, 04, 04) }, { 'Z', R(1F, 01, 02, 04, 08, 10, 1F) },
    { '0', R(0E, 11, 13, 15, 19, 11, 0E) }, { '1', R(04, 0C, 04, 04, 04, 04, 0E) },
    { '2', R(0E, 11, 01, 02, 04, 08, 1F) }, { '3', R(1F, 02, 04, 02, 01, 11, 0E) },
    { '4', R(02, 06, 0A, 12, 1F, 02, 02) }, { '5', R(1F, 10, 1E, 01, 01, 11, 0E) },
    { '6', R(06, 08, 10, 1E, 11, 11, 0E) }, { '7', R(1F, 01, 02, 04, 08, 08, 08) },
    { '8', R(0E, 11, 11, 0E, 11, 11, 0E) }, { '9', R(0E, 11, 11, 0F, 01, 02, 0C) },
    { '.', R(00, 00, 00, 00, 00, 0C, 0C) }, { ':', R(00, 0C, 0C, 00, 0C, 0C, 00) },
    { '-', R(00, 00, 00, 1F, 00, 00, 00) }, { '/', R(00, 01, 02, 04, 08, 10, 00) },
    { '<', R(02, 04, 08, 10, 08, 04, 02) }, { '>', R(08, 04, 02, 01, 02, 04, 08) },
    { '%', R(18, 19, 02, 04, 08, 13, 03) }, { '!', R(04, 04, 04, 04, 04, 00, 04) },
    { '?', R(0E, 11, 01, 02, 04, 00, 04) }, { '\'', R(04, 04, 08, 00, 00, 00, 00) },
    { '(', R(02, 04, 08, 08, 08, 04, 02) }, { ')', R(08, 04, 02, 02, 02, 04, 08) },
    { ',', R(00, 00, 00, 00, 0C, 04, 08) }, { '+', R(00, 04, 04, 1F, 04, 04, 00) },
};
#undef R

#define CELL_W 6
#define CELL_H 8
#define TEX_W (16 * CELL_W)
#define TEX_H (8 * CELL_H)
static uint32_t s_tex;
static int s_have[128];

static void font_build(void)
{
    static uint32_t px[TEX_W * TEX_H];
    size_t i;
    int r, b;
    memset(px, 0, sizeof px);
    for (i = 0; i < sizeof s_glyphs / sizeof s_glyphs[0]; i++) {
        int c = (unsigned char)s_glyphs[i].c, cx = (c % 16) * CELL_W, cy = (c / 16) * CELL_H;
        s_have[c] = 1;
        for (r = 0; r < 7; r++)
            for (b = 0; b < 5; b++)
                if (s_glyphs[i].rows[r] & (0x10 >> b)) px[(cy + r) * TEX_W + cx + b] = 0xFFFFFFFFu;
    }
    s_tex = rnd_tex_new();
    rnd_tex_upload(s_tex, TEX_W, TEX_H, px);
}

/* advance of one character at a scale */
float ui_char_w(float scale) { return CELL_W * scale; }

float ui_text_width(const char *s, float scale) { return (float)strlen(s) * CELL_W * scale - scale; }

static void glyph(int c, float x, float y, float scale, uint32_t argb)
{
    float u0 = (float)((c % 16) * CELL_W) / TEX_W, v0 = (float)((c / 16) * CELL_H) / TEX_H;
    float u1 = u0 + 5.0f / TEX_W, v1 = v0 + 7.0f / TEX_H;
    rnd_ui_quad(s_tex, u0, v0, u1, v1, x, y, x + 5 * scale, y + 7 * scale, argb);
}

/* draw a string; lower case shows as upper case; returns the end x */
float ui_text(float x, float y, const char *s, float scale, uint32_t argb)
{
    float sh = scale * 0.6f;
    if (!s_tex) font_build();
    rnd_ui_quad(s_tex, 0, 0, 0, 0, 0, 0, 0, 0, 0);   /* bind once (nearest filtering below) */
    for (; *s; s++, x += CELL_W * scale) {
        int c = (unsigned char)*s;
        if (c >= 'a' && c <= 'z') c -= 32;
        if (c >= 128 || !s_have[c]) continue;
        glyph(c, x + sh, y + sh, scale, argb & 0xC0000000u);   /* shadow */
        glyph(c, x, y, scale, argb);
    }
    return x;
}
