/* svc_play.h -- карта ARGON: служба 2 канала v3 -- PLAY, проигрыватель модулей MOD, STM, S3M, XM, IT (libxmp, xmp_all.c)
 * и MIDI-файлов SMF 0/1 (TinyMidiLoader + синтезатор synth.c, ADR-0176).
 * Спецификация: docs/ai/research/t16-channel.md §4, §12 и §15. Переносимый C (прошивка, эмулятор, стенд), без потоков:
 *   ядро 0 -- команды канала (chan_poll) и play_pump() -- отрисовка в FIFO кадров;
 *   звук (прерывание DMA I²S / звуковой тракт эмулятора) -- play_take() из FIFO.
 * libxmp вызывается только на ядре 0; FIFO -- один производитель / один потребитель.
 * v2 (ADR-0215, t16-channel §19): позиция в STATE/STATUS -- та, что слышна (журнал тиков по номерам кадров FIFO и часы
 * звука sclk); WATCH с флагами -- события ROW (каждая строка) и MARK (маркеры E8x в MOD/XM, S2x в S3M/IT) с отметкой часов,
 * выдаются, когда кадр слышен (или сразу -- флаг EARLY). */
#ifndef T16_SVC_PLAY_H
#define T16_SVC_PLAY_H

#include <stdint.h>
#include "chan.h"
#include "synth.h"
#include "sclk.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    SVC_PLAY = 2, PLAY_VER = 2,
    /* команды */
    PL_STATUS = 0, PL_LOAD = 1, PL_DATA = 2, PL_END = 3, PL_PLAY = 4, PL_STOP = 5, PL_PAUSE = 6, PL_SEEK = 7,
    PL_VOLUME = 010, PL_MUTE = 011, PL_WATCH = 012, PL_UNLOAD = 013, PL_LOOP = 014, PL_INTERP = 015,
    /* события */
    PL_EV_STATE = 0, PL_EV_END = 1, PL_EV_ROW = 2, PL_EV_MARK = 3,
    /* WATCH, второй байт (v2) */
    PW_ROW = 1, PW_MARK = 2, PW_EARLY = 4,
    /* состояние */
    PS_EMPTY = 0, PS_LOADING = 1, PS_READY = 2, PS_PLAYING = 3, PS_PAUSED = 4, PS_END = 5,
    PLAY_RATE = 48000,
    PLAY_TICK = 960,                        /* кадров на 20 мс: единица периода WATCH */
    PLAY_FIFO = 4096,                       /* кадров (85 мс), степень двойки */
    PLAY_VU_MAX = 32,                       /* каналов в событии STATE */
    PK_NONE = 0, PK_MOD = 1, PK_MIDI = 2,   /* что загружено */
    PLAY_LOG = 32,                          /* тиков в журнале (FIFO 4096 кадров -- не больше 9 тиков) */
    PLAY_EVQ = 64                           /* событий ROW/MARK, ждущих часов */
};

typedef struct play_tick {                  /* тик модуля: с какого кадра FIFO начинается и что в нём */
    uint32_t h, time;
    uint8_t pos, row, pat, speed, bpm;
    uint8_t vu[PLAY_VU_MAX];
} play_tick_t;

typedef struct play_ev {                    /* ROW / MARK: кадр FIFO и данные (без часов) */
    uint32_t h;
    uint8_t num, n;
    uint8_t d[5];
} play_ev_t;

typedef struct play {
    void* xmp;                              /* xmp_context */
    volatile uint8_t state;                 /* читает также потребитель I²S */
    uint8_t started, loop, interp, vol, watch;
    uint8_t end_pending, state_due;
    uint8_t* file;                          /* загружаемый файл (до END) */
    uint32_t size, got, size_max;
    uint8_t ovf;                            /* данных больше объявленного размера */
    uint8_t chn;
    uint16_t len;                           /* позиций в порядке проигрывания */
    uint8_t mute[8];                        /* каналы 0..63 */
    uint32_t frames, watch_next;            /* отрисовано кадров с начала проигрывания */
    /* FIFO кадров PCM (L, R int16): производитель -- play_pump (ядро 0), потребитель -- play_take (звук) */
    int16_t fifo[PLAY_FIFO * 2];
    volatile uint32_t f_head, f_tail;
    volatile uint32_t pcm_requested, pcm_missing; /* стереокадры за время PS_PLAYING; пишет только play_take */
    volatile uint32_t fl_seq, fl_pos, fl_done;   /* сброс FIFO по просьбе ядра 0 -- делает потребитель */
    /* MIDI-файл: события TinyMidiLoader, синтезатор -- своя копия (synth_new) */
    uint8_t kind;                           /* PK_* */
    void* syn;                              /* tsf* */
    void* mid;                              /* tml_message*: первое событие */
    void* mcur;                             /* следующее событие */
    uint32_t mframe;                        /* кадров с начала файла (отрисовано блоками по SYNTH_BLOCK) */
    uint32_t mlen_ms;                       /* длина файла */
    uint16_t mstep;                         /* секунд на одну позицию (позиций не больше 250) */
    uint8_t mbpm;
    uint8_t mid_peaks[16], mid_peak_blocks;   /* max PCM over eight synth blocks */
    uint32_t vu_from;                        /* last heard FIFO frame reported in STATE */
    uint8_t mblk_n;                         /* кадров блока mblk уже отдано в FIFO */
    int16_t mblk[SYNTH_BLOCK * 2];
    /* v2: часы и синхронизация */
    const sclk_t* clk;                      /* snd_init; 0 -- позиция по f_tail */
    volatile uint32_t k_off;                /* потребитель: номер взятия кадра FIFO h = h + k_off */
    uint32_t k_self;                        /* номер взятия без часов (стенд зовёт play_take с k0 = PLAY_K_SELF) */
    const int16_t* tb;                      /* текущий тик libxmp: буфер, кадров, отдано */
    uint32_t tb_n, tb_used;
    uint8_t wflags;                         /* WATCH: PW_* */
    play_tick_t log[PLAY_LOG];
    uint32_t log_n;                         /* тиков записано (кольцо) */
    play_ev_t evq[PLAY_EVQ];
    uint32_t ev_head, ev_tail, ev_lost;
} play_t;

#define PLAY_K_SELF 0xFFFFFFFFu

void play_init(play_t* p, uint32_t size_max);   /* один раз: контекст libxmp */
void play_reset(play_t* p);                     /* сброс карты: выгрузить модуль, настройки по умолчанию */
int play_register(play_t* p, chan_t* ch);       /* после chan_init() */
unsigned play_pump(play_t* p, unsigned max_frames);       /* ядро 0: дорисовать в FIFO не больше max_frames; сколько */
unsigned play_take(play_t* p, int16_t* lr, unsigned n, uint32_t k0);   /* звук: n кадров (недостача -- нули); сколько было в FIFO;
                                                                         k0 -- номер взятия первого кадра (часы, sclk.h) */
void play_events(play_t* p, chan_t* ch);                  /* ядро 0: события по часам (то же, что poll службы) */
unsigned play_level(const play_t* p);                     /* кадров в FIFO */
void play_drop(play_t* p, unsigned n);                    /* эмулятор без звукового вывода: выбросить из FIFO (потребитель) */

#ifdef __cplusplus
}
#endif
#endif
