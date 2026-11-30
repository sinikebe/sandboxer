/* En-tête minimal pour compiler sans NDK (voir ../../README.md). Les fonctions
 * sont celles de la libc d'Android (bionic), résolues à l'exécution. */
#ifndef MINI_STDLIB_H
#define MINI_STDLIB_H
#include <stddef.h>
void *malloc(size_t n);
void *calloc(size_t n, size_t t);
void *realloc(void *p, size_t n);
void free(void *p);
int abs(int x);
#endif
