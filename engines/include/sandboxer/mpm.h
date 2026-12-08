/* Sandboxer engine "mpm": link sandboxer::mpm and call sbx_mpm_engine(). */
#ifndef SANDBOXER_MPM_H
#define SANDBOXER_MPM_H
#include "sandboxer.h"
#ifdef __cplusplus
extern "C" {
#endif
SBX_API const sbx_engine *sbx_mpm_engine(void);
#ifdef __cplusplus
}
#endif
#endif
