/* t16mem.h -- карта ARGON: куча libxmp в двух памятях. Модуль (сэмплы, паттерны, инструменты) и загружаемый файл -- в «большой»
 * области (PSRAM прошивки; в эмуляторе и стенде -- блок той же величины из обычной кучи), рабочие буферы проигрывателя и
 * контекст -- в обычной куче (SRAM). Какая память -- решает область видимости t16mem_big(): её включает служба PLAY на время
 * загрузки модуля. Без большой области (t16mem_init не вызван или PSRAM нет) всё идёт в обычную кучу, как раньше.
 * libxmp получает эти функции вместо malloc/calloc/realloc/free (xmp_all.c). Вызывать с одного ядра (ядро 0). */
#ifndef T16_T16MEM_H
#define T16_T16MEM_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct t16mem_stat {
    uint32_t big_size;                  /* байт в большой области (0 -- её нет) */
    uint32_t big_used, big_peak;        /* занято, наибольшее занятое */
    uint32_t big_largest;               /* самый большой свободный кусок */
    uint32_t big_blocks;
} t16mem_stat_t;

int t16mem_init(void* base, size_t size);       /* большая область; base = 0 -- нет её */
int t16mem_big(int on);                         /* 1 -- выделять в большой области; возвращает прежнее значение */
void* t16mem_malloc(size_t n);
void* t16mem_calloc(size_t n, size_t m);
void* t16mem_realloc(void* p, size_t n);
void t16mem_free(void* p);
void* t16mem_big_alloc(size_t n);               /* только большая область (если её нет -- обычная куча) */
void t16mem_stat(t16mem_stat_t* s);
int t16mem_check(void);                         /* psheap_check большой области (стенд) */
uint32_t t16mem_failures(void);                 /* сколько раз не хватило памяти (libxmp о нехватке говорит «ошибка загрузки») */

#ifdef __cplusplus
}
#endif
#endif
