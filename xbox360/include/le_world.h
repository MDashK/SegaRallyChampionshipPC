/* le_world.h - force-included into every unit of the little-endian world
 * (xbox360/build.py; memory accesses byte-reversed by tools/leswap.py),
 * after src/runtime/rally_config.h.
 *
 * C library calls that write a multi-byte value through a pointer into the
 * caller's memory would store it native (big-endian). The runtime makes
 * none on the 360: strtol is called without an end pointer, sscanf only on
 * debug environment variables (getenv: none on the console).
 *
 * Files: the RXDK's stdio reads in small blocks (a minute of loading, late
 * music), so the runtime's stdio calls go to plain descriptors
 * (xbox360/le_stdio.c). stdio.h comes first, so its own declarations keep
 * their names. */
#ifndef LE_WORLD_H
#define LE_WORLD_H
#include <stdio.h>
#include <stdarg.h>

FILE *rally_fopen(const char *path, const char *mode);
size_t rally_fread(void *buf, size_t size, size_t n, FILE *f);
size_t rally_fwrite(const void *buf, size_t size, size_t n, FILE *f);
int rally_fseek(FILE *f, long off, int whence);
long rally_ftell(FILE *f);
int rally_fclose(FILE *f);
int rally_fflush(FILE *f);
int rally_setvbuf(FILE *f, char *buf, int mode, size_t size);
int rally_fprintf(FILE *f, const char *fmt, ...);
int rally_vfprintf(FILE *f, const char *fmt, va_list ap);

#ifndef LE_STDIO_IMPL
#define fopen rally_fopen
#define fread rally_fread
#define fwrite rally_fwrite
#define fseek rally_fseek
#define ftell rally_ftell
#define fclose rally_fclose
#define fflush rally_fflush
#define setvbuf rally_setvbuf
#define fprintf rally_fprintf
#define vfprintf rally_vfprintf
#endif
#endif
