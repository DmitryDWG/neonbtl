/* xmp_all.c -- libxmp 4.6.3 (MIT, third_party/libxmp, README-NEON.md) одним файлом: ядро проигрывателя (MOD, S3M, XM, IT) +
 * загрузчик STM. Так libxmp собирается одной строкой и в прошивку, и в эмулятор, и в стенд. Только C (не C++).
 * Нужны t16mem.c и psheap.c (в эмуляторе -- через CardT16Chan.cpp). */
#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS                  /* fopen, strncpy в libxmp */
#endif
#ifndef LIBXMP_CORE_PLAYER
#define LIBXMP_CORE_PLAYER
#endif
#ifndef LIBXMP_STATIC
#define LIBXMP_STATIC
#endif
#define LIBXMP_NO_PROWIZARD
#define LIBXMP_NO_DEPACKERS
/* куча libxmp -- t16mem (модуль -- в PSRAM, буферы -- в SRAM); сначала системные заголовки, потом подмена имён */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "t16mem.h"
#include "xmp_peaks.h"
#define malloc t16mem_malloc
#define calloc t16mem_calloc
#define realloc t16mem_realloc
#define free t16mem_free
#include "../third_party/libxmp/src/control.c"
#include "../third_party/libxmp/src/dataio.c"
#include "../third_party/libxmp/src/effects.c"
#include "../third_party/libxmp/src/filetype.c"
#include "../third_party/libxmp/src/filter.c"
#include "../third_party/libxmp/src/flow.c"
#include "../third_party/libxmp/src/format.c"
#include "../third_party/libxmp/src/hio.c"
#include "../third_party/libxmp/src/lfo.c"
#include "../third_party/libxmp/src/load.c"
#include "../third_party/libxmp/src/load_helpers.c"
#define CAN_READ memio_CAN_READ           /* одноимённые static -- в hio.c */
#include "../third_party/libxmp/src/memio.c"
#undef CAN_READ
#include "../third_party/libxmp/src/misc.c"
#include "../third_party/libxmp/src/mix_all.c"
#include "../third_party/libxmp/src/mixer.c"
#include "../third_party/libxmp/src/period.c"
#include "../third_party/libxmp/src/player.c"
#include "../third_party/libxmp/src/read_event.c"
#include "../third_party/libxmp/src/rng.c"
#include "../third_party/libxmp/src/scan.c"
#include "../third_party/libxmp/src/smix.c"
#include "../third_party/libxmp/src/virtual.c"
#include "../third_party/libxmp/src/win32.c"
#include "../third_party/libxmp/src/loaders/common.c"
#include "../third_party/libxmp/src/loaders/sample.c"
#include "../third_party/libxmp/src/loaders/itsex.c"
#include "../third_party/libxmp/src/loaders/it_load.c"
#include "../third_party/libxmp/src/loaders/mod_load.c"
#define fx s3m_fx                         /* одноимённые static -- в it_load.c */
#define xlat_fx s3m_xlat_fx
#include "../third_party/libxmp/src/loaders/s3m_load.c"
#undef fx
#undef xlat_fx
#define fx stm_fx
#define xlat_fx stm_xlat_fx
#include "../third_party/libxmp/src/loaders/stm_load.c"
#undef fx
#undef xlat_fx
#include "../third_party/libxmp/src/loaders/xm_load.c"

/* Keep libxmp's public frame_info ABI. Only PLAY/WATCH requests metering. */
int t16_xmp_frame(xmp_context context, uint8_t *peaks)
{
    struct context_data *ctx = (struct context_data *)context;
    int result;
    if (peaks) memset(peaks, 0, 32);
    ctx->s.t16_peaks = peaks;
    result = xmp_play_frame(context);
    ctx->s.t16_peaks = NULL;
    return result;
}
