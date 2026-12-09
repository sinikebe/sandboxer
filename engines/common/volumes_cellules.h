#pragma once
#include "sbx_interne.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct SbxVolumesCellules SbxVolumesCellules;
typedef int (*SbxCaseDeCorps)(const SbxVolumesCellules *volumes, int pixel);
/* indice = y * largeur + x ; echanger transporte tout l'état du matériau. */
typedef struct {
    int (*lire)(void *, int);
    void (*echanger)(void *, int, int);
    void (*paroi)(void *, int, int);
} SbxAccesCellules;
int sbx_volumes_cellules(SbxVolumesCellules **v, int w, int h, const SbxBande *b, int n,
                         const SbxAccesCellules *acces, void *monde);
int sbx_case_occupee(const SbxVolumesCellules *v, int p);
void sbx_marquer_corps(const SbxVolumesCellules *v, uint8_t *image);
void sbx_liberer_volumes(SbxVolumesCellules *v);
#ifdef __cplusplus
}
#endif
