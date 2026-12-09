/* Sandboxer engine "pipes": link sandboxer::pipes and call sbx_pipes_engine(). */
#ifndef SANDBOXER_PIPES_H
#define SANDBOXER_PIPES_H
#include "sandboxer.h"
#ifdef __cplusplus
extern "C" {
#endif
SBX_API const sbx_engine *sbx_pipes_engine(void);
#ifdef __cplusplus
}
#endif
#endif
