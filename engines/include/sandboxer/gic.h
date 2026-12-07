/* Sandboxer engine "gic": link sandboxer::gic and call sbx_gic_engine(). */
#ifndef SANDBOXER_GIC_H
#define SANDBOXER_GIC_H
#include "sandboxer.h"
#ifdef __cplusplus
extern "C" {
#endif
SBX_API const sbx_engine *sbx_gic_engine(void);
#ifdef __cplusplus
}
#endif
#endif
