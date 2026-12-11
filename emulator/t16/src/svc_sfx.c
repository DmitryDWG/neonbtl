/* svc_sfx.c -- карта ARGON (Argon Card): служба 4 SFX канала v3 (эффекты для игр, поток отсчётов), см. svc_sfx.h, ADR-0215. */
#include "svc_sfx.h"
#include <string.h>
#include "t16mem.h"

#if defined(T16_FW) && !defined(T16_RAMFUNC)
#define T16_RAMFUNC __attribute__((section(".time_critical.t16")))   /* прошивка: sfx_mix -- из прерывания I²S, в ОЗУ */
#endif
#ifndef T16_RAMFUNC
#define T16_RAMFUNC
#endif
#if defined(__GNUC__)
#define SF_FENCE() __sync_synchronize()      /* данные кольца -- раньше индекса (прерывание того же ядра; DMB не мешает) */
#else
#define SF_FENCE() ((void)0)                 /* эмулятор и стенд: один поток */
#endif

#define SF_RATE 48000u
#define CQ_MASK (SFX_CQ - 1u)
#define ER_MASK (SFX_ER - 1u)
#define SR_MASK (SFX_STREAM_RING - 1u)

enum { OP_TRIG = 1, OP_STOP = 2, OP_SET = 3, OP_KILL = 4 };
enum { SL_EMPTY = 0, SL_LOADING = 1, SL_READY = 2 };

static void sf_put16(uint8_t* d, unsigned v) { d[0] = (uint8_t)v; d[1] = (uint8_t)(v >> 8); }
static void sf_put32(uint8_t* d, uint32_t v) { sf_put16(d, v & 0xffffu); sf_put16(d + 2, v >> 16); }
static uint32_t sf_get16(const uint8_t* d) { return (uint32_t)d[0] | ((uint32_t)d[1] << 8); }
static uint32_t sf_get32(const uint8_t* d) { return sf_get16(d) | (sf_get16(d + 2) << 16); }

static void gains(unsigned vol, unsigned pan, uint32_t* gl, uint32_t* gr)   /* баланс: в центре оба канала полные */
{
    unsigned l = pan <= 128 ? 256u : (255u - pan) * 2u, r = pan >= 128 ? 256u : pan * 2u;
    *gl = vol * l;
    *gr = vol * r;
}

static uint32_t step_of(unsigned rate) { return (uint32_t)(((uint64_t)rate << 16) / SF_RATE); }

static unsigned bps(unsigned fmt) { return fmt == SF_FMT_S16 ? 2u : 1u; }

/* ================================================================== потребитель (звук) */
static T16_RAMFUNC int32_t smp(const uint8_t* d, unsigned fmt, uint32_t i)
{
    switch (fmt) {
    case SF_FMT_U8: return ((int32_t)d[i] - 128) << 8;
    case SF_FMT_S8: return (int32_t)(int8_t)d[i] << 8;
    default: return (int16_t)(d[2 * i] | (d[2 * i + 1] << 8));
    }
}

static T16_RAMFUNC void v_end(sfx_t* s, unsigned n, unsigned reason, uint32_t k)
{
    sfx_voice_t* v = &s->v[n];
    if (!v->on) return;
    v->on = 0;
    s->active = (uint16_t)(s->active & ~(1u << n));
    if (v->flags & 1) {
        uint32_t h = s->er_head;
        if (h - s->er_tail < SFX_ER) {
            sfx_end_t* e = &s->er[h & ER_MASK];
            e->voice = (uint8_t)n; e->slot = v->slot; e->reason = (uint8_t)reason; e->k = k;
            SF_FENCE();
            s->er_head = h + 1;
        }
    }
    SF_FENCE();
    s->vend[n] = v->seq;
}

static T16_RAMFUNC void v_stop(sfx_t* s, unsigned n, unsigned reason, uint32_t k0)
{
    sfx_voice_t* v = &s->v[n];
    if (!v->on || v->ramp) return;
    if (!sclk_ge(k0, v->start_k)) { v_end(s, n, reason, k0); return; }   /* ещё не зазвучал */
    v->ramp = SFX_RAMP;
    v->end_reason = (uint8_t)reason;
}

static T16_RAMFUNC void apply(sfx_t* s, const sfx_cmd_t* c, uint32_t k0)
{
    unsigned n;
    switch (c->op) {
    case OP_TRIG: {
        sfx_voice_t* v = &s->v[c->voice];
        uint32_t gl, gr;
        v_end(s, c->voice, SF_END_STEAL, k0);
        v->data = c->data; v->frames = c->frames; v->ls = c->ls; v->ll = c->ll; v->fmt = c->fmt;
        v->pos = 0; v->frac = 0; v->step = c->step;
        v->start_k = c->has_at && sclk_ge(c->at, k0) ? c->at : k0;
        v->seq = c->seq; v->slot = c->slot; v->flags = c->flags; v->ramp = 0; v->vol = c->vol; v->pan = c->pan;
        gains(c->vol, c->pan, &gl, &gr);
        v->gl = (uint16_t)gl; v->gr = (uint16_t)gr;
        v->on = 1;
        s->active = (uint16_t)(s->active | (1u << c->voice));
        break;
    }
    case OP_STOP:
        for (n = 0; n < SFX_VOICES; n++)
            if (c->voice == SFX_ANY || c->voice == n) v_stop(s, n, SF_END_STOP, k0);
        break;
    case OP_SET: {
        sfx_voice_t* v = &s->v[c->voice];
        uint32_t gl, gr;
        if (!v->on || v->seq != c->seq) break;               /* голос уже другой -- не трогать */
        gains(c->vol, c->pan, &gl, &gr);
        v->gl = (uint16_t)gl; v->gr = (uint16_t)gr; v->vol = c->vol; v->pan = c->pan;
        if (c->step) v->step = c->step;
        break;
    }
    case OP_KILL:
        for (n = 0; n < SFX_VOICES; n++)
            if (s->v[n].on && s->v[n].data == c->data) v_end(s, n, SF_END_FREE, k0);
        break;
    }
}

static T16_RAMFUNC void mix_voice(sfx_t* s, unsigned n, int32_t* acc, unsigned cnt, uint32_t k0, uint32_t mv)
{
    sfx_voice_t* v = &s->v[n];
    unsigned i = 0;
    const uint8_t* d = v->data;
    uint32_t lim = v->ll ? v->ls + v->ll : v->frames;
    if (!sclk_ge(k0 + cnt - 1, v->start_k)) return;          /* весь кусок -- раньше начала */
    if (!sclk_ge(k0, v->start_k)) i = v->start_k - k0;
    for (; i < cnt; i++) {
        uint32_t p = v->pos, q = p + 1;
        int32_t a = smp(d, v->fmt, p), b, x, gl = v->gl, gr = v->gr;
        if (q >= lim) q = v->ll ? v->ls : p;
        b = smp(d, v->fmt, q);
        x = a + (int32_t)(((int64_t)(b - a) * (int32_t)v->frac) >> 16);
        if (v->ramp) { gl = gl * v->ramp / SFX_RAMP; gr = gr * v->ramp / SFX_RAMP; }
        acc[2 * i] += (int32_t)((((int64_t)x * gl) >> 16) * (int32_t)mv >> 8);
        acc[2 * i + 1] += (int32_t)((((int64_t)x * gr) >> 16) * (int32_t)mv >> 8);
        v->frac += v->step;
        v->pos += v->frac >> 16;
        v->frac &= 0xffffu;
        if (v->ll) { while (v->pos >= lim) v->pos -= v->ll; }
        else if (v->pos >= v->frames) { v_end(s, n, SF_END_DONE, k0 + i + 1); return; }
        if (v->ramp && --v->ramp == 0) { v_end(s, n, v->end_reason, k0 + i + 1); return; }
    }
}

static T16_RAMFUNC int s_next(sfx_t* s, int32_t* out)       /* очередной отсчёт потока; 0 -- нет данных */
{
    uint32_t t = s->s_tail, h = s->s_head;
    unsigned fmt = s->s_fmtv;
    if (fmt == SF_FMT_S16) {
        if (h - t < 2) return 0;
        *out = (int16_t)(s->sring[t & SR_MASK] | (s->sring[(t + 1) & SR_MASK] << 8));
        t += 2;
    } else {
        if (h == t) return 0;
        *out = fmt == SF_FMT_U8 ? ((int32_t)s->sring[t & SR_MASK] - 128) << 8 : (int32_t)(int8_t)s->sring[t & SR_MASK] << 8;
        t += 1;
    }
    SF_FENCE();
    s->s_tail = t;
    return 1;
}

static T16_RAMFUNC void mix_stream(sfx_t* s, int32_t* acc, unsigned cnt, uint32_t mv)
{
    uint32_t step = s->s_step, gl = s->s_gl, gr = s->s_gr;
    unsigned i;
    if (!step) return;
    for (i = 0; i < cnt; i++) {
        int32_t x = s->s_prev + (int32_t)(((int64_t)(s->s_cur - s->s_prev) * (int32_t)s->s_frac) >> 16);
        acc[2 * i] += (int32_t)((((int64_t)x * gl) >> 16) * (int32_t)mv >> 8);
        acc[2 * i + 1] += (int32_t)((((int64_t)x * gr) >> 16) * (int32_t)mv >> 8);
        s->s_frac += step;
        while (s->s_frac >= 0x10000u) {
            int32_t y;
            s->s_frac -= 0x10000u;
            s->s_prev = s->s_cur;
            if (s_next(s, &y)) s->s_cur = y;
            else { s->s_under++; s->s_cur = s->s_prev; }
        }
    }
}

T16_RAMFUNC void sfx_mix(sfx_t* s, int32_t* acc, unsigned n, uint32_t k0)
{
    uint32_t t = s->cq_tail, mv = s->mvol;
    unsigned i;
    while (t != s->cq_head) {
        SF_FENCE();
        apply(s, &s->cq[t & CQ_MASK], k0);
        t++;
        SF_FENCE();
        s->cq_tail = t;
    }
    if (s->active)
        for (i = 0; i < SFX_VOICES; i++)
            if (s->v[i].on) mix_voice(s, i, acc, n, k0, mv);
    mix_stream(s, acc, n, mv);
}

/* ================================================================== ядро 0 */
static int cq_push(sfx_t* s, const sfx_cmd_t* c)            /* 0 -- кольцо полно */
{
    uint32_t h = s->cq_head;
    if (h - s->cq_tail >= SFX_CQ) return 0;
    s->cq[h & CQ_MASK] = *c;
    SF_FENCE();
    s->cq_head = h + 1;
    return 1;
}

static int cq_room(const sfx_t* s) { return s->cq_head - s->cq_tail < SFX_CQ; }

static void grave_collect(sfx_t* s)                         /* буферы, которые звук уже точно не читает */
{
    unsigned i;
    for (i = 0; i < SFX_GRAVE; i++)
        if (s->grave[i].buf && sclk_ge(s->cq_tail, s->grave[i].seq)) {
            t16mem_free(s->grave[i].buf);
            s->grave[i].buf = 0;
        }
}

/* слот -> пусто; буфер, если его могли читать голоса, -- в «могилу» до исполнения KILL. 0 -- некуда (повторить позже) */
static int slot_drop(sfx_t* s, unsigned k)
{
    sfx_slot_t* sl = &s->slots[k];
    unsigned i;
    if (!sl->buf) { sl->state = SL_EMPTY; return 1; }
    if (sl->state != SL_READY) {                             /* недогруженный голосам не давали */
        t16mem_free(sl->buf);
    } else {
        sfx_cmd_t c;
        grave_collect(s);
        for (i = 0; i < SFX_GRAVE && s->grave[i].buf; i++) { }
        if (i == SFX_GRAVE || !cq_room(s)) return 0;
        memset(&c, 0, sizeof(c));
        c.op = OP_KILL;
        c.data = sl->buf;
        cq_push(s, &c);
        s->grave[i].buf = sl->buf;
        s->grave[i].seq = s->cq_head;                        /* свободен, когда cq_tail дойдёт сюда */
    }
    if ((int)k == s->load) s->load = -1;
    memset(sl, 0, sizeof(*sl));
    return 1;
}

static int voice_free(const sfx_t* s, unsigned v) { return s->vend[v] == s->vtrig[v]; }

static int sf_begin(void* ctx, unsigned num, unsigned len)
{
    (void)ctx;
    switch (num) {
    case SF_STATUS: return len == 0 ? CH_OK : CH_EARG;
    case SF_LOAD: return len == 16 ? CH_OK : CH_EARG;
    case SF_DATA: return CH_STREAM;
    case SF_TRIG: return len == 7 || len == 11 ? CH_OK : CH_EARG;
    case SF_STOP: case SF_VOLUME: case SF_FREE: return len == 1 ? CH_OK : CH_EARG;
    case SF_SET: return len == 5 ? CH_OK : CH_EARG;
    case SF_SCFG: return len == 5 ? CH_OK : CH_EARG;
    case SF_STREAM: return len <= SFX_STREAM_MAX ? CH_OK : CH_EARG;
    default: return CH_ECMD;
    }
}

static void sf_data(void* ctx, const uint8_t* d, unsigned n)
{
    sfx_t* s = (sfx_t*)ctx;
    sfx_slot_t* sl;
    if (s->load < 0 || s->ovf) { s->ovf = 1; return; }
    sl = &s->slots[s->load];
    if (n > sl->size - sl->got) { s->ovf = 1; return; }
    memcpy(sl->buf + sl->got, d, n);
    sl->got += n;
}

static int sf_exec(void* ctx, unsigned num, const uint8_t* b, unsigned len, uint8_t* r, unsigned* rn)
{
    sfx_t* s = (sfx_t*)ctx;
    *rn = 0;
    switch (num) {
    case SF_STATUS: {
        t16mem_stat_t ms;
        uint32_t lvl = s->s_head - s->s_tail;
        t16mem_stat(&ms);
        r[0] = SFX_VOICES; r[1] = SFX_SLOTS;
        sf_put16(r + 2, s->active);
        r[4] = s->vol;
        r[5] = s->s_rate ? 1 : 0;
        sf_put16(r + 6, lvl > 0xffffu ? 0xffffu : lvl);
        sf_put16(r + 8, s->s_under > 0xffffu ? 0xffffu : s->s_under);
        sf_put32(r + 10, sclk_now(s->clk));
        sf_put32(r + 14, ms.big_size ? ms.big_size - ms.big_used : 0);
        *rn = 18;
        return CH_OK;
    }
    case SF_LOAD: {
        unsigned k = b[0], fmt = b[1], rate = sf_get16(b + 2);
        uint32_t size = sf_get32(b + 4), ls = sf_get32(b + 8), ll = sf_get32(b + 12), frames;
        sfx_slot_t* sl;
        if (k >= SFX_SLOTS || fmt > SF_FMT_S16 || rate == 0 || size == 0 || size % bps(fmt)) return CH_EARG;
        frames = size / bps(fmt);
        if (ll && (ls >= frames || ll > frames - ls)) return CH_EARG;
        if (s->load >= 0 && s->load != (int)k && !slot_drop(s, (unsigned)s->load)) return CH_WAIT;   /* недогруженный прежний */
        if (!slot_drop(s, k)) return CH_WAIT;                /* голоса слота ещё читают старый буфер */
        sl = &s->slots[k];
        sl->buf = (uint8_t*)t16mem_big_alloc(size);
        if (!sl->buf) return CH_ENOMEM;
        sl->size = size; sl->got = 0; sl->frames = frames; sl->ls = ls; sl->ll = ll; sl->rate = (uint16_t)rate; sl->fmt = (uint8_t)fmt;
        sl->state = SL_LOADING;
        s->load = (int)k;
        s->ovf = 0;
        return CH_OK;
    }
    case SF_DATA: {
        sfx_slot_t* sl;
        if (s->load < 0) { s->ovf = 0; return CH_ESTATE; }
        if (s->ovf) return CH_EARG;
        sl = &s->slots[s->load];
        if (sl->got == sl->size) { sl->state = SL_READY; s->load = -1; }
        return CH_OK;
    }
    case SF_TRIG: {
        unsigned k = b[0], v = b[1], rate = sf_get16(b + 4), i;
        sfx_slot_t* sl;
        sfx_cmd_t c;
        if (k >= SFX_SLOTS || (v >= SFX_VOICES && v != SFX_ANY)) return CH_EARG;
        sl = &s->slots[k];
        if (sl->state != SL_READY) return CH_ENOENT;
        if (!cq_room(s)) return CH_WAIT;
        if (v == SFX_ANY) {                                  /* свободный, иначе -- запущенный раньше всех */
            uint32_t now = sclk_now(s->clk), age = 0;
            for (i = 0; i < SFX_VOICES && !voice_free(s, i); i++) { }
            if (i < SFX_VOICES) v = i;
            else
                for (v = 0, i = 0; i < SFX_VOICES; i++)
                    if (now - s->vtk[i] >= age) { age = now - s->vtk[i]; v = i; }
        }
        memset(&c, 0, sizeof(c));
        c.op = OP_TRIG; c.voice = (uint8_t)v; c.slot = (uint8_t)k; c.vol = b[2]; c.pan = b[3]; c.flags = b[6] & 1;
        c.data = sl->buf; c.frames = sl->frames; c.ls = sl->ls; c.ll = sl->ll; c.fmt = sl->fmt;
        c.step = step_of(rate ? rate : sl->rate);
        if (len == 11) { c.has_at = 1; c.at = sf_get32(b + 7); }
        c.seq = ++s->seq;
        s->vtrig[v] = c.seq;
        s->vtk[v] = c.has_at ? c.at : sclk_now(s->clk);
        cq_push(s, &c);
        r[0] = (uint8_t)v;
        *rn = 1;
        return CH_OK;
    }
    case SF_STOP: {
        sfx_cmd_t c;
        if (b[0] >= SFX_VOICES && b[0] != SFX_ANY) return CH_EARG;
        if (!cq_room(s)) return CH_WAIT;
        memset(&c, 0, sizeof(c));
        c.op = OP_STOP; c.voice = b[0];
        cq_push(s, &c);
        return CH_OK;
    }
    case SF_VOLUME:
        if (b[0] > 100) return CH_EARG;
        s->vol = b[0];
        s->mvol = (uint32_t)b[0] * 256u / 100u;
        return CH_OK;
    case SF_SET: {
        sfx_cmd_t c;
        unsigned rate = sf_get16(b + 3);
        if (b[0] >= SFX_VOICES) return CH_EARG;
        if (voice_free(s, b[0])) return CH_ESTATE;
        if (!cq_room(s)) return CH_WAIT;
        memset(&c, 0, sizeof(c));
        c.op = OP_SET; c.voice = b[0]; c.vol = b[1]; c.pan = b[2]; c.step = rate ? step_of(rate) : 0; c.seq = s->vtrig[b[0]];
        cq_push(s, &c);
        return CH_OK;
    }
    case SF_FREE: {
        unsigned k;
        if (b[0] >= SFX_SLOTS && b[0] != SFX_ANY) return CH_EARG;
        for (k = 0; k < SFX_SLOTS; k++)
            if ((b[0] == SFX_ANY || b[0] == k) && !slot_drop(s, k)) return CH_WAIT;
        return CH_OK;
    }
    case SF_SCFG: {
        unsigned rate = sf_get16(b), fmt = b[2];
        uint32_t gl, gr;
        if (fmt > SF_FMT_S16) return CH_EARG;
        /* выключить, очистить, включить. Потребитель (прерывание I²S) работает на том же ядре 0 и прерывает ядро 0 целиком:
         * при s_step = 0 он поток не трогает, так что очередь и состояние здесь можно менять напрямую */
        s->s_step = 0;
        SF_FENCE();
        s->s_tail = s->s_head;
        s->s_prev = s->s_cur = 0;
        s->s_frac = 0;
        s->s_rate = (uint16_t)rate; s->s_fmt = (uint8_t)fmt; s->s_vol = b[3]; s->s_pan = b[4];
        gains(b[3], b[4], &gl, &gr);
        s->s_gl = gl; s->s_gr = gr;
        s->s_fmtv = (uint8_t)fmt;
        s->s_under = 0;
        SF_FENCE();
        s->s_step = rate ? step_of(rate) : 0;
        return CH_OK;
    }
    case SF_STREAM: {
        uint32_t h = s->s_head, i;
        if (!s->s_rate) return CH_ESTATE;
        if (SFX_STREAM_RING - (h - s->s_tail) < len) return CH_WAIT;
        for (i = 0; i < len; i++) s->sring[(h + i) & SR_MASK] = b[i];
        SF_FENCE();
        s->s_head = h + len;
        return CH_OK;
    }
    }
    return CH_ECMD;
}

void sfx_events(sfx_t* s, chan_t* ch)
{
    uint32_t now;
    unsigned i;
    grave_collect(s);
    while (s->er_tail != s->er_head && s->evn < SFX_ER) {   /* окончания -- в очередь ожидания часов */
        SF_FENCE();
        s->evq[s->evn++] = s->er[s->er_tail & ER_MASK];
        s->er_tail++;
    }
    if (!s->evn) return;
    now = sclk_now(s->clk);
    for (i = 0; i < s->evn;) {
        const sfx_end_t* e = &s->evq[i];
        uint8_t d[7];
        if (!sclk_ge(now, e->k)) { i++; continue; }
        d[0] = e->voice; d[1] = e->slot; d[2] = e->reason; sf_put32(d + 3, e->k);
        if (!chan_event(ch, SVC_SFX, SF_EV_END, d, 7)) return;   /* данные: ждать места, не терять */
        memmove(&s->evq[i], &s->evq[i + 1], (s->evn - i - 1) * sizeof(s->evq[0]));
        s->evn--;
    }
}

static void sf_poll(void* ctx, chan_t* ch) { sfx_events((sfx_t*)ctx, ch); }

void sfx_init(sfx_t* s)
{
    memset(s, 0, sizeof(*s));
    s->load = -1;
    s->vol = 100;
    s->mvol = 256;
}

void sfx_reset(sfx_t* s)
{
    unsigned k, i;
    const sclk_t* clk = s->clk;
    for (k = 0; k < SFX_SLOTS; k++)                          /* буферы -- после остановки голосов */
        if (s->slots[k].buf) t16mem_free(s->slots[k].buf);
    for (i = 0; i < SFX_GRAVE; i++)
        if (s->grave[i].buf) t16mem_free(s->grave[i].buf);
    /* голоса и кольца -- заново (вызывается, когда звук не берёт кадры из службы: включение / сброс карты) */
    sfx_init(s);
    s->clk = clk;
}

int sfx_register(sfx_t* s, chan_t* ch)
{
    chan_svc_t c;
    memset(&c, 0, sizeof(c));
    c.id = SVC_SFX;
    c.ver = SFX_VER;
    c.ctx = s;
    c.begin = sf_begin;
    c.data = sf_data;
    c.exec = sf_exec;
    c.poll = sf_poll;
    return chan_add_svc(ch, &c);
}
