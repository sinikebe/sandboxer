#include "sbx_moteur.h"
#ifdef _OPENMP
#include <omp.h>
int sbx_fils(void) { return omp_get_max_threads(); }
void sbx_fixer_fils(int n) { if (n > 0) omp_set_num_threads(n); }
#else
int sbx_fils(void) { return 1; }
void sbx_fixer_fils(int n) { (void)n; }
#endif
