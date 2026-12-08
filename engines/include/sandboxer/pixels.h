/* Sandboxer engine "pixels": link sandboxer::pixels and call sbx_pixels_engine(). */
#ifndef SANDBOXER_PIXELS_H
#define SANDBOXER_PIXELS_H
#include "sandboxer.h"
#ifdef __cplusplus
extern "C" {
#endif
SBX_API const sbx_engine *sbx_pixels_engine(void);
#ifdef __cplusplus
}
#endif
#endif
