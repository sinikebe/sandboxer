#ifndef MINI_TIME_H
#define MINI_TIME_H
/* Cibles 64 bits seulement (arm64-v8a, x86_64) : time_t et long font 64 bits. */
typedef long time_t;
struct timespec { time_t tv_sec; long tv_nsec; };
#define CLOCK_MONOTONIC 1
int clock_gettime(int horloge, struct timespec *t);
#endif
