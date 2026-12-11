/* tsf_all.c -- TinySoundFont и TinyMidiLoader (MIT, third_party/tsf, README-NEON.md) одним файлом: синтезатор SF2 и разбор
 * MIDI-файлов для служб PLAY и MIDI (synth.c, svc_play.c, svc_midi.c). Сэмплы -- на месте в образе SF2 (TSF_NEON_INPLACE),
 * куча -- t16mem (как у libxmp, xmp_all.c). Тот же файл -- в прошивке (CMake), эмуляторе (emubase/CardT16Tsf.c), стенде. */
#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS
#endif
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "t16mem.h"
#define TSF_MALLOC t16mem_malloc
#define TSF_REALLOC t16mem_realloc
#define TSF_FREE t16mem_free
#define TML_MALLOC t16mem_malloc
#define TML_REALLOC t16mem_realloc
#define TML_FREE t16mem_free
#define TSF_NO_STDIO
#define TML_NO_STDIO
#define TSF_NEON_INPLACE
#if defined(T16_FW)
#define TSF_NEON_HOT __attribute__((section(".time_critical.tsf")))   /* отрисовка голосов -- в ОЗУ: кэш XIP занят сэмплами банка */
#endif
#define TSF_IMPLEMENTATION
#include "../third_party/tsf/tsf.h"
#define TML_IMPLEMENTATION
#include "../third_party/tsf/tml.h"

/* PLAY only, core 0. Preserve TSF's voice addition order in the output.
 * MIDI notes sharing a channel are summed before measuring its stereo peak. */
#include "synth.h"
void TSF_NEON_HOT synth_render_peaks(void *s, int16_t *lr, uint8_t *peaks)
{
    tsf *f = (tsf *)s;
    float mix[2 * SYNTH_BLOCK] = {0};
    static float stems[16][2 * SYNTH_BLOCK];
    unsigned used = 0;
    int i, ch;
    struct tsf_voice *v;
    for (v = f->voices; v != f->voices + f->voiceNum; ++v) {
        float *stem = NULL;
        if (v->playingPreset == -1) continue;
        ch = v->playingChannel;
        if ((unsigned)ch < 16) {
            stem = stems[ch];
            if (!(used & (1u << ch))) {
                memset(stem, 0, sizeof(stems[ch]));
                used |= 1u << ch;
            }
        }
        tsf_voice_render(f, v, mix, SYNTH_BLOCK, stem);
    }
    for (ch = 0; used; ch++, used >>= 1) {
        float peak = 0;
        int level;
        if (!(used & 1)) continue;
        for (i = 0; i < 2 * SYNTH_BLOCK; i++) {
            float a = fabsf(stems[ch][i]);
            if (a > peak) peak = a;
        }
        level = peak >= 1.0f ? 64 : (int)(peak * 64.0f + 0.5f);
        if (level > peaks[ch]) peaks[ch] = (uint8_t)level;
    }
    for (i = 0; i < 2 * SYNTH_BLOCK; i++) {
        float vout = mix[i];
        lr[i] = vout < -1.00004566f ? -32768 :
                vout > 1.00001514f ? 32767 : (int16_t)(vout * 32767.5f);
    }
}
