/* imports.c - binding the exe's imports to host shims.
 *
 * Each module's shims live in their own file (imports_kernel32.c, ...) and
 * register a table at start-up. An import with no shim gets a stub that
 * stops the game and names the import, so the next one to write is obvious.
 */
#include <stdio.h>
#include <string.h>
#include "rally.h"

#define MAX_SHIMS 512
static rally_shim_t s_shims[MAX_SHIMS];
static int s_nshims;

void imports_register(const rally_shim_t *tab, int n)
{
    int i;
    for (i = 0; i < n && s_nshims < MAX_SHIMS; i++)
        s_shims[s_nshims++] = tab[i];
}

/* ---- named stubs for every import (import_list.h) ------------------------ */
static void unimplemented(const char *what)
{
    rt_fatal("import not implemented yet: %s (called from 0x%08X)", what, g_cur_func);
}

#define X(dll, ident, key) static void stub_##dll##_##ident(void) { unimplemented(#dll "!" key); }
#include "import_list.h"
#undef X

static const rally_shim_t s_stubs[] = {
#define X(dll, ident, key) { #dll, key, stub_##dll##_##ident },
#include "import_list.h"
#undef X
};

rally_fn_t imports_lookup(const char *dll, const char *name)
{
    int i;
    for (i = 0; i < s_nshims; i++)
        if (!strcmp(s_shims[i].dll, dll) && !strcmp(s_shims[i].name, name))
            return s_shims[i].fn;
    for (i = 0; i < (int)(sizeof s_stubs / sizeof s_stubs[0]); i++)
        if (!strcmp(s_stubs[i].dll, dll) && !strcmp(s_stubs[i].name, name))
            return s_stubs[i].fn;
    rt_log("imports: %s!%s is not in import_list.h\n", dll, name);
    return NULL;
}

const char *rally_import_name(uint32_t host_fn)
{
    static char buf[96];
    int i;
    for (i = 0; i < s_nshims; i++)
        if ((uint32_t)(uintptr_t)s_shims[i].fn == host_fn) {
            snprintf(buf, sizeof buf, "%s!%s", s_shims[i].dll, s_shims[i].name);
            return buf;
        }
    return NULL;
}

/* Every module's registration function (one per imports_*.c). */
void imports_kernel32_init(void);
void imports_user32_init(void);
void imports_gdi32_init(void);
void imports_misc_init(void);
void imports_winmm_init(void);
void imports_ddraw_init(void);
void imports_dsound_init(void);

void imports_init(void)
{
    imports_kernel32_init();
    imports_user32_init();
    imports_gdi32_init();
    imports_misc_init();
    imports_winmm_init();
    imports_ddraw_init();
    imports_dsound_init();
}
