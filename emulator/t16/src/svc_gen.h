/* svc_gen.h -- карта ARGON: служба 7 канала v3 -- GEN, генерация изображений: фракталы Мандельброта и Жюлиа, эффекты для демо
 * (плазма, ротозумер -- кадр по номеру t, целочисленно, по таблице синусов: побитно одинаково везде).
 * Спецификация: docs/ai/research/t16-channel.md §16. Карта хранит вид (центр, масштаб, предел итераций) и считает картинку
 * сама; «Неон» шлёт только команды навигации и получает строки точек событиями ROW -- одна строка на кадр канала.
 * Счёт -- на ядре 0 порциями (gen_poll из chan_poll): звук и MIDI не ждут. Переносимый C (прошивка, эмулятор, стенд). */
#ifndef T16_SVC_GEN_H
#define T16_SVC_GEN_H

#include <stdint.h>
#include "chan.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    SVC_GEN = 7, GEN_VER = 1,
    /* команды */
    GN_STATUS = 0, GN_SETUP = 1, GN_RENDER = 2, GN_STOP = 3, GN_ZOOM = 4, GN_PAN = 5, GN_RESET = 6, GN_ITER = 7,
    GN_JULIA = 010, GN_FX = 011,
    /* виды */
    GK_MANDEL = 0, GK_JULIA = 1, GK_PLASMA = 2, GK_ROTO = 3, GK_TUNNEL = 4,
    /* события */
    GN_EV_ROW = 0, GN_EV_DONE = 1,
    /* формат точек */
    GF_8BPP = 0, GF_4BPP = 1,                /* 4 бит: младший полубайт -- левая точка (VM40/VM4 «Неона») */
    GEN_W_MAX = 416, GEN_H_MAX = 300,
    GEN_BUDGET = 2000                        /* итераций за один вызов gen_poll (≈ 0,2 мс ядра на 150 МГц) */
};

typedef struct gen {
    uint8_t kind;                            /* GK_*: фрактал или эффект */
    uint16_t ft;                             /* номер кадра эффекта */
    uint8_t fmt, colors;                     /* формат; цветов (1..255): точка = 1 + n % colors, внутри множества -- 0 */
    uint16_t w, h, iter;
    float cx, cy, step;                      /* центр, шаг на точку */
    float jx, jy;                            /* параметр Жюлиа */
    /* отрисовка */
    uint8_t busy;
    uint16_t y, x;                           /* следующая точка */
    uint32_t t_iter;                         /* итераций всего за кадр */
    uint8_t row[GEN_W_MAX];                  /* индексы цветов текущей строки */
    uint8_t row_ready;                       /* строка посчитана, ждёт места в выходе */
    uint8_t done_pending;                    /* событие DONE ждёт места в выходе */
    uint8_t done[8];
} gen_t;

void gen_init(gen_t* g);                     /* вид по умолчанию: 208 x 150, 4 бит, Мандельброт целиком */
void gen_reset(gen_t* g);                    /* сброс карты */
int gen_register(gen_t* g, chan_t* ch);
void gen_pixel_row(const gen_t* g, unsigned y, uint8_t* out);   /* строка индексов целиком (стенд: эталон) */

#ifdef __cplusplus
}
#endif
#endif
