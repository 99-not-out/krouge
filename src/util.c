#include "util.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

void msg_append(char *buf, size_t cap, const char *fmt, ...) {
    if (cap == 0) return;
    size_t len = strnlen(buf, cap);
    if (len >= cap - 1) return;

    if (len > 0 && len + 2 < cap) {
        buf[len++] = ' ';
        buf[len++] = ' ';
        buf[len]   = '\0';
    }

    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf + len, cap - len, fmt, ap);
    va_end(ap);
}
