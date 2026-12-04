/* res.h - Win32 resources (menus, strings, dialogs, accelerators) read from
 * the exe's image and from LOCALIZE.DLL, which the game ships with its
 * localized menus, dialogs and strings. */
#ifndef RES_H
#define RES_H
#include <stdint.h>

/* resource types */
#define RT_CURSOR_   1
#define RT_BITMAP_   2
#define RT_ICON_     3
#define RT_MENU_     4
#define RT_DIALOG_   5
#define RT_STRING_   6
#define RT_ACCEL_    9
#define RT_GROUPICON_ 14

/* A module mapped as the loader would (sections at their RVAs). */
typedef struct {
    const uint8_t *image;
    uint32_t size;
} res_module_t;

/* The exe (g_image) and LOCALIZE.DLL (loaded from the game folder). */
const res_module_t *res_exe(void);
const res_module_t *res_localize(void);

/* Find a resource. name: an id (<= 0xFFFF) or a host pointer to an ANSI
 * name ("#123" is an id too). Returns the data and its size, or NULL. */
const uint8_t *res_find(const res_module_t *m, uint32_t type, uint32_t name, uint32_t *size);

/* A string from the string table (UTF-16 to Latin-1). Returns its length,
 * copying at most n-1 characters and a terminator (n > 0). */
int res_load_string(const res_module_t *m, uint32_t id, char *out, int n);

#endif
