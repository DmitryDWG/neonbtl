/* svc_sfx.h -- карта ARGON (Argon Card): служба 4 SFX канала v3 -- звуковые эффекты для игр и поток отсчётов (Covox).
 * Протокол -- docs/ai/research/t16-channel.md §19, решение ADR-0215. Переносимый C (прошивка, эмулятор, стенд).
 *
 * Сэмплы (слоты) лежат в большой памяти карты (PSRAM, t16mem_big_alloc). Голоса смешиваются прямо в звуковом тракте
 * (sfx_mix из snd_mix: прошивка -- прерывание DMA I²S, эмулятор -- каждый кадр 48 кГц), без очереди отрисовки вперёд:
 * TRIG слышен через задержку тракта (прошивка: 1-2 блока DMA, 2,7-5,3 мс; эмулятор: со следующего кадра 48 кГц).
 * Ядро 0 (команды канала) и потребитель (звук) общаются кольцом команд cq (один производитель / один потребитель);
 * голосами владеет только потребитель, ядро 0 видит их через vend[] и кольцо окончаний er[].
 *
 * Команды (номер = CMD & 077; тихие -- CMD | 100, ответ только при ошибке):
 *   0 STATUS  -- ответ: голосов (1), слотов (1), маска звучащих (2), громкость (1), поток: состояние (1), байт в очереди (2),
 *                пропусков потока (2), часы (4), свободно большой памяти (4)
 *   1 LOAD    -- слот (1), формат (1), частота Гц (2), размер байт (4), начало петли (4, кадры), длина петли (4, 0 -- нет)
 *   2 DATA    -- байты сэмпла потоком (после LOAD; слот готов, когда пришёл весь размер)
 *   3 TRIG    -- слот (1), голос (1, 377 -- любой свободный), громкость (1, 0..255), панорама (1, 0 лево .. 128 центр .. 255
 *                право), частота (2, Гц; 0 -- частота слота), флаги (1: бит 0 -- событие END), [часы «at» (4)] -> голос (1)
 *   4 STOP    -- голос (1, 377 -- все)
 *   5 VOLUME  -- общая громкость SFX 0..100
 *   6 SET     -- голос (1), громкость (1), панорама (1), частота (2, 0 -- не менять) -- звучащему голосу
 *   7 FREE    -- слот (1, 377 -- все): освободить память, его голоса замолкают
 *  10 SCFG    -- поток: частота (2, 0 -- выключить), формат (1), громкость (1), панорама (1)
 *  11 STREAM  -- байты отсчётов потока (<= 1024 за кадр; нет места в очереди -- канал ждёт)
 * Событие 300 END -- голос (1), слот (1), причина (1: 0 доиграл, 1 STOP, 2 вытеснен, 3 слот освобождён), часы (4) --
 *   выдаётся, когда окончание слышно. Форматы: 0 -- 8 бит без знака (Covox, WAV), 1 -- 8 бит со знаком (MOD),
 *   2 -- 16 бит со знаком, младший байт первым. */
#ifndef T16_SVC_SFX_H
#define T16_SVC_SFX_H

#include <stdint.h>
#include "chan.h"
#include "sclk.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    SVC_SFX = 4, SFX_VER = 1,
    SF_STATUS = 0, SF_LOAD = 1, SF_DATA = 2, SF_TRIG = 3, SF_STOP = 4, SF_VOLUME = 5, SF_SET = 6, SF_FREE = 7,
    SF_SCFG = 010, SF_STREAM = 011,
    SF_EV_END = 0,
    SFX_VOICES = 8, SFX_SLOTS = 64,
    SFX_ANY = 0377,
    SF_FMT_U8 = 0, SF_FMT_S8 = 1, SF_FMT_S16 = 2,
    SF_END_DONE = 0, SF_END_STOP = 1, SF_END_STEAL = 2, SF_END_FREE = 3,
    SFX_CQ = 32,                            /* кольцо команд ядро 0 -> звук, степень двойки */
    SFX_ER = 32,                            /* кольцо окончаний звук -> ядро 0 */
    SFX_GRAVE = 8,                          /* буферы, ждущие, пока звук перестанет их читать */
    SFX_STREAM_RING = 16384,                /* очередь потока, байт, степень двойки */
    SFX_STREAM_MAX = 1024,                  /* байт за одну команду STREAM */
    SFX_RAMP = 64                           /* кадров плавного выключения (STOP, вытеснение) -- без щелчка */
};

typedef struct sfx_cmd {                    /* команда потребителю (звук) */
    uint8_t op, voice, fmt, flags, slot, vol, pan;
    uint8_t has_at;
    const uint8_t* data;
    uint32_t frames, ls, ll, step, at, seq;
} sfx_cmd_t;

typedef struct sfx_voice {                  /* владеет потребитель */
    const uint8_t* data;
    uint32_t frames, ls, ll;                /* кадров, петля */
    uint32_t pos, frac, step;               /* позиция, дробь 16 бит, шаг 16.16 */
    uint32_t start_k, seq;
    uint16_t gl, gr;                        /* громкость * панорама, 0..65280 */
    uint8_t fmt, on, slot, flags, ramp;     /* ramp > 0 -- выключается (кадров осталось) */
    uint8_t vol, pan;
    uint8_t end_reason;
} sfx_voice_t;

typedef struct sfx_end {                    /* окончание голоса (только с флагом END) */
    uint8_t voice, slot, reason;
    uint32_t k;                             /* номер последнего кадра голоса + 1 */
} sfx_end_t;

typedef struct sfx_slot {                   /* владеет ядро 0 */
    uint8_t* buf;
    uint32_t size, got, frames, ls, ll;
    uint16_t rate;
    uint8_t fmt, state;                     /* 0 пусто, 1 загрузка, 2 готов */
} sfx_slot_t;

typedef struct sfx {
    const sclk_t* clk;
    /* --- ядро 0 --- */
    sfx_slot_t slots[SFX_SLOTS];
    int load;                               /* слот, который грузится, или -1 */
    uint8_t ovf;
    uint32_t vtrig[SFX_VOICES];             /* номер последнего запуска голоса */
    uint32_t vtk[SFX_VOICES];               /* часы запуска -- для вытеснения самого старого */
    uint32_t seq;
    struct { uint8_t* buf; uint32_t seq; } grave[SFX_GRAVE];
    uint8_t vol;
    uint16_t s_rate;                        /* поток: частота (0 -- выключен) */
    uint8_t s_fmt, s_vol, s_pan;
    sfx_end_t evq[SFX_ER];                  /* окончания, ждущие часов */
    unsigned evn;
    /* --- кольцо команд: производитель ядро 0, потребитель звук --- */
    sfx_cmd_t cq[SFX_CQ];
    volatile uint32_t cq_head, cq_tail;
    /* --- потребитель --- */
    sfx_voice_t v[SFX_VOICES];
    volatile uint32_t vend[SFX_VOICES];     /* номер запуска, который закончился (голос свободен, если = vtrig) */
    volatile uint16_t active;               /* маска звучащих */
    volatile uint32_t mvol;                 /* общая громкость 0..256 (пишет ядро 0) */
    sfx_end_t er[SFX_ER];
    volatile uint32_t er_head, er_tail;
    /* --- поток: байты -- производитель ядро 0, потребитель звук --- */
    uint8_t sring[SFX_STREAM_RING];
    volatile uint32_t s_head, s_tail;
    volatile uint32_t s_step;               /* 16.16; 0 -- выключен */
    volatile uint32_t s_gl, s_gr;
    volatile uint8_t s_fmtv;
    volatile uint32_t s_under;              /* потребитель: кадров без данных при включённом потоке */
    uint32_t s_frac;
    int32_t s_prev, s_cur;
} sfx_t;

void sfx_init(sfx_t* s);                    /* один раз */
void sfx_reset(sfx_t* s);                   /* сброс карты: голоса молчат, слоты освобождены, поток выключен */
int sfx_register(sfx_t* s, chan_t* ch);
/* потребитель: прибавить n кадров голосов к acc (L, R int32); k0 -- номер взятия первого кадра */
void sfx_mix(sfx_t* s, int32_t* acc, unsigned n, uint32_t k0);
void sfx_events(sfx_t* s, chan_t* ch);      /* ядро 0: события по часам (то же, что poll службы) */

#ifdef __cplusplus
}
#endif
#endif
