#ifndef MINI_PTHREAD_H
#define MINI_PTHREAD_H
/* bionic, cibles 64 bits : pthread_t est un long. La barrière est une
 * structure opaque de 32 octets ; on réserve plus large par prudence. */
typedef long pthread_t;
typedef struct { long long reserve[16]; } pthread_attr_t;
typedef struct { long long reserve[16]; } pthread_barrierattr_t;
typedef struct { long long reserve[16]; } pthread_barrier_t;
int pthread_create(pthread_t *t, const pthread_attr_t *a, void *(*f)(void *), void *arg);
int pthread_join(pthread_t t, void **ret);
int pthread_barrier_init(pthread_barrier_t *b, const pthread_barrierattr_t *a, unsigned n);
int pthread_barrier_wait(pthread_barrier_t *b);
int pthread_barrier_destroy(pthread_barrier_t *b);
#endif
