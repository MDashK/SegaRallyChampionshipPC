/* vfs.h - the game's files, profile strings and loadable modules. */
#ifndef VFS_H
#define VFS_H
#include <stdint.h>

/* Map a game path (relative, or absolute "X:\...\FILE") to a host path in
 * the data folder. Returns 1 if the file exists there. */
int  vfs_map(const char *game_path, char *out, int outsz);

/* CreateFileA-style: access GENERIC_READ 0x80000000 / GENERIC_WRITE 0x40000000,
 * disposition CREATE_NEW 1, CREATE_ALWAYS 2, OPEN_EXISTING 3, OPEN_ALWAYS 4,
 * TRUNCATE_EXISTING 5. Returns a handle, 0xFFFFFFFF on failure. */
uint32_t vfs_open(const char *game_path, uint32_t access, uint32_t disposition);
int32_t  vfs_read(uint32_t h, void *buf, uint32_t n);
int32_t  vfs_write(uint32_t h, const void *buf, uint32_t n);
uint32_t vfs_seek(uint32_t h, int32_t off, int whence);   /* returns new position */
uint32_t vfs_size(uint32_t h);
int      vfs_close(uint32_t h);
int      vfs_truncate(uint32_t h);
int      vfs_is_file(uint32_t h);

/* Profile strings: the file name is mapped like any game file. */
uint32_t ini_get_string(const char *sec, const char *key, const char *def,
                        char *out, uint32_t size, const char *file);
int      ini_get_int(const char *sec, const char *key, int def, const char *file);
int      ini_put_string(const char *sec, const char *key, const char *val, const char *file);
void     vfs_cache_drop(const char *host_path);   /* a file written: forget its kept contents */

/* Modules: the game's own DLLs and system ones it loads by name. */
uint32_t vfs_module_handle(const char *name);
uint32_t vfs_load_library(const char *name);
uint32_t vfs_get_proc(uint32_t module, uint32_t name_or_ordinal);

/* Memory blocks (imports_kernel32.c), zero-filled. */
uint32_t rt_alloc(uint32_t n);
void     rt_free(uint32_t p);
uint32_t rt_realloc(uint32_t p, uint32_t n);
uint32_t rt_msize(uint32_t p);

/* case-insensitive compares (ASCII) */
#include <stddef.h>
int strncasecmp_portable(const char *a, const char *b, size_t n);
int strcasecmp_portable(const char *a, const char *b);
/* press_start.c: a file just read whole - "Press Start Button" drawn into the pictures that say "Press Enter key" */
void press_start_patch(const char *host_path, uint8_t *mem, uint32_t size);
void port_file_opened(const char *game_path);   /* port.c */

#endif
