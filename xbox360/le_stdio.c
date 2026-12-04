/* le_stdio.c - files on the Xbox 360 as plain descriptors (little-endian
 * world; xbox360/include/le_world.h renames the runtime's stdio calls to
 * these).
 *
 * The RXDK C library's stdio goes to the kernel in small blocks: the game
 * folder took a minute to load on the console and the music (a few MB of
 * MP3, read whole) started late. Here each read and write is one kernel
 * call of the size asked for, as the Daytona USA port does (runtime/host.c).
 * A FILE * handed out is one of these handles, never a C library FILE. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <fcntl.h>
#include <unistd.h>

typedef struct { int fd, wr; } rfile;

FILE *rally_fopen(const char *path, const char *mode)
{
    int fl = O_RDONLY, fd, wr;
    rfile *h;
    if (strchr(mode, 'w')) fl = O_WRONLY | O_CREAT | O_TRUNC;
    else if (strchr(mode, 'a')) fl = O_WRONLY | O_CREAT | O_APPEND;
    if (strchr(mode, '+')) fl = (fl & ~(O_RDONLY | O_WRONLY)) | O_RDWR;
    wr = fl != O_RDONLY;
#ifdef O_BINARY
    fl |= O_BINARY;
#endif
    fd = open(path, fl, 0666);
    if (fd < 0) return NULL;
    h = (rfile *)malloc(sizeof *h);
    if (!h) { close(fd); return NULL; }
    h->fd = fd;
    h->wr = wr;
    return (FILE *)h;
}

size_t rally_fread(void *buf, size_t size, size_t n, FILE *f)
{
    size_t want = size * n, done = 0;
    if (!size) return 0;
    while (done < want) {
        int r = (int)read(((rfile *)f)->fd, (char *)buf + done, want - done);
        if (r <= 0) break;
        done += (size_t)r;
    }
    return done / size;
}

size_t rally_fwrite(const void *buf, size_t size, size_t n, FILE *f)
{
    size_t want = size * n, done = 0;
    if (!size) return 0;
    while (done < want) {
        int r = (int)write(((rfile *)f)->fd, (const char *)buf + done, want - done);
        if (r <= 0) break;
        done += (size_t)r;
    }
    return done / size;
}

int rally_fseek(FILE *f, long off, int whence) { return lseek(((rfile *)f)->fd, off, whence) < 0 ? -1 : 0; }
long rally_ftell(FILE *f) { return (long)lseek(((rfile *)f)->fd, 0, SEEK_CUR); }
int rally_fclose(FILE *f)
{
    int r;
    if (!f) return -1;
    r = close(((rfile *)f)->fd);
    free(f);
    return r;
}
/* nothing is buffered here, but the console's file system keeps writes in
 * its cache until the file is closed: a log cut off at the last flush when
 * the console was turned off (console test 4). fflush commits them. */
int rally_fflush(FILE *f)
{
    rfile *h = (rfile *)f;
    if (!h || f == stdout || f == stderr || !h->wr) return 0;
    return fsync(h->fd);
}
int rally_setvbuf(FILE *f, char *buf, int mode, size_t size) { (void)f; (void)buf; (void)mode; (void)size; return 0; }

int rally_fprintf(FILE *f, const char *fmt, ...)
{
    char line[1024];
    va_list ap;
    int n;
    va_start(ap, fmt);
    n = vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (n < 0) return n;
    if (n >= (int)sizeof line) n = (int)sizeof line - 1;
    return (int)rally_fwrite(line, 1, (size_t)n, f);
}

int rally_vfprintf(FILE *f, const char *fmt, va_list ap)
{
    char line[1024];
    int n = vsnprintf(line, sizeof line, fmt, ap);
    if (n < 0) return n;
    if (n >= (int)sizeof line) n = (int)sizeof line - 1;
    if (f == stderr || f == stdout) return n;     /* no console */
    return (int)rally_fwrite(line, 1, (size_t)n, f);
}
