/* guestfmt.c - printf-style formatting with the arguments on the guest
 * stack (wsprintfA). */
#include <stdio.h>
#include <string.h>
#include "rally.h"

int guest_format(char *out, int n, const char *fmt, uint32_t ap)
{
    int k = 0;
#define PUT(c) do { if (k < n - 1) out[k] = (char)(c); k++; } while (0)
    if (n <= 0) return 0;
    while (*fmt) {
        char spec[32], tmp[128];
        int s = 0, len, i;
        const char *str;
        if (*fmt != '%') { PUT(*fmt++); continue; }
        spec[s++] = *fmt++;
        if (*fmt == '%') { PUT('%'); fmt++; continue; }
        while (*fmt && strchr("-+ #0", *fmt) && s < 20) spec[s++] = *fmt++;
        if (*fmt == '*') { s += snprintf(spec + s, sizeof spec - s, "%d", (int)MEM32(ap)); ap += 4; fmt++; }
        while (*fmt >= '0' && *fmt <= '9' && s < 24) spec[s++] = *fmt++;
        if (*fmt == '.') {
            spec[s++] = *fmt++;
            while (*fmt >= '0' && *fmt <= '9' && s < 28) spec[s++] = *fmt++;
        }
        while (*fmt == 'l' || *fmt == 'h' || *fmt == 'L') fmt++;   /* all 32-bit */
        if (!*fmt) break;
        switch (*fmt) {
        case 'd': case 'i': case 'u': case 'x': case 'X': case 'o': case 'c':
            spec[s++] = *fmt; spec[s] = 0;
            len = snprintf(tmp, sizeof tmp, spec, MEM32(ap));
            ap += 4;
            str = tmp;
            break;
        case 'p':
            len = snprintf(tmp, sizeof tmp, "%08X", MEM32(ap));
            ap += 4;
            str = tmp;
            break;
        case 's': case 'S': {
            uint32_t p = MEM32(ap);
            ap += 4;
            spec[s++] = 's'; spec[s] = 0;
            str = p ? (const char *)(uintptr_t)p : "(null)";
            if (s > 2) { len = snprintf(tmp, sizeof tmp, spec, str); str = tmp; }
            else len = (int)strlen(str);
            break;
        }
        default:
            str = ""; len = 0;
            break;
        }
        if (len < 0) len = 0;
        for (i = 0; i < len; i++) PUT(str[i]);
        fmt++;
    }
    out[k < n ? k : n - 1] = 0;
    return k < n ? k : n - 1;
#undef PUT
}
