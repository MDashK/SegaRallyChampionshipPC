/* imports_kernel32.c - KERNEL32 (and the file half of the old 16-bit API)
 * for the game, on the C library.
 *
 * Portable: no Windows calls, so the PS Vita build uses this same file.
 *   - memory: the Heap and Global functions on malloc, zero-filled (the game relies on it);
 *   - files: game paths (relative, or absolute "C:\..." ones the 2012 patch
 *     left in) are mapped into the data folder (vfs.c);
 *   - profile strings: RALLY.INI read and written by ini.c.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "rally.h"
#include "vfs.h"

static uint32_t s_lasterr;

#define SETERR(e) (s_lasterr = (e))
#define ERROR_FILE_NOT_FOUND 2
#define ERROR_INVALID_HANDLE 6
#define INVALID_HANDLE 0xFFFFFFFFu

/* ---- memory -------------------------------------------------------------- */
/* Each block carries its size in front, for HeapSize/HeapReAlloc. */
typedef struct { uint32_t size, magic; } blk_t;
#define BLK_MAGIC 0x4B4C4252u   /* "RBLK" */

uint32_t rt_alloc(uint32_t n)
{
    blk_t *b = (blk_t *)calloc(1, sizeof(blk_t) + (n ? n : 1));
    if (!b) {
        static unsigned told;
        if (told++ < 20) rt_log("alloc: %u bytes failed (from 0x%08X)\n", n, g_cur_func);
        return 0;
    }
    b->size = n;
    b->magic = BLK_MAGIC;
    if (n >= (1u << 20)) {   /* the big ones, for the log (the ending's credits: ~2 MB) */
        static unsigned told;
        if (told++ < 100) rt_log("alloc: %u KB (from 0x%08X)\n", n >> 10, g_cur_func);
    }
    return (uint32_t)(uintptr_t)(b + 1);
}

static blk_t *blk_of(uint32_t p)
{
    blk_t *b;
    if (!p) return NULL;
    b = (blk_t *)(uintptr_t)p - 1;
    return b->magic == BLK_MAGIC ? b : NULL;
}

void rt_free(uint32_t p)
{
    blk_t *b = blk_of(p);
    if (!b) { if (p) rt_log("free: 0x%08X is not a live block (from 0x%08X)\n", p, g_cur_func); return; }
    b->magic = 0;
    free(b);
}

uint32_t rt_realloc(uint32_t p, uint32_t n)
{
    blk_t *b = blk_of(p), *nb;
    uint32_t old;
    if (!p) return rt_alloc(n);
    if (!b) return 0;
    old = b->size;
    nb = (blk_t *)realloc(b, sizeof(blk_t) + (n ? n : 1));
    if (!nb) { rt_log("alloc: realloc to %u bytes failed (from 0x%08X)\n", n, g_cur_func); return 0; }
    if (n > old) memset((uint8_t *)(nb + 1) + old, 0, n - old);
    nb->size = n;
    return (uint32_t)(uintptr_t)(nb + 1);
}

uint32_t rt_msize(uint32_t p)
{
    blk_t *b = blk_of(p);
    return b ? b->size : 0xFFFFFFFFu;
}

#define HEAP_HANDLE 0x00050000u

static void k_HeapCreate(void)  { g_eax = HEAP_HANDLE; SHIM_RET(3); }
static void k_HeapAlloc(void)   { g_eax = rt_alloc(ARG(2)); SHIM_RET(3); }
static void k_HeapFree(void)    { rt_free(ARG(2)); g_eax = 1; SHIM_RET(3); }
static void k_HeapReAlloc(void) { g_eax = rt_realloc(ARG(2), ARG(3)); SHIM_RET(4); }
static void k_HeapSize(void)    { g_eax = rt_msize(ARG(2)); SHIM_RET(3); }
static void k_GlobalAlloc(void) { g_eax = rt_alloc(ARG(1)); SHIM_RET(2); }
/* The Daytona port found the game freeing sound data twice; rt_free ignores
 * a block that is not live, as Windows 95 quietly did. */
static void k_GlobalFree(void)  { rt_free(ARG(0)); g_eax = 0; SHIM_RET(1); }
static void k_GlobalLock(void)  { g_eax = ARG(0); SHIM_RET(1); }
/* 0 = no longer locked (the game reports anything else as an error) */
static void k_GlobalUnlock(void){ SETERR(0); g_eax = 0; SHIM_RET(1); }
static void k_GlobalHandle(void){ g_eax = ARG(0); SHIM_RET(1); }
static void k_IsBadPtr(void)    { g_eax = ARG(0) == 0; SHIM_RET(2); }
static void k_IsBadCodePtr(void){ g_eax = ARG(0) == 0; SHIM_RET(1); }

/* ---- process, environment, CRT start-up ---------------------------------- */
static char s_cmdline[] = "RALLYD3D.EXE";
static char s_env[] = "\0\0";
static uint16_t s_envw[2];

static void k_GetVersion(void)       { g_eax = 0xC0000004u; SHIM_RET(0); }   /* Windows 95 */
static void k_GetCommandLineA(void)  { g_eax = (uint32_t)(uintptr_t)s_cmdline; SHIM_RET(0); }
static void k_GetEnvStrings(void)    { g_eax = (uint32_t)(uintptr_t)s_env; SHIM_RET(0); }
static void k_GetEnvStringsW(void)   { g_eax = (uint32_t)(uintptr_t)s_envw; SHIM_RET(0); }
static void k_FreeEnvStrings(void)   { g_eax = 1; SHIM_RET(1); }
static void k_GetStartupInfoA(void)
{
    uint8_t *si = ARGP(uint8_t *, 0);
    memset(si, 0, 68);
    si[0] = 68;
    SHIM_RET(1);
}
static void k_GetStdHandle(void)     { g_eax = INVALID_HANDLE; SHIM_RET(1); }
static void k_SetStdHandle(void)     { g_eax = 1; SHIM_RET(2); }
static void k_GetFileType(void)      { g_eax = 0; SHIM_RET(1); }     /* FILE_TYPE_UNKNOWN */
static void k_SetHandleCount(void)   { g_eax = ARG(0); SHIM_RET(1); }
static void k_GetACP(void)           { g_eax = 1252; SHIM_RET(0); }
static void k_GetOEMCP(void)         { g_eax = 437; SHIM_RET(0); }
static void k_GetCPInfo(void)
{
    uint8_t *ci = ARGP(uint8_t *, 1);
    memset(ci, 0, 20);
    ci[0] = 1;                /* MaxCharSize */
    ci[4] = '?';              /* DefaultChar */
    g_eax = 1;
    SHIM_RET(2);
}
static void k_GetLastError(void)     { g_eax = s_lasterr; SHIM_RET(0); }
static void k_GetCurrentProcess(void){ g_eax = 0xFFFFFFFFu; SHIM_RET(0); }
static void k_ExitProcess(void)      { rt_log("ExitProcess(%u)\n", ARG(0)); rt_log_flush(); exit((int)ARG(0)); }
static void k_TerminateProcess(void) { rt_log("TerminateProcess(%u)\n", ARG(1)); rt_log_flush(); exit((int)ARG(1)); }
static void k_SetUnhandledExceptionFilter(void) { g_eax = 0; SHIM_RET(1); }
static void k_UnhandledExceptionFilter(void)    { g_eax = 1; SHIM_RET(1); }   /* EXECUTE_HANDLER */
static void k_RaiseException(void)
{
    rt_fatal("RaiseException(0x%08X)", ARG(0));
}
static void k_RtlUnwind(void)
{
    /* The CRT's __global_unwind2 calls this to pop SEH frames up to a target
     * frame (ARG 0). The lifted code keeps the chain at fs:[0]: pop to it. */
    uint32_t target = ARG(0);
    if (target) MEM32(g_fs_base) = target;
    SHIM_RET(4);
}
static void k_OutputDebugStringA(void)
{
    const char *s = ARGP(const char *, 0);
    size_t n = s ? strlen(s) : 0;
    rt_log("[ods] %s%s", s ? s : "", (n && s[n - 1] == '\n') ? "" : "\n");
    SHIM_RET(1);
}

/* ---- modules ------------------------------------------------------------- */
#define GAME_HMODULE RALLY_IMAGE_BASE   /* the guest's hInstance: its image VA */

static void k_GetModuleHandleA(void)
{
    const char *n = ARGP(const char *, 0);
    g_eax = (!n) ? IMG(RALLY_IMAGE_BASE) : vfs_module_handle(n);
    SHIM_RET(1);
}
static void k_GetModuleFileNameA(void)
{
    char *out = ARGP(char *, 1);
    uint32_t size = ARG(2);
    char path[600];
    snprintf(path, sizeof path, "%sRALLYD3D.EXE", plat_data_dir());
    if (size) {
        strncpy(out, path, size - 1);
        out[size - 1] = 0;
    }
    g_eax = (uint32_t)strlen(out);
    SHIM_RET(3);
}
static void k_LoadLibraryA(void)
{
    g_eax = vfs_load_library(ARGP(const char *, 0));
    SHIM_RET(1);
}
static void k_FreeLibrary(void)    { g_eax = 1; SHIM_RET(1); }
static void k_GetProcAddress(void)
{
    g_eax = vfs_get_proc(ARG(0), ARG(1));
    SHIM_RET(2);
}

/* ---- strings ------------------------------------------------------------- */
static void k_lstrcpyA(void) { g_eax = (uint32_t)(uintptr_t)strcpy(ARGP(char *, 0), ARGP(const char *, 1)); SHIM_RET(2); }
static void k_lstrcatA(void) { g_eax = (uint32_t)(uintptr_t)strcat(ARGP(char *, 0), ARGP(const char *, 1)); SHIM_RET(2); }
static void k_lstrlenA(void) { const char *s = ARGP(const char *, 0); g_eax = s ? (uint32_t)strlen(s) : 0; SHIM_RET(1); }
static int sgn(int r) { return r < 0 ? -1 : r > 0; }
static void k_lstrcmpA(void) { g_eax = (uint32_t)sgn(strcmp(ARGP(const char *, 0), ARGP(const char *, 1))); SHIM_RET(2); }
static void k_lstrcmpiA(void)
{
    const unsigned char *a = ARGP(const unsigned char *, 0), *b = ARGP(const unsigned char *, 1);
    int r = 0;
    while (!(r = tolower(*a) - tolower(*b)) && *a) { a++; b++; }
    g_eax = (uint32_t)sgn(r);
    SHIM_RET(2);
}
static void k_MultiByteToWideChar(void)
{
    const uint8_t *s = ARGP(const uint8_t *, 2);
    int n = (int)ARG(3), dn = (int)ARG(5), i;
    uint16_t *d = ARGP(uint16_t *, 4);
    if (n < 0) n = (int)strlen((const char *)s) + 1;
    if (dn == 0) { g_eax = (uint32_t)n; SHIM_RET(6); return; }
    for (i = 0; i < n && i < dn; i++) d[i] = s[i];
    g_eax = (uint32_t)i;
    SHIM_RET(6);
}
static void k_WideCharToMultiByte(void)
{
    const uint16_t *s = ARGP(const uint16_t *, 2);
    int n = (int)ARG(3), dn = (int)ARG(5), i;
    uint8_t *d = ARGP(uint8_t *, 4);
    if (n < 0) { n = 0; while (s[n]) n++; n++; }
    if (dn == 0) { g_eax = (uint32_t)n; SHIM_RET(8); return; }
    for (i = 0; i < n && i < dn; i++) d[i] = s[i] < 256 ? (uint8_t)s[i] : '?';
    g_eax = (uint32_t)i;
    SHIM_RET(8);
}
/* C1_* character types for the Latin-1 range */
static uint16_t ctype1(unsigned c)
{
    uint16_t t = 0;
    if (c < 128) {
        if (isupper(c)) t |= 0x001;
        if (islower(c)) t |= 0x002;
        if (isdigit(c)) t |= 0x004;
        if (isspace(c)) t |= 0x008;
        if (ispunct(c)) t |= 0x010;
        if (iscntrl(c)) t |= 0x020;
        if (c == ' ' || c == '\t') t |= 0x040;
        if (isxdigit(c)) t |= 0x080;
        if (isalpha(c)) t |= 0x100;
    }
    return t;
}
static void k_GetStringTypeA(void)   /* (lcid, type, src, n, out) */
{
    const uint8_t *s = ARGP(const uint8_t *, 2);
    int n = (int)ARG(3), i;
    uint16_t *o = ARGP(uint16_t *, 4);
    if (n < 0) n = (int)strlen((const char *)s) + 1;
    for (i = 0; i < n; i++) o[i] = ctype1(s[i]);
    g_eax = 1;
    SHIM_RET(5);
}
static void k_GetStringTypeW(void)   /* (type, src, n, out) */
{
    const uint16_t *s = ARGP(const uint16_t *, 1);
    int n = (int)ARG(2), i;
    uint16_t *o = ARGP(uint16_t *, 3);
    if (n < 0) { n = 0; while (s[n]) n++; n++; }
    for (i = 0; i < n; i++) o[i] = ctype1(s[i]);
    g_eax = 1;
    SHIM_RET(4);
}
static void k_LCMapStringA(void)     /* (lcid, flags, src, n, dst, dn) */
{
    uint32_t fl = ARG(1);
    const uint8_t *s = ARGP(const uint8_t *, 2);
    int n = (int)ARG(3), dn = (int)ARG(5), i;
    uint8_t *d = ARGP(uint8_t *, 4);
    if (n < 0) n = (int)strlen((const char *)s) + 1;
    if (dn == 0) { g_eax = (uint32_t)n; SHIM_RET(6); return; }
    for (i = 0; i < n && i < dn; i++)
        d[i] = (fl & 0x100) ? (uint8_t)tolower(s[i]) : (fl & 0x200) ? (uint8_t)toupper(s[i]) : s[i];
    g_eax = (uint32_t)i;
    SHIM_RET(6);
}
static void k_LCMapStringW(void)
{
    uint32_t fl = ARG(1);
    const uint16_t *s = ARGP(const uint16_t *, 2);
    int n = (int)ARG(3), dn = (int)ARG(5), i;
    uint16_t *d = ARGP(uint16_t *, 4);
    if (n < 0) { n = 0; while (s[n]) n++; n++; }
    if (dn == 0) { g_eax = (uint32_t)n; SHIM_RET(6); return; }
    for (i = 0; i < n && i < dn; i++) {
        uint16_t c = s[i];
        if (c < 128) c = (fl & 0x100) ? (uint16_t)tolower(c) : (fl & 0x200) ? (uint16_t)toupper(c) : c;
        d[i] = c;
    }
    g_eax = (uint32_t)i;
    SHIM_RET(6);
}

/* ---- files --------------------------------------------------------------- */
static void k_CreateFileA(void)     /* (name, access, share, sa, disp, flags, tmpl) */
{
    const char *name = ARGP(const char *, 0);
    uint32_t access = ARG(1), disp = ARG(4);
    uint32_t h = vfs_open(name, access, disp);
    if (h == INVALID_HANDLE) SETERR(ERROR_FILE_NOT_FOUND);
    g_eax = h;
    SHIM_RET(7);
}
static void k_ReadFile(void)        /* (h, buf, n, got, ov) */
{
    int32_t r = vfs_read(ARG(0), ARGP(void *, 1), ARG(2));
    if (ARG(3)) MEM32(ARG(3)) = r < 0 ? 0 : (uint32_t)r;
    g_eax = r >= 0;
    if (r < 0) SETERR(ERROR_INVALID_HANDLE);
    SHIM_RET(5);
}
static void k_WriteFile(void)
{
    int32_t r = vfs_write(ARG(0), ARGP(const void *, 1), ARG(2));
    if (ARG(3)) MEM32(ARG(3)) = r < 0 ? 0 : (uint32_t)r;
    g_eax = r >= 0;
    SHIM_RET(5);
}
static void k_SetFilePointer(void)  /* (h, dist, hi, method) */
{
    g_eax = vfs_seek(ARG(0), (int32_t)ARG(1), (int)ARG(3));
    if (ARG(2)) MEM32(ARG(2)) = 0;
    SHIM_RET(4);
}
static void k_GetFileSize(void)
{
    g_eax = vfs_size(ARG(0));
    if (ARG(1)) MEM32(ARG(1)) = 0;
    SHIM_RET(2);
}
static void k_CloseHandle(void)     { g_eax = vfs_close(ARG(0)) == 0; SHIM_RET(1); }
static void k_FlushFileBuffers(void){ g_eax = 1; SHIM_RET(1); }
static void k_SetEndOfFile(void)    { g_eax = vfs_truncate(ARG(0)) == 0; SHIM_RET(1); }
static void k_GetLogicalDrives(void){ g_eax = (1u << 2) | (1u << ('Q' - 'A')); SHIM_RET(0); }
static void k_GetDriveTypeA(void)
{
    const char *r = ARGP(const char *, 0);
    /* the 2012 patch removed the CD check; report Q: as a CD-ROM anyway */
    g_eax = (r && toupper((unsigned char)r[0]) == 'Q') ? 5 : 3;   /* DRIVE_CDROM : DRIVE_FIXED */
    SHIM_RET(1);
}

/* 16-bit file API: _lopen(name, mode), _lread(h, buf, n), ... (stdcall) */
static void k__lopen(void)
{
    uint32_t mode = ARG(1) & 3;
    uint32_t h = vfs_open(ARGP(const char *, 0), mode == 0 ? 0x80000000u : 0xC0000000u, 3);
    g_eax = h == INVALID_HANDLE ? 0xFFFFFFFFu : h;
    SHIM_RET(2);
}
static void k__lclose(void)  { g_eax = vfs_close(ARG(0)) == 0 ? 0 : 0xFFFFFFFFu; SHIM_RET(1); }
static void k__lread(void)   { int32_t r = vfs_read(ARG(0), ARGP(void *, 1), ARG(2)); g_eax = (uint32_t)r; SHIM_RET(3); }
static void k__lwrite(void)  { int32_t r = vfs_write(ARG(0), ARGP(const void *, 1), ARG(2)); g_eax = (uint32_t)r; SHIM_RET(3); }
static void k__llseek(void)  { g_eax = vfs_seek(ARG(0), (int32_t)ARG(1), (int)ARG(2)); SHIM_RET(3); }

/* OpenFile(name, OFSTRUCT *, style): OF_EXIST 0x4000, OF_CREATE 0x1000,
 * OF_READWRITE 2, OF_WRITE 1. Returns a handle or HFILE_ERROR. */
static void k_OpenFile(void)
{
    const char *name = ARGP(const char *, 0);
    uint8_t *of = ARGP(uint8_t *, 1);
    uint32_t style = ARG(2), h;
    uint32_t access = (style & 3) ? 0xC0000000u : 0x80000000u;
    uint32_t disp = (style & 0x1000) ? 2 : 3;             /* CREATE_ALWAYS : OPEN_EXISTING */
    h = vfs_open(name, access, disp);
    if (of) {
        memset(of, 0, 136);
        of[0] = 136;
        strncpy((char *)of + 8, name, 127);
        if (h == INVALID_HANDLE) MEM16((uint32_t)(uintptr_t)(of + 2)) = ERROR_FILE_NOT_FOUND;
    }
    if (h != INVALID_HANDLE && (style & 0x4000)) { vfs_close(h); h = 1; }
    g_eax = h;
    SHIM_RET(3);
}

/* ---- profile strings (RALLY.INI) ----------------------------------------- */
static void k_GetPrivateProfileStringA(void)  /* (sec, key, def, out, size, file) */
{
    g_eax = ini_get_string(ARGP(const char *, 0), ARGP(const char *, 1), ARGP(const char *, 2),
                           ARGP(char *, 3), ARG(4), ARGP(const char *, 5));
    SHIM_RET(6);
}
static void k_GetPrivateProfileIntA(void)     /* (sec, key, def, file) */
{
    g_eax = (uint32_t)ini_get_int(ARGP(const char *, 0), ARGP(const char *, 1), (int)ARG(2),
                                  ARGP(const char *, 3));
    SHIM_RET(4);
}
static void k_WritePrivateProfileStringA(void)/* (sec, key, value, file) */
{
    g_eax = (uint32_t)ini_put_string(ARGP(const char *, 0), ARGP(const char *, 1),
                                     ARGP(const char *, 2), ARGP(const char *, 3));
    SHIM_RET(4);
}

static const rally_shim_t s_tab[] = {
#define S(name, fn) { "KERNEL32", name, fn }
    S("HeapCreate", k_HeapCreate), S("HeapAlloc", k_HeapAlloc), S("HeapFree", k_HeapFree),
    S("HeapReAlloc", k_HeapReAlloc), S("HeapSize", k_HeapSize),
    S("GlobalAlloc", k_GlobalAlloc), S("GlobalFree", k_GlobalFree), S("GlobalLock", k_GlobalLock),
    S("GlobalUnlock", k_GlobalUnlock), S("GlobalHandle", k_GlobalHandle),
    S("IsBadReadPtr", k_IsBadPtr), S("IsBadWritePtr", k_IsBadPtr), S("IsBadCodePtr", k_IsBadCodePtr),
    S("GetVersion", k_GetVersion), S("GetCommandLineA", k_GetCommandLineA),
    S("GetEnvironmentStrings", k_GetEnvStrings), S("GetEnvironmentStringsW", k_GetEnvStringsW),
    S("FreeEnvironmentStringsA", k_FreeEnvStrings), S("FreeEnvironmentStringsW", k_FreeEnvStrings),
    S("GetStartupInfoA", k_GetStartupInfoA), S("GetStdHandle", k_GetStdHandle),
    S("SetStdHandle", k_SetStdHandle), S("GetFileType", k_GetFileType),
    S("SetHandleCount", k_SetHandleCount), S("GetACP", k_GetACP), S("GetOEMCP", k_GetOEMCP),
    S("GetCPInfo", k_GetCPInfo), S("GetLastError", k_GetLastError),
    S("GetCurrentProcess", k_GetCurrentProcess), S("ExitProcess", k_ExitProcess),
    S("TerminateProcess", k_TerminateProcess),
    S("SetUnhandledExceptionFilter", k_SetUnhandledExceptionFilter),
    S("UnhandledExceptionFilter", k_UnhandledExceptionFilter),
    S("RaiseException", k_RaiseException), S("RtlUnwind", k_RtlUnwind),
    S("OutputDebugStringA", k_OutputDebugStringA),
    S("GetModuleHandleA", k_GetModuleHandleA), S("GetModuleFileNameA", k_GetModuleFileNameA),
    S("LoadLibraryA", k_LoadLibraryA), S("FreeLibrary", k_FreeLibrary),
    S("GetProcAddress", k_GetProcAddress),
    S("lstrcpyA", k_lstrcpyA), S("lstrcatA", k_lstrcatA), S("lstrlenA", k_lstrlenA),
    S("lstrcmpA", k_lstrcmpA), S("lstrcmpiA", k_lstrcmpiA),
    S("MultiByteToWideChar", k_MultiByteToWideChar), S("WideCharToMultiByte", k_WideCharToMultiByte),
    S("GetStringTypeA", k_GetStringTypeA), S("GetStringTypeW", k_GetStringTypeW),
    S("LCMapStringA", k_LCMapStringA), S("LCMapStringW", k_LCMapStringW),
    S("CreateFileA", k_CreateFileA), S("ReadFile", k_ReadFile), S("WriteFile", k_WriteFile),
    S("SetFilePointer", k_SetFilePointer), S("GetFileSize", k_GetFileSize),
    S("CloseHandle", k_CloseHandle), S("FlushFileBuffers", k_FlushFileBuffers),
    S("SetEndOfFile", k_SetEndOfFile), S("GetLogicalDrives", k_GetLogicalDrives),
    S("GetDriveTypeA", k_GetDriveTypeA), S("OpenFile", k_OpenFile),
    S("_lopen", k__lopen), S("_lclose", k__lclose), S("_lread", k__lread),
    S("_lwrite", k__lwrite), S("_llseek", k__llseek),
    S("GetPrivateProfileStringA", k_GetPrivateProfileStringA),
    S("GetPrivateProfileIntA", k_GetPrivateProfileIntA),
    S("WritePrivateProfileStringA", k_WritePrivateProfileStringA),
#undef S
};

void imports_kernel32_init(void)
{
    imports_register(s_tab, (int)(sizeof s_tab / sizeof s_tab[0]));
}
