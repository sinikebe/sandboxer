/* Sandboxer engine "principal": link sandboxer::principal and call sbx_principal_engine(). */
#ifndef SANDBOXER_PRINCIPAL_H
#define SANDBOXER_PRINCIPAL_H
#include "sandboxer.h"
#ifdef __cplusplus
extern "C" {
#endif
SBX_API const sbx_engine *sbx_principal_engine(void);
#ifdef __cplusplus
}
#endif
#endif
