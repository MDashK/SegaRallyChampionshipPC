/* win.h - the portable window manager's interface to the other shims. */
#ifndef WIN_H
#define WIN_H
#include <stdint.h>
#include "res.h"
#include "vfs.h"

/* guest-visible handle ranges */
#define HWND_BASE   0x00010000u   /* + 0x10 * index */
#define HMENU_BASE  0x00020000u
#define HDC_BASE    0x00030000u
#define HGDI_BASE   0x00040000u
#define HACCEL_BASE 0x00060000u
#define HICON_APP   0x00070001u
#define HCURSOR_ARROW 0x00070002u

/* messages */
#define WM_CREATE        0x0001
#define WM_DESTROY       0x0002
#define WM_MOVE          0x0003
#define WM_SIZE          0x0005
#define WM_ACTIVATE      0x0006
#define WM_SETFOCUS      0x0007
#define WM_KILLFOCUS     0x0008
#define WM_SETTEXT       0x000C
#define WM_GETTEXT       0x000D
#define WM_PAINT         0x000F
#define WM_CLOSE         0x0010
#define WM_QUIT          0x0012
#define WM_ERASEBKGND    0x0014
#define WM_SHOWWINDOW    0x0018
#define WM_ACTIVATEAPP   0x001C
#define WM_SETCURSOR     0x0020
#define WM_NCCREATE      0x0081
#define WM_NCDESTROY     0x0082
#define WM_KEYDOWN       0x0100
#define WM_KEYUP         0x0101
#define WM_CHAR          0x0102
#define WM_SYSKEYDOWN    0x0104
#define WM_SYSKEYUP      0x0105
#define WM_INITDIALOG    0x0110
#define WM_COMMAND       0x0111
#define WM_SYSCOMMAND    0x0112
#define WM_TIMER         0x0113
#define WM_INITMENU      0x0116

uint32_t win_main(void);                         /* the game's top-level window, or 0 */
void     win_post(uint32_t hwnd, uint32_t msg, uint32_t wp, uint32_t lp);
uint32_t win_send(uint32_t hwnd, uint32_t msg, uint32_t wp, uint32_t lp);
void     win_screen_size(int *w, int *h);        /* the game's display mode */
void     win_set_screen_size(int w, int h);      /* DirectDraw SetDisplayMode */

/* imports_user32.c */
uint32_t user_load_menu(const res_module_t *mod, uint32_t name);
/* imports_localize.c */
uint32_t localize_hmodule(void);

/* guestfmt.c */
int guest_format(char *out, int n, const char *fmt, uint32_t ap);

/* imports_gdi32.c: device contexts on DirectDraw surfaces */
struct DDSurf;
uint32_t gdi_dc_for_surface(struct DDSurf *s);
int      gdi_dc_release(uint32_t hdc);       /* returns 1 if it drew on its surface */
uint32_t gdi_brush_color(uint32_t hbr);
int      gdi_fill(uint32_t hdc, int x0, int y0, int x1, int y1, uint32_t colorref);

#endif
