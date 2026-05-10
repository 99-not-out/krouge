#ifndef KROUGE_UTIL_H
#define KROUGE_UTIL_H

#include <stddef.h>

/* Append a printf-formatted message to buf. If buf already has content, a
 * "  " separator is inserted first. Truncates safely on overflow. */
void msg_append(char *buf, size_t cap, const char *fmt, ...);

#endif
