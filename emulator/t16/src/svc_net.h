/* svc_net.h -- карта ARGON: служба 1 NET канала v3 -- сеть без AT-команд: несколько сокетов, входящие соединения, DNS, SNTP
 * (ADR-0181, docs/ai/research/t16-channel.md §18). Сеть ниже службы -- интерфейс netb_t: W5500 (прошивка, net_w5500.c,
 * сокеты чипа 4..7), сокеты ПК (эмулятор, CardT16Net.cpp), заглушка (стенд tests/t16card).
 * Команды (ответ 200 + номер: код, затем данные):
 *   STATUS 0  -- LINK (1), IP, маска, шлюз, DNS (4 x 4), MAC (6), сокетов (1), состояние каждого (NK_*);
 *   RESOLVE 1 -- имя (текст): начать; результат -- событие RESOLVED. Занято (идёт другое) -- EBUSY;
 *   OPEN 2    -- флаги (1: бит 0 -- UDP), порт (2), адрес: имя или a.b.c.d (текст) -> номер сокета (1);
 *                TCP: событие OPENED или CLOSED (отказ); UDP: открыт сразу (данные -- на этот адрес);
 *   SEND 3    -- сокет (1), байты (обычно тихая); места нет -- ждёт (канал стоит, пока сеть не примет);
 *   CLOSE 4   -- сокет (1): закрыть сразу, события нет;
 *   LISTEN 5  -- порт (2) -> номер сокета; входящее соединение -- событие ACCEPT;
 *   TIME 6    -- [сервер (текст)]: SNTP (по умолчанию pool.ntp.org); результат -- событие TIME;
 *   CONFIG 7  -- настройки сети (ADR-0201; хранит ОС, на карте -- до выключения): без данных -- прочитать; 22 байта -- задать:
 *                что (1: NW_*), режим (1: NC_DHCP), IP, маска, шлюз, DNS1, DNS2 (5 x 4). Ответ (оба случая) -- 21 байт:
 *                флаги (1: NC_*), IP, маска, шлюз, DNS1, DNS2 -- действующие (при DHCP -- полученные).
 *                NW_ADDR: NC_DHCP -- адрес по DHCP (заново), иначе статический IP (не 0.0.0.0), маска, шлюз; открытые сокеты
 *                закрываются (событие CLOSED, причина LINK), модем кладёт трубку. NW_DNS: DNS1/DNS2 вручную (действуют и при DHCP);
 *                оба 0.0.0.0 -- снова DNS от DHCP (или из настроек карты). DNS2 -- запасной: второй из трёх запросов.
 * События (300 + номер):
 *   LINK 0     -- LINK (1) при смене (начальное состояние -- в STATUS);
 *   RESOLVED 1 -- код, IP (4);
 *   OPENED 2   -- сокет;
 *   DATA 3     -- сокет, байты (UDP: сокет, IP отправителя (4), порт (2), байты);
 *   CLOSED 4   -- сокет, причина (NR_*); сокет свободен;
 *   ACCEPT 5   -- сокет соединения, сокет, на котором слушание продолжается (377 -- свободных нет, слушание кончилось),
 *                 IP (4), порт (2) клиента;
 *   TIME 6     -- код, секунды от 1970-01-01 UTC (4). */
#ifndef T16_SVC_NET_H
#define T16_SVC_NET_H

#include <stdint.h>
#include <stddef.h>
#include "chan.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    SVC_NET = 1, NET_VER = 2, NET_NSOCK = 4,           /* версия 2 -- есть CONFIG (ADR-0201) */
    NT_STATUS = 0, NT_RESOLVE = 1, NT_OPEN = 2, NT_SEND = 3, NT_CLOSE = 4, NT_LISTEN = 5, NT_TIME = 6,
    NT_CONFIG = 7,
    /* CONFIG: что задать (NW_*), флаги (NC_*) */
    NW_ADDR = 1, NW_DNS = 2,
    NC_DHCP = 1, NC_DNSMAN = 2, NC_ADDR = 4,     /* NC_ADDR -- адрес есть (статический или DHCP получен) */
    NET_CFG_SET = 22, NET_CFG_LEN = 21,
    NE_LINK = 0, NE_RESOLVED = 1, NE_OPENED = 2, NE_DATA = 3, NE_CLOSED = 4, NE_ACCEPT = 5, NE_TIME = 6,
    /* состояние сокета службы (STATUS) */
    NK_FREE = 0, NK_RESOLVE = 1, NK_CONNECT = 2, NK_OPEN = 3, NK_LISTEN = 4, NK_UDP = 5,
    /* причина CLOSED */
    NR_PEER = 0, NR_REFUSED = 1, NR_RESOLVE = 2, NR_LINK = 3,
    /* OPEN: флаги */
    NF_UDP = 1,
    /* сеть ниже службы: состояние сокета */
    NB_FREE = 0, NB_CONNECTING = 1, NB_OPEN = 2, NB_LISTEN = 3, NB_FAILED = 4, NB_CLOSED = 5, NB_UDP = 6,
    NET_TXBUF = 2048,                        /* SEND: очередь в сеть на сокет */
    NET_DATA_MAX = 512,                      /* DATA: байт в одном событии */
    NET_NAME_MAX = 63
};

/* Сеть ниже службы. Сокеты 0..NET_NSOCK-1. LISTEN: при входящем соединении этот же сокет становится NB_OPEN (как у W5500). */
/* CONFIG: настройки сети (ADR-0201) */
typedef struct net_ifcfg {
    uint8_t flags;                           /* NC_* */
    uint8_t ip[4], mask[4], gw[4], dns[2][4];
} net_ifcfg_t;

typedef struct netb {
    void* ctx;
    int (*link)(void* ctx);
    void (*info)(void* ctx, uint8_t out[22]);                    /* IP, маска, шлюз, DNS, MAC */
    int (*resolve_start)(void* ctx, const char* name);           /* 0 -- отказ сразу */
    int (*resolve_poll)(void* ctx, uint8_t ip[4]);               /* 0 -- ждём, 1 -- адрес, -1 -- нет */
    int (*connect)(void* ctx, int s, const uint8_t ip[4], uint16_t port);   /* TCP; 0 -- отказ сразу */
    int (*listen)(void* ctx, int s, uint16_t port);
    int (*udp)(void* ctx, int s, uint16_t lport);
    int (*state)(void* ctx, int s);                              /* NB_* */
    void (*peer)(void* ctx, int s, uint8_t ip[4], uint16_t* port);
    size_t (*send)(void* ctx, int s, const uint8_t* p, size_t n);   /* сколько принято */
    size_t (*recv)(void* ctx, int s, uint8_t* p, size_t max);
    size_t (*sendto)(void* ctx, int s, const uint8_t ip[4], uint16_t port, const uint8_t* p, size_t n);
    int (*recvfrom)(void* ctx, int s, uint8_t ip[4], uint16_t* port, uint8_t* p, size_t max);   /* -1 -- пакета нет */
    void (*close)(void* ctx, int s);
    int (*ntp_start)(void* ctx, const char* host);               /* 0 -- отказ сразу */
    int (*ntp_poll)(void* ctx, int64_t* unix_s);                 /* 0 -- ждём, 1 -- время, -1 -- ошибка */
    void (*getcfg)(void* ctx, net_ifcfg_t* c);                   /* CONFIG (ADR-0201): действующие настройки */
    int (*setcfg)(void* ctx, unsigned what, const net_ifcfg_t* c);   /* NW_*; 0 -- отказ. Сокеты службы уже закрыты */
} netb_t;

typedef struct nsock {
    uint8_t st;                              /* NK_* */
    uint8_t opened_ev, closed_ev, reason;    /* события ждут места в выходе */
    uint8_t ip[4];
    uint16_t port, lport;
    char name[NET_NAME_MAX + 1];             /* NK_RESOLVE: имя, ждёт DNS */
    uint8_t tx[NET_TXBUF];
    uint16_t tx_n;
    uint8_t rx[7 + NET_DATA_MAX];            /* DATA, не выданное (выход полон) */
    uint16_t rx_n;
    uint32_t diag_rx, diag_data, diag_frames, diag_closed;
    uint16_t diag_last_rx, diag_last_data;
} nsock_t;

typedef struct net {
    const netb_t* b;                         /* NULL -- сети нет: команды -> ESTATE, STATUS -- LINK 0 */
    nsock_t s[NET_NSOCK];
    int res_owner;                           /* DNS: -1 -- свободен, 0..3 -- OPEN сокета, NET_NSOCK -- RESOLVE */
    uint8_t res_ev[5], res_pending;          /* событие RESOLVED */
    int ntp_busy;
    uint8_t ntp_ev[5], ntp_pending;
    int link, link_sent;
    uint8_t acc_ev[8], acc_pending;
    uint32_t bytes_in, bytes_out;
} net_t;

void net_init(net_t* n, const netb_t* b);    /* b == NULL -- без сети */
void net_reset(net_t* n);                    /* сброс карты: все сокеты закрыть */
int net_register(net_t* n, chan_t* ch);

#ifdef __cplusplus
}
#endif
#endif
