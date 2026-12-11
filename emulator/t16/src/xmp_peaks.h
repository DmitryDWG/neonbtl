#ifndef T16_XMP_PEAKS_H
#define T16_XMP_PEAKS_H

#include <stdint.h>
#include "../third_party/libxmp/src/xmp.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Play one tick. Optional peaks[32] receives the linear L/R peaks (0..64). */
int t16_xmp_frame(xmp_context context, uint8_t *peaks);

#ifdef __cplusplus
}
#endif
#endif
