#ifndef MINI_STDIO_H
#define MINI_STDIO_H
#include <stddef.h>
#include <stdarg.h>
typedef struct __sFILE FILE;   /* opaque : seulement pour jni.h */
int snprintf(char *restrict s, size_t n, const char *restrict f, ...);
#endif
