/* snd.h -- карта ARGON (Argon Card): смеситель служб и часы звука (ADR-0215). Один код в прошивке (audio_fill, прерывание
 * DMA I²S), в эмуляторе (CCardT16::NextPcm, каждый кадр 48 кГц) и в стенде tests/t16card.
 * snd_mix берёт n кадров: PLAY (FIFO), MIDI (очередь), голоса и поток SFX (смешиваются здесь же) -- сумма с ограничением
 * int16 (дальше -- рядом с YM на -6 дБ, как было), и сдвигает часы (sclk.taken). */
#ifndef T16_SND_H
#define T16_SND_H

#include <stdint.h>
#include "sclk.h"
#include "svc_play.h"
#include "svc_midi.h"
#include "svc_sfx.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SND_CHUNK 128u                       /* кадров за проход (= блок DMA прошивки) */

typedef struct snd {
    sclk_t clk;
    play_t* play;
    midi_t* midi;
    sfx_t* sfx;
    /* рабочие буферы потребителя -- здесь, а не на стеке прерывания I²S (стек ядра 0 общий с libxmp) */
    int16_t pl[SND_CHUNK * 2], mi[SND_CHUNK * 2];
    int32_t acc[SND_CHUNK * 2];
} snd_t;

/* lat -- кадров от взятия до выхода ЦАП (эмулятор 0); now -- точные часы или 0. Сообщает часы службам и каналу (SYS CLOCK). */
void snd_init(snd_t* s, play_t* p, midi_t* m, sfx_t* x, chan_t* ch, uint32_t lat, uint32_t (*now)(const sclk_t*));
/* потребитель: n кадров (L, R) в lr; 1 -- что-то звучало (PLAY, MIDI или SFX), 0 -- тишина (lr = 0) */
int snd_mix(snd_t* s, int16_t* lr, unsigned n);

#ifdef __cplusplus
}
#endif
#endif
