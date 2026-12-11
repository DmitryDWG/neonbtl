/* svc_midi.h -- карта ARGON: служба 3 канала v3 -- MIDI в реальном времени на синтезатор карты (General MIDI, synth.c;
 * ADR-0176, docs/ai/research/t16-channel.md §15). Разъёма MIDI на карте пока нет: только синтезатор, события IN нет.
 * Команды:
 *   OUT 0     -- байты MIDI потоком (бегущий статус, SysEx: сброс GM/GS/XG; F8..FE -- пропуск, FF -- сброс); обычно тихая;
 *   RESET 1   -- сброс GM: звуки, контроллеры, программы;
 *   ROUTE 2   -- 1 байт: 1 -- синтезатор, 0 -- выключен (бит 1 «разъём» -- EARG: разъёма нет);
 *   BANK 3    -- ответ: источник банка, пресетов (2), размер (4), имя (строка);
 *   VOLUME 4  -- 1 байт 0..100;
 *   STATUS 5  -- ответ: голосов звучит, голосов всего, событий принято (4), байт пропущено (4).
 * Звук -- своя очередь (MIDI_FIFO кадров): ядро 0 дорисовывает до MIDI_LEAD вперёд (задержка ≈ 5 мс), прерывание I²S
 * (эмулятор -- SoundNg) смешивает. Пока голосов нет и событий нет -- не рисует. */
#ifndef T16_SVC_MIDI_H
#define T16_SVC_MIDI_H

#include <stdint.h>
#include "chan.h"
#include "synth.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    SVC_MIDI = 3, MIDI_VER = 1,
    MI_OUT = 0, MI_RESET = 1, MI_ROUTE = 2, MI_BANK = 3, MI_VOLUME = 4, MI_STATUS = 5,
    MIDI_FIFO = 2048,                       /* кадров, степень двойки */
    MIDI_LEAD = 256                         /* кадров вперёд (5,3 мс) */
};

typedef struct midi {
    void* syn;                              /* tsf* (synth_new) */
    uint8_t route, vol;
    uint8_t run, need, n, d[2];             /* разбор потока: бегущий статус, данные */
    uint8_t sx, sxn, sxb[12];               /* SysEx */
    uint32_t events, skipped;
    int16_t fifo[MIDI_FIFO * 2];
    volatile uint32_t f_head, f_tail;
    volatile uint32_t fl_seq, fl_pos, fl_done;   /* сброс очереди по просьбе ядра 0 -- делает потребитель */
} midi_t;

void midi_init(midi_t* m);                  /* после synth_bank_load() */
void midi_reset(midi_t* m);                 /* сброс карты */
int midi_register(midi_t* m, chan_t* ch);
unsigned midi_pump(midi_t* m, unsigned lead);                   /* ядро 0: дорисовать до lead кадров вперёд */
unsigned midi_take(midi_t* m, int16_t* lr, unsigned n);         /* звук: n кадров (недостача -- нули) */
unsigned midi_level(const midi_t* m);
void midi_drop(midi_t* m, unsigned n);                          /* эмулятор без звукового вывода */
void midi_bytes(midi_t* m, const uint8_t* p, unsigned n);       /* поток MIDI (OUT) */

#ifdef __cplusplus
}
#endif
#endif
