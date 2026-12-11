/* svc_play.c -- карта ARGON: служба 2 PLAY канала v3 (проигрыватель модулей на libxmp), см. svc_play.h. */
#include "svc_play.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "xmp_peaks.h"
#include "t16mem.h"                            /* файл и модуль -- в большой области (PSRAM), см. t16mem.h */
#include "../third_party/tsf/tml.h"            /* MIDI-файлы: только объявления (реализация -- tsf_all.c) */

#if defined(T16_FW) && !defined(T16_RAMFUNC)
#define T16_RAMFUNC __attribute__((section(".time_critical.t16")))   /* прошивка: play_take -- из прерывания I²S, в ОЗУ */
#endif
#ifndef T16_RAMFUNC
#define T16_RAMFUNC
#endif

#define FIFO_MASK (PLAY_FIFO - 1u)
#define CHUNK 256u                          /* кадров за один вызов libxmp: ядро 0 не занято надолго */
#define T16_FX_MARK 0xd0                    /* = FX_T16_MARK в third_party/libxmp/src/effects.h: маркер (E8x MOD/XM, S2x S3M/IT) */
#define LOG_MASK (PLAY_LOG - 1u)
#define EVQ_MASK (PLAY_EVQ - 1u)

#ifdef T16_DBG_DUMP
uint8_t* g_dbg_file;
uint32_t g_dbg_size;
#endif
static xmp_context X(const play_t* p) { return (xmp_context)p->xmp; }

static void pl_put16(uint8_t* d, unsigned v) { d[0] = (uint8_t)v; d[1] = (uint8_t)(v >> 8); }
static void pl_put32(uint8_t* d, uint32_t v) { pl_put16(d, v & 0xffffu); pl_put16(d + 2, v >> 16); }

/* ------------------------------------------------------------------ FIFO */
unsigned play_level(const play_t* p) { return p->f_head - p->f_tail; }

static void fifo_flush(play_t* p)          /* ядро 0: всё, что в FIFO, -- выбросить (делает потребитель) */
{
    p->fl_pos = p->f_head;
    p->fl_seq++;
}

static T16_RAMFUNC void fifo_sync(play_t* p)   /* потребитель */
{
    uint32_t s = p->fl_seq;
    if (s != p->fl_done) { p->f_tail = p->fl_pos; p->fl_done = s; }
}

T16_RAMFUNC unsigned play_take(play_t* p, int16_t* lr, unsigned n, uint32_t k0)
{
    unsigned have, i;
    uint32_t t;
    fifo_sync(p);
    t = p->f_tail;
    if (k0 == PLAY_K_SELF) k0 = p->k_self;   /* без часов: свой счёт взятых кадров */
    p->k_self = k0 + n;
    p->k_off = k0 - t;                       /* кадр FIFO t берётся как кадр часов k0 */
    have = p->f_head - t;
    if (have > n) have = n;
    if (p->state == PS_PLAYING) {
        p->pcm_requested += n;
        p->pcm_missing += n - have;
    }
    for (i = 0; i < have; i++, t++) {
        lr[2 * i] = p->fifo[2 * (t & FIFO_MASK)];
        lr[2 * i + 1] = p->fifo[2 * (t & FIFO_MASK) + 1];
    }
    p->f_tail = t;
    for (; i < n; i++) lr[2 * i] = lr[2 * i + 1] = 0;
    return have;
}

void play_drop(play_t* p, unsigned n)
{
    unsigned have;
    fifo_sync(p);
    have = p->f_head - p->f_tail;
    p->f_tail += n < have ? n : have;
}

/* ------------------------------------------------------------------ v2: что слышно (журнал тиков, часы) */
static uint32_t heard_idx(const play_t* p)  /* номер кадра FIFO, который выходит из ЦАП сейчас */
{
    uint32_t h = p->clk ? sclk_now(p->clk) - p->k_off : p->f_tail;
    return sclk_ge(p->f_head, h) ? h : p->f_head;
}

static const play_tick_t* heard_tick(const play_t* p)   /* последний тик, начало которого уже слышно; 0 -- журнал пуст */
{
    uint32_t hi = heard_idx(p), i, n = p->log_n < PLAY_LOG ? p->log_n : PLAY_LOG;
    const play_tick_t* e = 0;
    for (i = 1; i <= n; i++) {
        e = &p->log[(p->log_n - i) & LOG_MASK];
        if (sclk_ge(hi, e->h)) return e;
    }
    return e;                                /* ничего ещё не слышно -- самый ранний из журнала */
}

static void sync_reset(play_t* p)            /* FIFO сброшен: журнал и ждущие события -- тоже */
{
    p->log_n = 0;
    p->vu_from = p->f_head;
    p->mid_peak_blocks = 0;
    memset(p->mid_peaks, 0, sizeof(p->mid_peaks));
    p->ev_tail = p->ev_head;
}

static void ev_put(play_t* p, uint32_t h, unsigned num, const uint8_t* d, unsigned n)
{
    play_ev_t* e;
    if (p->ev_head - p->ev_tail >= PLAY_EVQ) { p->ev_lost++; return; }
    e = &p->evq[p->ev_head & EVQ_MASK];
    e->h = h; e->num = (uint8_t)num; e->n = (uint8_t)n;
    memcpy(e->d, d, n);
    p->ev_head++;
}

static void tick_start(play_t* p, const struct xmp_frame_info* fi, uint32_t h, const uint8_t* peaks)   /* новый тик libxmp начнётся с кадра FIFO h */
{
    play_tick_t* e = &p->log[p->log_n & LOG_MASK];
    e->h = h;
    e->time = fi->time > fi->frame_time / 1000 ? (uint32_t)(fi->time - fi->frame_time / 1000) : 0;   /* fi.time -- конец тика */
    e->pos = (uint8_t)fi->pos; e->row = (uint8_t)fi->row; e->pat = (uint8_t)fi->pattern;
    e->speed = (uint8_t)fi->speed; e->bpm = (uint8_t)fi->bpm;
    memcpy(e->vu, peaks, sizeof(e->vu));
    p->log_n++;
    if (fi->frame != 0 || !(p->wflags & (PW_ROW | PW_MARK)))
        return;
    if (p->wflags & PW_ROW) {                /* ROW: позиция, строка, паттерн, скорость, темп */
        uint8_t d[5];
        d[0] = e->pos; d[1] = e->row; d[2] = e->pat; d[3] = e->speed; d[4] = e->bpm;
        ev_put(p, h, PL_EV_ROW, d, 5);
    }
    if (p->wflags & PW_MARK) {               /* MARK: маркеры строки по каналам */
        struct xmp_module_info mi;
        const struct xmp_module* m;
        int c;
        xmp_get_module_info(X(p), &mi);
        m = mi.mod;
        if (!m || fi->pattern < 0 || fi->pattern >= m->pat) return;
        for (c = 0; c < m->chn; c++) {
            const struct xmp_track* tr = m->xxt[m->xxp[fi->pattern]->index[c]];
            const struct xmp_event* ev;
            if (fi->row >= tr->rows) continue;
            ev = &tr->event[fi->row];
            if (ev->fxt == T16_FX_MARK || ev->f2t == T16_FX_MARK) {
                uint8_t d[4];
                d[0] = ev->fxt == T16_FX_MARK ? ev->fxp : ev->f2p; d[1] = (uint8_t)c; d[2] = e->pos; d[3] = e->row;
                ev_put(p, h, PL_EV_MARK, d, 4);
            }
        }
    }
}

/* как xmp_play_buffer (то же число вызовов libxmp и те же кадры), но по тикам: начало каждого тика -- в журнал */
static int mod_take(play_t* p, int16_t* buf, unsigned n, uint32_t h0)
{
    unsigned filled = 0;
    int loop = p->loop ? 0 : 1;
    while (filled < n) {
        unsigned k;
        if (p->tb_used == p->tb_n) {
            struct xmp_frame_info fi;
            uint8_t peaks[PLAY_VU_MAX] = {0};
            int ret = t16_xmp_frame(X(p), p->watch ? peaks : NULL);
            xmp_get_frame_info(X(p), &fi);
            if (ret < 0 || (loop > 0 && fi.loop_count >= loop)) {
                if (filled == 0) { p->tb_used = p->tb_n = 0; memset(buf, 0, n * 4); return -1; }
                memset(buf + 2 * filled, 0, (n - filled) * 4);
                return 0;
            }
            p->tb = (const int16_t*)fi.buffer;
            p->tb_n = (uint32_t)fi.buffer_size / 4u;
            p->tb_used = 0;
            tick_start(p, &fi, h0 + filled, peaks);
        }
        k = n - filled;
        if (k > p->tb_n - p->tb_used) k = p->tb_n - p->tb_used;
        memcpy(buf + 2 * filled, p->tb + 2 * p->tb_used, k * 4);
        p->tb_used += k;
        filled += k;
    }
    return 0;
}

/* ------------------------------------------------------------------ MIDI-файл */
static uint32_t mid_ms(const play_t* p) { return (uint32_t)((uint64_t)p->mframe * 1000u / PLAY_RATE); }
static int muted(const play_t* p, unsigned ch) { return (p->mute[ch >> 3] >> (ch & 7)) & 1; }

static void mid_msg(play_t* p, const tml_message* m, int notes)   /* событие файла -> синтезатор; notes = 0 -- перемотка */
{
    unsigned ch = m->channel & 15;
    uint8_t k = (uint8_t)m->key, v = (uint8_t)m->velocity;
    switch (m->type) {
    case TML_NOTE_ON:
        if (!notes || muted(p, ch)) break;
        synth_event(p->syn, (uint8_t)(0x90 | ch), k, v);
        break;
    case TML_NOTE_OFF:
        synth_event(p->syn, (uint8_t)(0x80 | ch), k, 0);
        break;
    case TML_CONTROL_CHANGE: synth_event(p->syn, (uint8_t)(0xB0 | ch), (uint8_t)m->control, (uint8_t)m->control_value); break;
    case TML_PROGRAM_CHANGE: synth_event(p->syn, (uint8_t)(0xC0 | ch), (uint8_t)m->program, 0); break;
    case TML_PITCH_BEND: synth_event(p->syn, (uint8_t)(0xE0 | ch), m->pitch_bend & 127, (m->pitch_bend >> 7) & 127); break;
    case TML_SET_TEMPO: {
        int us = tml_get_tempo_value((tml_message*)m);
        unsigned bpm = us > 0 ? (unsigned)(60000000 / us) : 0;
        p->mbpm = (uint8_t)(bpm > 255 ? 255 : bpm);
        break;
    }
    default: break;
    }
}

static void mid_mute(play_t* p)
{
    unsigned ch;
    for (ch = 0; ch < 16; ch++)
        if (muted(p, ch)) synth_channel_off(p->syn, (int)ch);
}

static void mid_seek(play_t* p, uint32_t ms)            /* сначала -- контроллеры, программы, темп до точки, без нот */
{
    const tml_message* m;
    synth_gm_reset(p->syn, 1);
    synth_volume(p->syn, p->vol);
    p->mbpm = 120;
    for (m = (const tml_message*)p->mid; m && m->time < ms; m = m->next)
        mid_msg(p, m, 0);
    p->mcur = (void*)m;
    p->mframe = (uint32_t)((uint64_t)ms * PLAY_RATE / 1000u);
    p->mblk_n = SYNTH_BLOCK;
}

static int mid_block(play_t* p, uint32_t h)                          /* следующий блок; 0 -- файл кончился */
{
    uint32_t t = mid_ms(p);
    const tml_message* m = (const tml_message*)p->mcur;
    if (!m && t >= p->mlen_ms && (synth_voices(p->syn) == 0 || t >= p->mlen_ms + 3000u))
        return 0;                                        /* отзвучало (или 3 с после последнего события) */
    for (; m && m->time <= t; m = m->next)
        mid_msg(p, m, 1);
    p->mcur = (void*)m;
    if (p->watch) {
        synth_render_peaks(p->syn, p->mblk, p->mid_peaks);
        if (++p->mid_peak_blocks == 8) {
            play_tick_t *e = &p->log[p->log_n++ & LOG_MASK];
            e->h = h + SYNTH_BLOCK - 1;
            memcpy(e->vu, p->mid_peaks, sizeof(p->mid_peaks));
            memset(p->mid_peaks, 0, sizeof(p->mid_peaks));
            p->mid_peak_blocks = 0;
        }
    } else
        synth_render(p->syn, p->mblk, SYNTH_BLOCK);
    p->mframe += SYNTH_BLOCK;
    p->mblk_n = 0;
    return 1;
}

static int mid_take(play_t* p, int16_t* buf, unsigned n)  /* n кадров в buf; -1 -- конец (без повтора) */
{
    unsigned i = 0;
    while (i < n) {
        unsigned k;
        if (p->mblk_n >= SYNTH_BLOCK && !mid_block(p, p->f_head + i)) {
            if (!p->loop) { memset(buf + 2 * i, 0, (n - i) * 4); return -1; }
            mid_seek(p, 0);                              /* повтор */
            mid_mute(p);
            continue;
        }
        k = SYNTH_BLOCK - p->mblk_n;
        if (k > n - i) k = n - i;
        memcpy(buf + 2 * i, p->mblk + 2 * p->mblk_n, k * 4);
        p->mblk_n = (uint8_t)(p->mblk_n + k);
        i += k;
    }
    return 0;
}

unsigned play_pump(play_t* p, unsigned max_frames)
{
    unsigned done = 0;
    while (p->state == PS_PLAYING && done < max_frames) {
        int16_t buf[CHUNK * 2];
        uint32_t h = p->f_head, free_ = PLAY_FIFO - (h - (p->fl_seq != p->fl_done ? p->fl_pos : p->f_tail));
        unsigned n = max_frames - done, i;
        int r;
        if (n > CHUNK) n = CHUNK;
        if (n > free_) n = free_;
        if (n == 0)
            break;
        if (p->kind == PK_MIDI)
            r = mid_take(p, buf, n) < 0 ? -XMP_END : 0;
        else
            r = mod_take(p, buf, n, h);
        for (i = 0; i < n; i++, h++) {
            p->fifo[2 * (h & FIFO_MASK)] = buf[2 * i];
            p->fifo[2 * (h & FIFO_MASK) + 1] = buf[2 * i + 1];
        }
        p->f_head = h;
        done += n;
        p->frames += n;
        if (p->watch && p->frames >= p->watch_next) {
            p->state_due = 1;
            p->watch_next = p->frames + (uint32_t)p->watch * PLAY_TICK;
        }
        if (r == -XMP_END) {                  /* модуль кончился (без повтора): дальше FIFO доигрывает хвост */
            p->state = PS_END;
            p->end_pending = 1;
        }
    }
    return done;
}

/* ------------------------------------------------------------------ модуль */
static void stop_player(play_t* p)
{
    sync_reset(p);
    if (p->started) {
        if (p->kind == PK_MIDI) synth_gm_reset(p->syn, 1);
        else xmp_end_player(X(p));
        p->started = 0;
    }
    fifo_flush(p);
}

static void unload(play_t* p)
{
    stop_player(p);
    if (p->state >= PS_READY) {
        if (p->kind == PK_MIDI) tml_free((tml_message*)p->mid);
        else xmp_release_module(X(p));
    }
    p->kind = PK_NONE;
    p->mid = p->mcur = 0;
    if (p->file) { t16mem_free(p->file); p->file = 0; }
    p->state = PS_EMPTY;
    p->size = p->got = 0;
    p->chn = 0;
    p->len = 0;
}

static void apply_settings(play_t* p)
{
    unsigned i;
    static const int interp[3] = { XMP_INTERP_NEAREST, XMP_INTERP_LINEAR, XMP_INTERP_SPLINE };
    if (p->kind == PK_MIDI) {                            /* интерполяция у TSF одна -- линейная */
        synth_volume(p->syn, p->vol);
        mid_mute(p);
        return;
    }
    xmp_set_player(X(p), XMP_PLAYER_INTERP, interp[p->interp]);
    xmp_set_player(X(p), XMP_PLAYER_VOLUME, p->vol);
    for (i = 0; i < 64; i++)
        xmp_channel_mute(X(p), (int)i, (p->mute[i >> 3] >> (i & 7)) & 1);
}

static uint32_t mid_heard_ms(const play_t* p)            /* MIDI-файл: время кадра, который слышен */
{
    uint32_t w = p->mframe - SYNTH_BLOCK + p->mblk_n, back = p->f_head - heard_idx(p);
    if (p->mblk_n >= SYNTH_BLOCK) w = p->mframe;         /* блок отдан целиком (или перемотка) */
    w = back < w ? w - back : 0;
    return (uint32_t)((uint64_t)w * 1000u / PLAY_RATE);
}

/* Peak since the previous report, using only entries reached by the DAC.
 * Include the current tick when two reports fall within the same tick. */
static unsigned state_peaks(play_t* p, uint8_t* out)
{
    unsigned count = p->chn < PLAY_VU_MAX ? p->chn : PLAY_VU_MAX;
    uint32_t h = heard_idx(p), n = p->log_n < PLAY_LOG ? p->log_n : PLAY_LOG;
    unsigned j, ch;
    int current = 1;
    memset(out, 0, count);
    if (p->state == PS_PLAYING || (p->state == PS_END && h != p->f_head)) {
        for (j = 0; j < n; j++) {
            const play_tick_t* e = &p->log[(p->log_n - 1 - j) & LOG_MASK];
            if (!sclk_ge(h, e->h)) continue;
            if (!current && sclk_ge(p->vu_from, e->h)) break;
            for (ch = 0; ch < count; ch++)
                if (e->vu[ch] > out[ch]) out[ch] = e->vu[ch];
            current = 0;
        }
    }
    p->vu_from = h;
    return count;
}

static unsigned state_data(play_t* p, uint8_t* d, int vu)   /* состояние, позиция, строка, паттерн, скорость, темп, каналы, VU */
{
    struct xmp_frame_info fi;
    const play_tick_t* e;
    unsigned n = 7;
    memset(d, 0, 7);
    d[0] = p->state;
    d[6] = p->chn;
    if (p->started && p->kind == PK_MIDI) {               /* MIDI: позиция, секунда, минута, голосов, темп */
        uint32_t t = mid_heard_ms(p);
        int v = synth_voices(p->syn);
        d[1] = (uint8_t)(t / (p->mstep * 1000u)); d[2] = (uint8_t)(t / 1000u % 60u); d[3] = (uint8_t)(t / 60000u);
        d[4] = (uint8_t)(v > 255 ? 255 : v); d[5] = p->mbpm;
    } else if (p->started && (e = heard_tick(p)) != 0) {  /* v2: то, что слышно */
        d[1] = e->pos; d[2] = e->row; d[3] = e->pat; d[4] = e->speed; d[5] = e->bpm;
    } else if (p->started) {
        xmp_get_frame_info(X(p), &fi);
        d[1] = (uint8_t)fi.pos; d[2] = (uint8_t)fi.row; d[3] = (uint8_t)fi.pattern; d[4] = (uint8_t)fi.speed; d[5] = (uint8_t)fi.bpm;
    }
    if (vu) n += state_peaks(p, d + n);
    return n;
}

/* ------------------------------------------------------------------ канал */
static int pl_begin(void* ctx, unsigned num, unsigned len)
{
    (void)ctx;
    switch (num) {
    case PL_STATUS: case PL_END: case PL_STOP: case PL_UNLOAD: return len == 0 ? CH_OK : CH_EARG;
    case PL_LOAD: return len == 4 ? CH_OK : CH_EARG;
    case PL_DATA: return CH_STREAM;
    case PL_PLAY: return len <= 1 ? CH_OK : CH_EARG;
    case PL_WATCH: return len == 1 || len == 2 ? CH_OK : CH_EARG;   /* v2: период, флаги */
    case PL_PAUSE: case PL_SEEK: case PL_VOLUME: case PL_LOOP: case PL_INTERP: return len == 1 ? CH_OK : CH_EARG;
    case PL_MUTE: return len == 8 ? CH_OK : CH_EARG;
    default: return CH_ECMD;
    }
}

static void pl_data(void* ctx, const uint8_t* d, unsigned n)
{
    play_t* p = (play_t*)ctx;
    if (p->state != PS_LOADING || p->ovf)
        return;
    if (n > p->size - p->got) { p->ovf = 1; return; }
    memcpy(p->file + p->got, d, n);
    p->got += n;
}

static unsigned str_out(uint8_t* d, const char* s, unsigned max)
{
    unsigned n = (unsigned)strlen(s);
    if (n > max) n = max;
    d[0] = (uint8_t)n;
    memcpy(d + 1, s, n);
    return n + 1;
}

static int mid_load(play_t* p, uint8_t* r, unsigned* rn, uint32_t fails)   /* END для MIDI-файла: разбор, сведения */
{
    int used_ch = 0, used_prog = 0, notes = 0, s;
    unsigned first = 0, length = 0, n = 0;
    char typ[64];
    const synth_bank_info_t* bi = synth_bank_info();
    tml_message* m;
    if (!p->syn) { unload(p); return CH_ESTATE; }        /* нет банка звуков */
    s = t16mem_big(1);                                   /* события -- в большую область */
    m = tml_load_memory(p->file, (int)p->size);
    t16mem_big(s);
    t16mem_free(p->file);
    p->file = 0;
    if (!m) {
        p->state = PS_EMPTY;
        return t16mem_failures() != fails ? CH_ENOMEM : CH_EFMT;
    }
    tml_get_info(m, &used_ch, &used_prog, &notes, &first, &length);
    p->mid = p->mcur = m;
    p->mlen_ms = length;
    p->mstep = (uint16_t)((length + 249999u) / 250000u);  /* секунд на позицию: позиций <= 250 */
    if (p->mstep == 0) p->mstep = 1;
    p->kind = PK_MIDI;
    p->state = PS_READY;
    p->chn = 16;
    p->len = (uint16_t)(length / (p->mstep * 1000u) + 1u);
    r[n++] = p->chn;
    pl_put16(r + n, p->len); n += 2;
    pl_put16(r + n, (unsigned)used_prog); n += 2;
    pl_put16(r + n, (unsigned)used_ch); n += 2;
    pl_put16(r + n, (unsigned)(notes > 65535 ? 65535 : notes)); n += 2;
    n += str_out(r + n, "", 64);
    snprintf(typ, sizeof(typ), "MIDI file, %u s, bank %.36s", length / 1000u, bi->name[0] ? bi->name : "?");
    n += str_out(r + n, typ, 64);
    *rn = n;
    return CH_OK;
}

static int pl_exec(void* ctx, unsigned num, const uint8_t* b, unsigned len, uint8_t* r, unsigned* rn)
{
    play_t* p = (play_t*)ctx;
    *rn = 0;
    switch (num) {
    case PL_STATUS: {
        struct xmp_frame_info fi;
        *rn = state_data(p, r, 0);
        pl_put16(r + 7, p->len);
        memset(r + 9, 0, 4);
        if (p->started && p->kind == PK_MIDI) pl_put32(r + 9, mid_heard_ms(p));
        else if (p->started && heard_tick(p)) pl_put32(r + 9, heard_tick(p)->time);
        else if (p->started) { xmp_get_frame_info(X(p), &fi); pl_put32(r + 9, (uint32_t)fi.time); }
        pl_put32(r + 13, sclk_now(p->clk));                /* v2: часы звука */
        *rn = 17;
        return CH_OK;
    }
    case PL_LOAD: {
        uint32_t size = (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
        unload(p);
        if (size == 0 || size > p->size_max)
            return CH_EARG;
        p->file = (uint8_t*)t16mem_big_alloc(size);
        if (!p->file)
            return CH_ENOMEM;
        p->size = size;
        p->got = 0;
        p->ovf = 0;
        p->state = PS_LOADING;
        return CH_OK;
    }
    case PL_DATA:
        if (p->state != PS_LOADING) return CH_ESTATE;
        return p->ovf ? CH_EARG : CH_OK;
    case PL_END: {
        struct xmp_module_info mi;
        int e;
        unsigned n = 0;
        uint32_t fails = t16mem_failures();
        if (p->state != PS_LOADING) return CH_ESTATE;
        if (p->ovf || p->got != p->size) { unload(p); return CH_EARG; }
        if (p->size >= 14 && !memcmp(p->file, "MThd", 4))   /* MIDI-файл (SMF) */
            return mid_load(p, r, rn, fails);
        {
            int s = t16mem_big(1);              /* сэмплы, паттерны, инструменты -- в большую область */
            e = xmp_load_module_from_memory(X(p), p->file, (long)p->size);
            t16mem_big(s);
        }
#ifdef T16_DBG_DUMP
        if (g_dbg_file) t16mem_free(g_dbg_file);     /* отладка: принятый файл остаётся для USB-команды pdump */
        g_dbg_file = p->file; g_dbg_size = p->size;
#else
        t16mem_free(p->file);
#endif
        p->file = 0;
        if (e < 0) {
            p->state = PS_EMPTY;
            return e == -XMP_ERROR_SYSTEM || t16mem_failures() != fails ? CH_ENOMEM : CH_EFMT;
        }
        xmp_get_module_info(X(p), &mi);
        p->kind = PK_MOD;
        p->state = PS_READY;
        p->chn = (uint8_t)mi.mod->chn;
        p->len = (uint16_t)mi.mod->len;
        r[n++] = p->chn;
        pl_put16(r + n, (unsigned)mi.mod->len); n += 2;
        pl_put16(r + n, (unsigned)mi.mod->pat); n += 2;
        pl_put16(r + n, (unsigned)mi.mod->ins); n += 2;
        pl_put16(r + n, (unsigned)mi.mod->smp); n += 2;
        n += str_out(r + n, mi.mod->name, 64);
        n += str_out(r + n, mi.mod->type, 64);
        *rn = n;
        return CH_OK;
    }
    case PL_PLAY:
        if (p->state < PS_READY) return CH_ESTATE;
        stop_player(p);
        if (p->kind == PK_MIDI) {
            if (len == 1 && b[0] >= p->len) { p->state = PS_READY; return CH_EARG; }
            mid_seek(p, len == 1 ? (uint32_t)b[0] * p->mstep * 1000u : 0);
        } else if (xmp_start_player(X(p), PLAY_RATE, 0) < 0) return CH_ENOMEM;
        p->started = 1;
        p->tb_used = p->tb_n = 0;                        /* тик libxmp -- с начала (xmp_play_buffer этого не делал) */
        apply_settings(p);
        if (p->kind == PK_MOD && len == 1 && xmp_set_position(X(p), b[0]) < 0) { stop_player(p); p->state = PS_READY; return CH_EARG; }
        p->state = PS_PLAYING;
        p->frames = 0;
        p->watch_next = (uint32_t)p->watch * PLAY_TICK;
        p->end_pending = 0;
        p->state_due = p->watch != 0;
        return CH_OK;
    case PL_STOP:
        if (p->state < PS_READY) return CH_ESTATE;
        stop_player(p);
        p->state = PS_READY;
        p->state_due = p->watch != 0;
        return CH_OK;
    case PL_PAUSE:
        if (b[0] && p->state == PS_PLAYING) p->state = PS_PAUSED;
        else if (!b[0] && p->state == PS_PAUSED) p->state = PS_PLAYING;
        else if (p->state != PS_PLAYING && p->state != PS_PAUSED) return CH_ESTATE;
        p->state_due = p->watch != 0;
        return CH_OK;
    case PL_SEEK:
        if (!p->started) return CH_ESTATE;
        if (b[0] >= p->len) return CH_EARG;
        if (p->kind == PK_MIDI) { mid_seek(p, (uint32_t)b[0] * p->mstep * 1000u); mid_mute(p); }
        else if (xmp_set_position(X(p), b[0]) < 0) return CH_EARG;
        fifo_flush(p);
        sync_reset(p);
        if (p->state == PS_END) p->state = PS_PLAYING;
        return CH_OK;
    case PL_VOLUME:
        if (b[0] > 100) return CH_EARG;
        p->vol = b[0];
        if (p->started && p->kind == PK_MIDI) synth_volume(p->syn, p->vol);
        else if (p->started) xmp_set_player(X(p), XMP_PLAYER_VOLUME, p->vol);
        return CH_OK;
    case PL_MUTE:
        memcpy(p->mute, b, 8);
        if (p->started) apply_settings(p);
        return CH_OK;
    case PL_WATCH:
        p->watch = b[0];
        p->wflags = len == 2 ? (uint8_t)(b[1] & (PW_ROW | PW_MARK | PW_EARLY)) : 0;
        if (!(p->wflags & (PW_ROW | PW_MARK))) p->ev_tail = p->ev_head;
        p->watch_next = p->frames + (uint32_t)p->watch * PLAY_TICK;
        p->state_due = p->watch != 0;
        return CH_OK;
    case PL_UNLOAD:
        unload(p);
        return CH_OK;
    case PL_LOOP:
        p->loop = b[0] ? 1 : 0;
        return CH_OK;
    case PL_INTERP:
        if (b[0] > 2) return CH_EARG;
        p->interp = b[0];
        if (p->started) apply_settings(p);
        return CH_OK;
    }
    return CH_ECMD;
}

void play_events(play_t* p, chan_t* ch)     /* ROW / MARK: когда кадр слышен (EARLY -- сразу, с ожидаемой отметкой) */
{
    while (p->ev_tail != p->ev_head) {
        play_ev_t* e = &p->evq[p->ev_tail & EVQ_MASK];
        uint8_t d[4 + 5];
        uint32_t k;
        if (!(p->wflags & PW_EARLY)) {
            if ((int32_t)(p->f_tail - e->h) <= 0) break;  /* кадр ещё в FIFO */
            k = e->h + p->k_off;
            if (p->clk && !sclk_ge(sclk_now(p->clk), k)) break;   /* взят, но ещё не на выходе ЦАП */
        } else
            k = e->h + p->k_off;
        pl_put32(d, k);
        memcpy(d + 4, e->d, e->n);
        if (!chan_event(ch, SVC_PLAY, e->num, d, 4u + e->n) && e->num == PL_EV_MARK)
            break;                                       /* MARK -- данные: ждать места; ROW -- состояние: пропустить */
        p->ev_tail++;
    }
}

static void pl_poll(void* ctx, chan_t* ch)
{
    play_t* p = (play_t*)ctx;
    play_events(p, ch);
    if (p->end_pending && chan_event(ch, SVC_PLAY, PL_EV_END, 0, 0))
        p->end_pending = 0;
    if (p->state_due) {                         /* событие состояния: при нехватке места пропускается */
        uint8_t d[7 + PLAY_VU_MAX];
        unsigned n = state_data(p, d, 1);
        chan_event(ch, SVC_PLAY, PL_EV_STATE, d, n);
        p->state_due = 0;
    }
}

/* ------------------------------------------------------------------ */
void play_init(play_t* p, uint32_t size_max)
{
    memset(p, 0, sizeof(*p));
    p->xmp = xmp_create_context();
    p->syn = synth_new();                   /* после загрузки банка (synth_bank_load); нет банка -- MIDI-файлы недоступны */
    p->size_max = size_max;
    play_reset(p);
}

void play_reset(play_t* p)
{
    if (p->xmp) unload(p);
    p->loop = 1;
    p->interp = 1;
    p->vol = 100;
    p->watch = 0;
    p->wflags = 0;
    p->end_pending = p->state_due = 0;
    memset(p->mute, 0, sizeof(p->mute));
}

int play_register(play_t* p, chan_t* ch)
{
    chan_svc_t s;
    memset(&s, 0, sizeof(s));
    s.id = SVC_PLAY;
    s.ver = PLAY_VER;
    s.ctx = p;
    s.begin = pl_begin;
    s.data = pl_data;
    s.exec = pl_exec;
    s.poll = pl_poll;
    return p->xmp != 0 && chan_add_svc(ch, &s);
}
