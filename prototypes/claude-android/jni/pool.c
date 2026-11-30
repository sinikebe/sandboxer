#define _POSIX_C_SOURCE 200112L
/* Fils de calcul pour le Margolus : une barrière POSIX au début et à la fin
 * de chaque tâche. Les fils dorment entre deux tâches (pas d'attente active,
 * pour ne pas vider la batterie entre deux images). */
#include <pthread.h>
#include <time.h>
#include "moteurs.h"

#define FILS_MAX 32
static pthread_t fils[FILS_MAX];
static pthread_barrier_t debut, fin;
static int nombre = 1, arret;
static void (*tache)(int, int, void *);
static void *argument;

double horloge(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec * 1e-9;
}

static void *travailleur(void *p) {
    int id = (int)(long)p;
    for (;;) {
        pthread_barrier_wait(&debut);
        if (arret) return 0;
        tache(id, nombre, argument);
        pthread_barrier_wait(&fin);
    }
}

void pool_fixer(int n) {
    if (n < 1) n = 1;
    if (n > FILS_MAX) n = FILS_MAX;
    if (n == nombre) return;
    if (nombre > 1) {
        arret = 1;
        pthread_barrier_wait(&debut);
        for (int i = 1; i < nombre; i++) pthread_join(fils[i], 0);
        pthread_barrier_destroy(&debut); pthread_barrier_destroy(&fin);
        arret = 0;
    }
    nombre = n;
    if (n > 1) {
        pthread_barrier_init(&debut, 0, (unsigned)n);
        pthread_barrier_init(&fin, 0, (unsigned)n);
        for (int i = 1; i < n; i++) pthread_create(&fils[i], 0, travailleur, (void *)(long)i);
    }
}

int pool_nombre(void) { return nombre; }

void pool_executer(void (*f)(int, int, void *), void *arg) {
    if (nombre == 1) { f(0, 1, arg); return; }
    tache = f; argument = arg;
    pthread_barrier_wait(&debut);
    f(0, nombre, arg);
    pthread_barrier_wait(&fin);
}
