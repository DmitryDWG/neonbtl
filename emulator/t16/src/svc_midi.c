/* svc_midi.c -- карта ARGON: служба 3 MIDI канала v3 (синтезатор General MIDI в реальном времени), см. svc_midi.h. */
#include "svc_midi.h"
#include <string.h>

#if defined(T16_FW) && !defined(T16_RAMFUNC)
#define T16_RAMFUNC __attribute__((section(".time_critical.t16")))   /* прошивка: midi_take -- из прерывания I²S, в ОЗУ */
#endif
#ifndef T16_RAMFUNC
#define T16_RAMFUNC
#endif

#define MI_FIFO_MASK (MIDI_FIFO - 1u)

static void mi_put16(uint8_t* d, unsigned v) { d[0] = (uint8_t)v; d[1] = (uint8_t)(v >> 8); }
static void mi_put32(uint8_t* d, uint32_t v) { mi_put16(d, v & 0xffffu); mi_put16(d + 2, v >> 16); }

/* ------------------------------------------------------------------ очередь (как у PLAY) */
unsigned midi_level(const midi_t* m) { return m->f_head - m->f_tail; }

static void mi_fifo_flush(midi_t* m) { m->fl_pos = m->f_head; m->fl_seq++; }

static T16_RAMFUNC void mi_fifo_sync(midi_t* m)
{
    uint32_t s = m->fl_seq;
    if (s != m->fl_done) { m->f_tail = m->fl_pos; m->fl_done = s; }
}

T16_RAMFUNC unsigned midi_take(midi_t* m, int16_t* lr, unsigned n)
{
    unsigned have, i;
    uint32_t t;
    mi_fifo_sync(m);
    t = m->f_tail;
    have = m->f_head - t;
    if (have > n) have = n;
    for (i = 0; i < have; i++, t++) {
        lr[2 * i] = m->fifo[2 * (t & MI_FIFO_MASK)];
        lr[2 * i + 1] = m->fifo[2 * (t & MI_FIFO_MASK) + 1];
    }
    m->f_tail = t;
    for (; i < n; i++) lr[2 * i] = lr[2 * i + 1] = 0;
    return have;
}

void midi_drop(midi_t* m, unsigned n)
{
    unsigned have;
    mi_fifo_sync(m);
    have = m->f_head - m->f_tail;
    m->f_tail += n < have ? n : have;
}

unsigned midi_pump(midi_t* m, unsigned lead)
{
    unsigned done = 0;
    if (!m->syn || !m->route)
        return 0;
    while (synth_voices(m->syn) > 0) {
        int16_t buf[SYNTH_BLOCK * 2];
        uint32_t h = m->f_head, tail = m->fl_seq != m->fl_done ? m->fl_pos : m->f_tail, i;
        if (h - tail + SYNTH_BLOCK > lead || h - tail + SYNTH_BLOCK > MIDI_FIFO)
            break;
        synth_render(m->syn, buf, SYNTH_BLOCK);
        for (i = 0; i < SYNTH_BLOCK; i++, h++) {
            m->fifo[2 * (h & MI_FIFO_MASK)] = buf[2 * i];
            m->fifo[2 * (h & MI_FIFO_MASK) + 1] = buf[2 * i + 1];
        }
        m->f_head = h;
        done += SYNTH_BLOCK;
    }
    return done;
}

/* ------------------------------------------------------------------ поток MIDI */
static void mi_gm_reset(midi_t* m, int hard)
{
    synth_gm_reset(m->syn, hard);
    synth_volume(m->syn, m->vol);
    m->run = m->n = 0;
}

static void mi_sysex_end(midi_t* m)        /* F0 ... F7: сбросы GM (7E 7F 09 01), GS (41 xx 42 12 40 00 7F), XG (43 1x 4C 00 00 7E) */
{
    static const uint8_t gm[4] = { 0x7E, 0x7F, 0x09, 0x01 }, gm2[4] = { 0x7E, 0x7F, 0x09, 0x03 };
    static const uint8_t gs[6] = { 0x42, 0x12, 0x40, 0x00, 0x7F, 0x00 }, xg[5] = { 0x4C, 0x00, 0x00, 0x7E, 0x00 };
    const uint8_t* b = m->sxb;
    if ((m->sxn >= 4 && b[0] == 0x7E && (!memcmp(b + 1, gm + 1, 3) || !memcmp(b + 1, gm2 + 1, 3))) ||
        (m->sxn >= 8 && b[0] == 0x41 && !memcmp(b + 2, gs, 6)) ||
        (m->sxn >= 7 && b[0] == 0x43 && (b[1] & 0xF0) == 0x10 && !memcmp(b + 2, xg, 5)))
        mi_gm_reset(m, 0);
}

static void mi_byte_in(midi_t* m, uint8_t c)
{
    if (c >= 0xF8) {                        /* реального времени: не трогают бегущий статус */
        if (c == 0xFF) mi_gm_reset(m, 0);
        return;
    }
    if (c >= 0xF0) {
        if (c == 0xF0) { m->sx = 1; m->sxn = 0; }
        else if (c == 0xF7) { if (m->sx) mi_sysex_end(m); m->sx = 0; }
        else m->sx = 0;                     /* F1..F6: общие сообщения -- данные пропускаются */
        m->run = 0;
        return;
    }
    if (c & 0x80) {
        m->sx = 0;
        m->run = c;
        m->n = 0;
        m->need = (c & 0xE0) == 0xC0 ? 1 : 2;   /* Cx, Dx -- один байт данных */
        return;
    }
    if (m->sx) { if (m->sxn < sizeof(m->sxb)) m->sxb[m->sxn++] = c; return; }
    if (!m->run) { m->skipped++; return; }
    m->d[m->n++] = c;
    if (m->n == m->need) {
        if (m->route) synth_event(m->syn, m->run, m->d[0], m->need > 1 ? m->d[1] : 0);
        m->events++;
        m->n = 0;
    }
}

void midi_bytes(midi_t* m, const uint8_t* p, unsigned n)
{
    if (!m->syn)
        return;
    while (n--)
        mi_byte_in(m, *p++);
}

/* ------------------------------------------------------------------ канал */
static int mi_begin(void* ctx, unsigned num, unsigned len)
{
    (void)ctx;
    switch (num) {
    case MI_OUT: return CH_STREAM;
    case MI_RESET: case MI_BANK: case MI_STATUS: return len == 0 ? CH_OK : CH_EARG;
    case MI_ROUTE: case MI_VOLUME: return len == 1 ? CH_OK : CH_EARG;
    default: return CH_ECMD;
    }
}

static void mi_data(void* ctx, const uint8_t* p, unsigned n) { midi_bytes((midi_t*)ctx, p, n); }

static unsigned mi_str_out(uint8_t* d, const char* s, unsigned max)
{
    unsigned n = (unsigned)strlen(s);
    if (n > max) n = max;
    d[0] = (uint8_t)n;
    memcpy(d + 1, s, n);
    return n + 1;
}

static int mi_exec(void* ctx, unsigned num, const uint8_t* b, unsigned len, uint8_t* r, unsigned* rn)
{
    midi_t* m = (midi_t*)ctx;
    (void)len;
    *rn = 0;
    if (!m->syn && num != MI_BANK) return CH_ESTATE;     /* нет банка звуков */
    switch (num) {
    case MI_OUT: return CH_OK;
    case MI_RESET: mi_gm_reset(m, 0); return CH_OK;
    case MI_ROUTE:
        if (b[0] > 1) return CH_EARG;                    /* бит 1 -- разъём MIDI: на карте его нет */
        m->route = b[0];
        if (!m->route) { synth_gm_reset(m->syn, 1); mi_fifo_flush(m); }
        return CH_OK;
    case MI_BANK: {
        const synth_bank_info_t* bi = synth_bank_info();
        unsigned n = 0;
        r[n++] = bi->source;
        mi_put16(r + n, bi->presets); n += 2;
        mi_put32(r + n, bi->size); n += 4;
        n += mi_str_out(r + n, bi->name, 47);
        *rn = n;
        return CH_OK;
    }
    case MI_VOLUME:
        if (b[0] > 100) return CH_EARG;
        m->vol = b[0];
        synth_volume(m->syn, m->vol);
        return CH_OK;
    case MI_STATUS: {
        int v = synth_voices(m->syn);
        r[0] = (uint8_t)(v > 255 ? 255 : v);
        r[1] = SYNTH_VOICES;
        mi_put32(r + 2, m->events);
        mi_put32(r + 6, m->skipped);
        *rn = 10;
        return CH_OK;
    }
    }
    return CH_ECMD;
}

/* ------------------------------------------------------------------ */
void midi_init(midi_t* m)
{
    memset(m, 0, sizeof(*m));
    m->syn = synth_new();
    midi_reset(m);
}

void midi_reset(midi_t* m)
{
    m->route = 1;
    m->vol = 100;
    m->run = m->n = m->sx = 0;
    m->events = m->skipped = 0;
    if (m->syn) mi_gm_reset(m, 1);           /* сброс карты -- как включение */
    mi_fifo_flush(m);
}

int midi_register(midi_t* m, chan_t* ch)
{
    chan_svc_t s;
    memset(&s, 0, sizeof(s));
    s.id = SVC_MIDI;
    s.ver = MIDI_VER;
    s.ctx = m;
    s.begin = mi_begin;
    s.data = mi_data;
    s.exec = mi_exec;
    return chan_add_svc(ch, &s);
}
