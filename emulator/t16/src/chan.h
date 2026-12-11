/* chan.h -- карта ARGON: канал служб, регистры v3 (161534 XTX, 161536 XRX). Спецификация docs/ai/research/t16-channel.md,
 * решение ADR-0173. Переносимый C: тот же код собирается в прошивку, в эмулятор NeonBTL-NG (emubase/CardT16Chan.cpp) и в
 * стенд tests/t16card, поэтому поведение канала у них одно.
 *
 * Разделение по ядрам RP2350 (в эмуляторе и стенде всё вызывается по очереди из одного потока):
 *   ядро 1 (шина): chan_bus_write(), chan_bus_reset(), chan_bus_pop(), chan_bus_sync(); зеркало -- chan_xstat(), chan_xrx();
 *   ядро 0: chan_poll() -- разбор кадров, службы, ответы.
 * Кольца -- один производитель / один потребитель, индексы 16 бит «свободного хода».
 *   вход:  производитель -- ядро 1 (запись XTX), потребитель -- ядро 0;
 *   выход: производитель -- ядро 0, потребитель -- ядро 1 (чтение XRX).
 * Сброс канала (запись XRX): ядро 1 запоминает in_head и скрывает выход (out_hold); ядро 0 отбрасывает вход до этой точки,
 * просит ядро 1 очистить выход (fl_*) и выдаёт событие SYS READY. Всё, что ядро 0 успело выдать для кадров до сброса, уходит
 * при очистке.
 */
#ifndef T16_CHAN_H
#define T16_CHAN_H

#include <stdint.h>
#include <stddef.h>
#include "sclk.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    CH_IDX_XTX = 14, CH_IDX_XRX = 15,       /* индексы регистров: (161534 - 161500) / 2, (161536 - 161500) / 2 */
    CH_IDX_XRXW = 30, CH_IDX_XRXH = 31,     /* v3.1 (ADR-0180): 161574 -- 2 байта канала словом, 161576 -- его старший байт */
    /* XSTAT (чтение 161534) */
    XS_RXRDY = 1, XS_TXRDY = 2, XS_RXBLK = 4, XS_ERR = 8, XS_IE = 0100, XS_IRQ = 0200,
    CH_PROTO = 1,
    /* CMD: бит 7 -- направление «карта -> Неон», бит 6 -- тихая команда / событие */
    CH_DIR = 0200, CH_QUIET = 0100, CH_EVENT = 0100, CH_NUM = 077,
    /* коды завершения */
    CH_OK = 0, CH_ESVC = 1, CH_ECMD = 2, CH_EARG = 3, CH_EBUSY = 4, CH_ENOMEM = 5, CH_ESTATE = 6, CH_EIO = 7,
    CH_EFMT = 010, CH_ENOENT = 011, CH_ETIME = 012,
    /* служба 0 -- SYS */
    SVC_SYS = 0, SYS_VER = 2,                /* v2 (ADR-0215): CLOCK */
    SYS_HELLO = 0, SYS_ECHO = 1, SYS_IRQ = 2, SYS_INFO = 3, SYS_STAT = 4, SYS_CLOCK = 5,
    SND_RATE = 48000,                       /* часы звука: кадров в секунду */
    SYS_EV_READY = 0, SYS_EV_ERROR = 1,
    SYS_ERR_OVERFLOW = 1,
    CH_ECHO_MAX = 1024,
    /* служба (chan_svc_t): ответы begin()/exec() кроме кодов завершения */
    CH_STREAM = 0x100,                      /* begin: данные кадра -- потоком в data(), без буфера */
    CH_WAIT = 0x101,                        /* exec: служба занята -- повторить позже (вход ждёт) */
    CHAN_SVC_MAX = 6,
    CHAN_RESP_MAX = 256                     /* наибольшие данные ответа службы (без кода завершения) */
};

struct chan;
/* Служба канала (кроме SYS). Все обработчики вызываются из chan_poll() (ядро 0). */
typedef struct chan_svc {
    uint8_t id, ver;
    void* ctx;
    int (*begin)(void* ctx, unsigned num, unsigned len);       /* заголовок: CH_OK (данные -- в body), CH_STREAM, код ошибки */
    void (*data)(void* ctx, const uint8_t* p, unsigned n);     /* CH_STREAM: очередной кусок данных */
    int (*exec)(void* ctx, unsigned num, const uint8_t* body, unsigned len, uint8_t* resp, unsigned* rn);  /* код | CH_WAIT */
    void (*poll)(void* ctx, struct chan* ch);                  /* события службы: chan_event() */
} chan_svc_t;

#define CHAN_IN_RING  8192u                 /* степень двойки, <= 32768 */
#define CHAN_OUT_RING 4096u
#define CHAN_TXRDY_FREE 256u                /* XS_TXRDY: во входе свободно не меньше */
#define CHAN_RXBLK 8u                       /* XS_RXBLK: в выходе не меньше (чтение пачкой -- условно, Q134) */
#define CHAN_BODY_MAX CH_ECHO_MAX           /* наибольшие данные запроса, которые служба SYS держит целиком */

typedef struct chan {
    /* --- вход: пишет ядро 1 --- */
    uint8_t in[CHAN_IN_RING];
    volatile uint16_t in_head, in_tail;     /* in_tail двигает ядро 0 */
    volatile uint32_t in_ovf;               /* ядро 1: потеряно байт (кольцо было полным) */
    volatile uint32_t rst_seq;              /* ядро 1: сбросов канала (записей в XRX) */
    volatile uint16_t rst_pos;              /* ядро 1: in_head в момент последнего сброса */
    volatile uint32_t rst_ovf;              /* ядро 1: in_ovf в момент последнего сброса */
    /* --- выход: пишет ядро 0 --- */
    uint8_t out[CHAN_OUT_RING];
    volatile uint16_t out_head, out_tail;   /* out_tail двигает ядро 1 */
    volatile uint8_t out_hold;              /* ядро 1: выход скрыт после сброса, пока ядро 0 его не очистит */
    volatile uint32_t fl_seq;               /* ядро 0: номер запроса очистки выхода */
    volatile uint16_t fl_pos;               /* ядро 0: выход до этой точки -- выбросить */
    volatile uint32_t fl_ack;               /* ядро 0: номер сброса (rst_seq), на который отвечает очистка */
    volatile uint32_t fl_done;              /* ядро 1: последний выполненный fl_seq */
    /* --- состояние ядра 0 --- */
    volatile uint8_t err;                   /* XS_ERR: вход переполнялся, отбрасывается до сброса */
    volatile uint8_t ie;                    /* XS_IE: SYS IRQ */
    volatile uint32_t seq;                  /* +1 при каждом изменении, видимом в зеркале (ядро 1 пересчитывает его) */
    uint32_t rst_done, ovf_seen;
    uint8_t hdr[4];
    unsigned hdr_n;                         /* 0..4: байт заголовка принято */
    uint8_t svc, cmd;
    uint16_t len, got;                      /* длина данных кадра, принято данных */
    uint8_t code;                           /* CH_OK -- данные берутся в body; иначе пропуск и ответ с этим кодом */
    uint8_t pending;                        /* кадр принят, ответ ждёт места в выходе */
    uint8_t ready_pending, error_pending;   /* события ждут места */
    uint8_t body[CHAN_BODY_MAX];
    const char* info;                       /* SYS INFO */
    const sclk_t* clk;                      /* часы звука (snd_init); 0 -- SYS CLOCK отвечает нулями */
    uint32_t st_in, st_out, st_bad, st_rst; /* SYS STAT */
    chan_svc_t svcs[CHAN_SVC_MAX];          /* службы 1.. (SYS -- встроена) */
    unsigned nsvc;
    const chan_svc_t* cur;                  /* служба текущего кадра (NULL -- SYS или ошибка) */
    uint8_t stream;                         /* данные текущего кадра -- потоком в cur->data() */
    uint8_t resp[CHAN_RESP_MAX];
} chan_t;

void chan_init(chan_t* ch, const char* info);   /* включение карты: пустой канал; событие READY -- на первом chan_poll() */
int chan_add_svc(chan_t* ch, const chan_svc_t* s);   /* до первого chan_poll(); 0 -- нет места */
/* ядро 1 */
void chan_bus_write(chan_t* ch, uint16_t data, int is_byte);   /* запись XTX: слово -- 2 байта (D7-D0, D15-D8), байт -- 1 */
void chan_bus_reset(chan_t* ch);                /* запись XRX */
void chan_bus_pop(chan_t* ch);                  /* чтение XRX: снять байт */
void chan_bus_pop2(chan_t* ch);                 /* v3.1: чтение XRXW: снять 2 байта (сколько есть, не больше 2) */
void chan_bus_sync(chan_t* ch);                 /* выполнить запрос очистки выхода (перед пересчётом зеркала) */
uint8_t chan_xstat(const chan_t* ch);
uint8_t chan_xrx(const chan_t* ch);
uint8_t chan_xrx2(const chan_t* ch);            /* v3.1: второй байт выхода (старший байт XRXW); меньше 2 байт -- 0 */
/* ядро 0 */
void chan_poll(chan_t* ch);
int chan_event(chan_t* ch, unsigned svc, unsigned num, const uint8_t* d, unsigned n);   /* событие службы: 1 -- выдано, 0 -- нет места */

#ifdef __cplusplus
}
#endif
#endif
