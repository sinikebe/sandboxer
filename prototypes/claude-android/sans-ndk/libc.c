/* Bibliothèque factice, seulement pour l'édition de liens sans NDK : elle porte
 * le nom (SONAME) de la libc d'Android et déclare les symboles utilisés. Elle
 * n'est jamais copiée dans l'APK ; sur le téléphone, ce sont les vraies
 * fonctions de bionic qui sont appelées. */
void malloc(void) {}
void calloc(void) {}
void realloc(void) {}
void free(void) {}
void abs(void) {}
void memcpy(void) {}
void memmove(void) {}
void memset(void) {}
void memcmp(void) {}
void memchr(void) {}
void strlen(void) {}
void snprintf(void) {}
void clock_gettime(void) {}
void pthread_create(void) {}
void pthread_join(void) {}
void pthread_barrier_init(void) {}
void pthread_barrier_wait(void) {}
void pthread_barrier_destroy(void) {}
void __cxa_finalize(void) {}
void __cxa_atexit(void) {}
