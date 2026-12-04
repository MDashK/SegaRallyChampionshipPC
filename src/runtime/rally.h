/* rally.h - the runtime's internal interface (not included by generated code).
 *
 * Shims for imports and COM methods use the lifted ABI: the guest's
 * arguments are on the guest stack above the return address the caller
 * pushed (ARG(0) at g_esp + 4), the result goes in g_eax, and the shim pops
 * what the callee would have: the return address plus, for stdcall, its
 * arguments (SHIM_RET).
 */
#ifndef RALLY_H
#define RALLY_H

#include <stdint.h>
#include <stddef.h>
#include "recomp_types.h"
#include "recomp_target.h"

/* ---- the lifted ABI ------------------------------------------------------ */
#define ARG(n)        MEM32(g_esp + 4u + 4u * (uint32_t)(n))
#define ARGP(T, n)    ((T)(uintptr_t)ARG(n))
#define SHIM_RET(n)   (g_esp += 4u + 4u * (uint32_t)(n))     /* stdcall, n args */
#define SHIM_RET_CDECL() (g_esp += 4u)

/* ---- logging ------------------------------------------------------------- */
void rt_log(const char *fmt, ...);
void rt_log_flush(void);   /* the Vita: write out what the log thread has not yet */
void rt_fatal(const char *fmt, ...);

/* ---- the image (image.c) ------------------------------------------------- */
int   image_load(const char *exe_path);
uint32_t image_entry(void);
int   rally_is_guest_code(uint32_t va);
const char *rally_import_name(uint32_t host_fn);

/* ---- guest execution (rt_core.c) ----------------------------------------- */
void  guest_init(void);
/* Run lifted code at va with nargs stdcall/cdecl arguments; returns eax.
 * Used for WinMain, window procedures and enumeration callbacks. */
uint32_t guest_call(uint32_t va, int nargs, const uint32_t *args);
/* a native rewrite of the game function at va (native.c), or NULL */
rally_fn_t rally_native(uint32_t va);
int rally_native_mode(void);    /* native.c: 0 native, 1 lifted (RALLY_NONATIVE), 2 compared (RALLY_NATIVE_CHECK) */

/* ---- imports (imports.c) ------------------------------------------------- */
typedef struct {
    const char *dll;      /* upper case, no extension: "KERNEL32" */
    const char *name;     /* "CreateFileA", or "#17" for an ordinal */
    rally_fn_t  fn;
} rally_shim_t;
/* The shim for an import, or a stub that stops the game naming it. */
rally_fn_t imports_lookup(const char *dll, const char *name);
/* Register a module's shims (one table per DLL, see imports_*.c). */
void imports_register(const rally_shim_t *tab, int n);
void imports_init(void);

/* ---- platform (plat_*.c) ------------------------------------------------- */
#include "plat.h"

#endif
