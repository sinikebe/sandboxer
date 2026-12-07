/* Sandboxer engine "lbm": link sandboxer::lbm and call sbx_lbm_engine(). */
#ifndef SANDBOXER_LBM_H
#define SANDBOXER_LBM_H
#include "sandboxer.h"
#ifdef __cplusplus
extern "C" {
#endif
SBX_API const sbx_engine *sbx_lbm_engine(void);
#ifdef __cplusplus
}
#endif
#endif
