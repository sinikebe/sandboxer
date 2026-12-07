/* Fils de calcul des moteurs : réglage commun au processus (OpenMP). */
#include "sandboxer/sandboxer.h"
#ifdef _OPENMP
#include <omp.h>
int sbx_thread_count(void) { return omp_get_max_threads(); }
void sbx_set_thread_count(int count) { if (count > 0) omp_set_num_threads(count); }
#else
int sbx_thread_count(void) { return 1; }
void sbx_set_thread_count(int count) { (void)count; }
#endif
