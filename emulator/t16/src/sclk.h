/* sclk.h -- карта ARGON (Argon Card): часы звука (ADR-0215, docs/ai/research/t16-channel.md §19).
 * Единица -- кадр 48 кГц (L+R). Счётчик 32 бит «свободного хода» (переполнение через 24,8 ч; сравнивать разностью).
 *   taken -- кадров, взятых звуковым трактом из смесителя карты (snd_mix) с включения; кадр с номером взятия k
 *            называется «кадр k», k же -- его отметка времени в событиях и в TRIG «at»;
 *   часы  -- номер кадра, который выходит из ЦАП сейчас: taken - lat, или точнее -- now() (прошивка: по счётчику DMA I²S).
 * Кадр k слышен, когда часы >= k. Эмулятор: lat = 0, часы = taken = номер отсчёта WAV (--wav пишет каждый кадр).
 * Пишет taken только потребитель (прерывание I²S / звуковой тракт эмулятора), остальные читают. */
#ifndef T16_SCLK_H
#define T16_SCLK_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sclk {
    volatile uint32_t taken;                 /* кадров взято смесителем */
    uint32_t lat;                            /* кадров от взятия до выхода ЦАП (ответ SYS CLOCK; оценка) */
    uint32_t (*now)(const struct sclk* c);   /* точные часы (прошивка); 0 -- taken - lat */
} sclk_t;

static inline uint32_t sclk_now(const sclk_t* c)
{
    if (!c) return 0;
    return c->now ? c->now(c) : c->taken - c->lat;
}

/* a >= b для счётчиков свободного хода */
static inline int sclk_ge(uint32_t a, uint32_t b) { return (int32_t)(a - b) >= 0; }

#ifdef __cplusplus
}
#endif
#endif
