/* snd.c -- карта ARGON (Argon Card): смеситель служб и часы звука, см. snd.h (ADR-0215). */
#include "snd.h"
#include <string.h>

#if defined(T16_FW) && !defined(T16_RAMFUNC)
#define T16_RAMFUNC __attribute__((section(".time_critical.t16")))   /* прошивка: из прерывания I²S, в ОЗУ */
#endif
#ifndef T16_RAMFUNC
#define T16_RAMFUNC
#endif

void snd_init(snd_t* s, play_t* p, midi_t* m, sfx_t* x, chan_t* ch, uint32_t lat, uint32_t (*now)(const sclk_t*))
{
    memset(s, 0, sizeof(*s));
    s->clk.lat = lat;
    s->clk.now = now;
    s->play = p;
    s->midi = m;
    s->sfx = x;
    if (p) p->clk = &s->clk;
    if (x) x->clk = &s->clk;
    if (ch) ch->clk = &s->clk;
}

T16_RAMFUNC int snd_mix(snd_t* s, int16_t* lr, unsigned n)
{
    int any = 0;
    while (n) {
        int16_t* pl = s->pl, *mi = s->mi;
        int32_t* acc = s->acc;
        unsigned k = n > SND_CHUNK ? SND_CHUNK : n, i, np = 0, nm = 0;
        uint32_t k0 = s->clk.taken;
        if (s->play) np = play_take(s->play, pl, k, k0);
        if (s->midi) nm = midi_take(s->midi, mi, k);
        for (i = 0; i < 2 * k; i++)
            acc[i] = (np ? pl[i] : 0) + (nm ? mi[i] : 0);
        if (s->sfx) {
            if (s->sfx->active || s->sfx->s_step || s->sfx->cq_head != s->sfx->cq_tail) {
                sfx_mix(s->sfx, acc, k, k0);
                any = 1;
            }
        }
        for (i = 0; i < 2 * k; i++) {
            int32_t a = acc[i];
            lr[i] = (int16_t)(a > 32767 ? 32767 : a < -32768 ? -32768 : a);
        }
        if (np || nm) any = 1;
        s->clk.taken = k0 + k;
        lr += 2 * k;
        n -= k;
    }
    return any;
}
