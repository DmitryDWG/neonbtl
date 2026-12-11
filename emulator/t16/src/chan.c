/* chan.c -- карта ARGON: канал служб (регистры v3), см. chan.h и docs/ai/research/t16-channel.md. Служба 0 -- SYS. */
#include "chan.h"
#include <string.h>

#if defined(T16_FW) && !defined(T16_RAMFUNC)
#define T16_RAMFUNC __attribute__((section(".time_critical.t16")))   /* прошивка: путь ядра 1 -- в ОЗУ */
#endif
#ifndef T16_RAMFUNC
#define T16_RAMFUNC
#endif
#if defined(__GNUC__)
#define CH_FENCE() __sync_synchronize()      /* RP2350: DMB -- порядок записей между ядрами */
#else
#define CH_FENCE() ((void)0)                 /* эмулятор и стенд: один поток */
#endif

#define IN_MASK  (CHAN_IN_RING - 1u)
#define OUT_MASK (CHAN_OUT_RING - 1u)

/* ------------------------------------------------------------------ ядро 1: шина */
T16_RAMFUNC void chan_bus_write(chan_t* ch, uint16_t data, int is_byte)
{
    uint16_t h = ch->in_head;
    unsigned i, n = is_byte ? 1u : 2u;
    for (i = 0; i < n; i++, data = (uint16_t)(data >> 8)) {
        if ((uint16_t)(h - ch->in_tail) >= CHAN_IN_RING) {   /* программа не проверила TXRDY: байт потерян, ядро 0 ставит ERR */
            ch->in_ovf++;
            continue;
        }
        ch->in[h & IN_MASK] = (uint8_t)data;
        h = (uint16_t)(h + 1);
    }
    CH_FENCE();
    ch->in_head = h;
}

T16_RAMFUNC void chan_bus_reset(chan_t* ch)
{
    ch->rst_pos = ch->in_head;
    ch->rst_ovf = ch->in_ovf;
    ch->out_hold = 1;                         /* выход скрыт до очистки ядром 0: старые ответы программа уже не увидит */
    CH_FENCE();
    ch->rst_seq++;
}

T16_RAMFUNC void chan_bus_pop(chan_t* ch)
{
    uint16_t t = ch->out_tail;
    if (!ch->out_hold && t != ch->out_head)
        ch->out_tail = (uint16_t)(t + 1);
}

T16_RAMFUNC void chan_bus_pop2(chan_t* ch)
{
    uint16_t t = ch->out_tail;
    unsigned avail = ch->out_hold ? 0u : (uint16_t)(ch->out_head - t);
    ch->out_tail = (uint16_t)(t + (avail >= 2 ? 2u : avail));
}

T16_RAMFUNC void chan_bus_sync(chan_t* ch)
{
    uint32_t f = ch->fl_seq;
    if (f == ch->fl_done)
        return;
    CH_FENCE();
    ch->out_tail = ch->fl_pos;
    if (ch->fl_ack == ch->rst_seq)            /* очистка отвечает на последний сброс -- выход снова виден */
        ch->out_hold = 0;
    CH_FENCE();
    ch->fl_done = f;
}

T16_RAMFUNC uint8_t chan_xstat(const chan_t* ch)
{
    unsigned avail = ch->out_hold ? 0u : (uint16_t)(ch->out_head - ch->out_tail);
    unsigned infree = CHAN_IN_RING - (uint16_t)(ch->in_head - ch->in_tail);
    uint8_t s = 0;
    if (avail) s |= XS_RXRDY;
    if (infree >= CHAN_TXRDY_FREE) s |= XS_TXRDY;
    if (avail >= CHAN_RXBLK) s |= XS_RXBLK;
    if (ch->err) s |= XS_ERR;
    if (ch->ie) s |= XS_IE;
    if (ch->ie && avail) s |= XS_IRQ;
    return s;
}

T16_RAMFUNC uint8_t chan_xrx(const chan_t* ch)
{
    uint16_t t = ch->out_tail;
    return (!ch->out_hold && t != ch->out_head) ? ch->out[t & OUT_MASK] : 0;
}

T16_RAMFUNC uint8_t chan_xrx2(const chan_t* ch)
{
    uint16_t t = ch->out_tail;
    return (!ch->out_hold && (uint16_t)(ch->out_head - t) >= 2) ? ch->out[(uint16_t)(t + 1) & OUT_MASK] : 0;
}

/* ------------------------------------------------------------------ ядро 0: выход */
static unsigned out_free(const chan_t* ch)
{
    uint16_t base = ch->fl_seq != ch->fl_done ? ch->fl_pos : ch->out_tail;   /* очистка ещё не выполнена -- место уже свободно */
    return CHAN_OUT_RING - (uint16_t)(ch->out_head - base);
}

/* кадр целиком или ничего; code < 0 -- без кода завершения (событие) */
static int out_frame(chan_t* ch, uint8_t svc, uint8_t cmd, int code, const uint8_t* d, unsigned n)
{
    unsigned len = n + (code >= 0 ? 1u : 0u), i;
    uint16_t h = ch->out_head;
    if (out_free(ch) < 4 + len)
        return 0;
    ch->out[h++ & OUT_MASK] = svc;
    ch->out[h++ & OUT_MASK] = cmd;
    ch->out[h++ & OUT_MASK] = (uint8_t)len;
    ch->out[h++ & OUT_MASK] = (uint8_t)(len >> 8);
    if (code >= 0)
        ch->out[h++ & OUT_MASK] = (uint8_t)code;
    for (i = 0; i < n; i++)
        ch->out[h++ & OUT_MASK] = d[i];
    CH_FENCE();
    ch->out_head = h;
    ch->st_out += 4 + len;
    ch->seq++;
    return 1;
}

static unsigned hello_data(const chan_t* ch, uint8_t* d)   /* PROTO, FLAGS, TXRING, RXRING, NSVC, (служба, версия)... */
{
    unsigned i, n = 9;
    d[0] = CH_PROTO;
    d[1] = 0;
    d[2] = (uint8_t)(CHAN_IN_RING & 0xffu); d[3] = (uint8_t)(CHAN_IN_RING >> 8);
    d[4] = (uint8_t)(CHAN_OUT_RING & 0xffu); d[5] = (uint8_t)(CHAN_OUT_RING >> 8);
    d[6] = (uint8_t)(1 + ch->nsvc);
    d[7] = SVC_SYS; d[8] = SYS_VER;
    for (i = 0; i < ch->nsvc; i++) { d[n++] = ch->svcs[i].id; d[n++] = ch->svcs[i].ver; }
    return n;
}

int chan_event(chan_t* ch, unsigned svc, unsigned num, const uint8_t* d, unsigned n)
{
    return out_frame(ch, (uint8_t)svc, (uint8_t)(CH_DIR | CH_EVENT | (num & CH_NUM)), -1, d, n);
}

int chan_add_svc(chan_t* ch, const chan_svc_t* s)
{
    if (ch->nsvc >= CHAN_SVC_MAX || s->id == SVC_SYS)
        return 0;
    ch->svcs[ch->nsvc++] = *s;
    return 1;
}

static void put32(uint8_t* d, uint32_t v)
{
    d[0] = (uint8_t)v; d[1] = (uint8_t)(v >> 8); d[2] = (uint8_t)(v >> 16); d[3] = (uint8_t)(v >> 24);
}

/* ------------------------------------------------------------------ ядро 0: кадры */
static void frame_begin(chan_t* ch)      /* заголовок принят: проверить службу, команду и длину */
{
    unsigned num;
    ch->svc = ch->hdr[0];
    ch->cmd = ch->hdr[1];
    ch->len = (uint16_t)(ch->hdr[2] | (ch->hdr[3] << 8));
    ch->got = 0;
    ch->cur = 0;
    ch->stream = 0;
    num = ch->cmd & CH_NUM;
    if (ch->cmd & CH_DIR)
        ch->code = CH_ECMD;                   /* направление «карта -> Неон» в запросе */
    else if (ch->svc != SVC_SYS) {
        unsigned i;
        int r;
        ch->code = CH_ESVC;
        for (i = 0; i < ch->nsvc; i++)
            if (ch->svcs[i].id == ch->svc) {
                ch->cur = &ch->svcs[i];
                r = ch->cur->begin(ch->cur->ctx, num, ch->len);
                if (r == CH_STREAM) { ch->code = CH_OK; ch->stream = 1; }
                else if (r == CH_OK && ch->len > CHAN_BODY_MAX) ch->code = CH_EARG;
                else ch->code = (uint8_t)r;
                break;
            }
    } else
        switch (num) {
        case SYS_HELLO: case SYS_INFO: case SYS_STAT: case SYS_CLOCK: ch->code = (uint8_t)(ch->len == 0 ? CH_OK : CH_EARG); break;
        case SYS_ECHO: ch->code = (uint8_t)(ch->len <= CH_ECHO_MAX ? CH_OK : CH_EARG); break;
        case SYS_IRQ: ch->code = (uint8_t)(ch->len == 1 ? CH_OK : CH_EARG); break;
        default: ch->code = CH_ECMD; break;
        }
    if (ch->len == 0)
        ch->pending = 1;
}

/* 1 -- кадр выполнен (ответ выдан или не нужен), 0 -- ответ ждёт места в выходе */
static int frame_exec(chan_t* ch)
{
    unsigned num = ch->cmd & CH_NUM, n = 0;
    uint8_t d[32];
    const uint8_t* p = d;
    if (ch->cur && ch->code == CH_OK) {       /* служба: место под наибольший ответ -- до выполнения (exec не повторяется) */
        int r;
        if (out_free(ch) < 4 + 1 + CHAN_RESP_MAX)
            return 0;
        r = ch->cur->exec(ch->cur->ctx, num, ch->body, ch->len, ch->resp, &n);
        if (r == CH_WAIT)
            return 0;
        ch->code = (uint8_t)r;
        p = ch->resp;
        if (n > CHAN_RESP_MAX) n = CHAN_RESP_MAX;
        if (ch->code == CH_OK && (ch->cmd & CH_QUIET))
            return 1;
    } else if (ch->code == CH_OK) {
        switch (num) {
        case SYS_HELLO: n = hello_data(ch, d); break;
        case SYS_ECHO: p = ch->body; n = ch->len; break;
        case SYS_IRQ:
            if (ch->ie != (ch->body[0] & 1)) { ch->ie = ch->body[0] & 1; ch->seq++; }
            break;
        case SYS_INFO: p = (const uint8_t*)ch->info; n = (unsigned)strlen(ch->info); break;
        case SYS_STAT: put32(d, ch->st_in); put32(d + 4, ch->st_out); put32(d + 8, ch->st_bad); put32(d + 12, ch->st_rst); n = 16; break;
        case SYS_CLOCK:                       /* часы звука (ADR-0215): кадр на выходе ЦАП, частота, задержка тракта */
            put32(d, sclk_now(ch->clk));
            d[4] = (uint8_t)(SND_RATE & 255); d[5] = (uint8_t)(SND_RATE >> 8);
            d[6] = (uint8_t)(ch->clk ? ch->clk->lat : 0); d[7] = (uint8_t)((ch->clk ? ch->clk->lat : 0) >> 8);
            n = 8;
            break;
        }
        if (ch->cmd & CH_QUIET)
            return 1;                         /* тихая команда без ошибки -- без ответа */
    }
    if (!out_frame(ch, ch->svc, (uint8_t)(CH_DIR | num), ch->code, p, n))
        return 0;
    if (ch->code != CH_OK)
        ch->st_bad++;
    return 1;
}

void chan_poll(chan_t* ch)
{
    uint16_t h = ch->in_head, t0;
    uint32_t rs, ov;
    CH_FENCE();
    rs = ch->rst_seq;
    if (rs != ch->rst_done) {                 /* сброс канала: вход до rst_pos -- выбросить, выход -- очистить */
        CH_FENCE();
        ch->rst_done = rs;
        ch->in_tail = ch->rst_pos;
        ch->ovf_seen = ch->rst_ovf;
        ch->hdr_n = 0;
        ch->pending = 0;
        ch->err = 0;
        ch->error_pending = 0;
        ch->fl_pos = ch->out_head;
        ch->fl_ack = rs;
        CH_FENCE();
        ch->fl_seq++;
        ch->st_rst++;
        ch->ready_pending = 1;
        ch->seq++;
        h = ch->in_head;                      /* in_head >= rst_pos; более поздний сброс -- на следующем проходе */
    }
    if (ch->ready_pending) {
        uint8_t d[32];
        unsigned n = hello_data(ch, d);
        if (!out_frame(ch, SVC_SYS, CH_DIR | CH_EVENT | SYS_EV_READY, -1, d, n))
            return;
        ch->ready_pending = 0;
    }
    ov = ch->in_ovf;
    if (ov != ch->ovf_seen) {                 /* вход переполнялся: поток испорчен -- ERR до сброса */
        ch->ovf_seen = ov;
        if (!ch->err) { ch->err = 1; ch->error_pending = 1; ch->st_bad++; ch->seq++; }
    }
    if (ch->error_pending) {
        uint8_t r = SYS_ERR_OVERFLOW;
        if (out_frame(ch, SVC_SYS, CH_DIR | CH_EVENT | SYS_EV_ERROR, -1, &r, 1))
            ch->error_pending = 0;
    }
    if (ch->err) {
        if (ch->in_tail != h) { ch->in_tail = h; ch->seq++; }
        return;
    }
    t0 = ch->in_tail;
    for (;;) {
        uint16_t t;
        uint8_t b;
        if (ch->pending) {
            if (!frame_exec(ch))
                break;                        /* ответ не помещается: вход ждёт (TXRDY защищает его от переполнения) */
            ch->pending = 0;
            ch->hdr_n = 0;
            continue;
        }
        t = ch->in_tail;
        if (t == h)
            break;
        if (ch->hdr_n == 4 && ch->stream) {   /* данные службы потоком: непрерывный кусок кольца целиком */
            unsigned n = (uint16_t)(h - t), run = CHAN_IN_RING - (t & IN_MASK), left = (unsigned)ch->len - ch->got;
            if (n > run) n = run;
            if (n > left) n = left;
            ch->cur->data(ch->cur->ctx, &ch->in[t & IN_MASK], n);
            ch->in_tail = (uint16_t)(t + n);
            ch->st_in += n;
            ch->got = (uint16_t)(ch->got + n);
            if (ch->got == ch->len)
                ch->pending = 1;
            continue;
        }
        b = ch->in[t & IN_MASK];
        ch->in_tail = (uint16_t)(t + 1);
        ch->st_in++;
        if (ch->hdr_n < 4) {
            ch->hdr[ch->hdr_n++] = b;
            if (ch->hdr_n == 4)
                frame_begin(ch);
        } else {
            if (ch->code == CH_OK)
                ch->body[ch->got] = b;
            if (++ch->got == ch->len)
                ch->pending = 1;
        }
    }
    if (ch->in_tail != t0)
        ch->seq++;                            /* место во входе -- TXRDY */
    {
        unsigned i;
        for (i = 0; i < ch->nsvc; i++)        /* события служб */
            if (ch->svcs[i].poll)
                ch->svcs[i].poll(ch->svcs[i].ctx, ch);
    }
}

void chan_init(chan_t* ch, const char* info)
{
    const sclk_t* clk = ch->clk;              /* часы звука переживают сброс карты (snd_init -- один раз) */
    memset(ch, 0, sizeof(*ch));
    ch->clk = clk;
    ch->info = info ? info : "";
    ch->ready_pending = 1;                    /* READY -- на первом chan_poll(), когда службы уже добавлены */
}
