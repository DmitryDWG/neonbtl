/* psheap.h -- карта ARGON: распределитель памяти в отдельной области (PSRAM): первый подходящий блок, граничные метки,
 * слияние соседей при освобождении. Переносимый C (прошивка, эмулятор, стенд); смещения 32-битные -- область до 4 ГБ.
 * Блок: [размер | занят] [размер предыдущего] данные...; свободный блок хранит в данных ссылки списка свободных.
 * Выравнивание данных -- 8 байт. Не потокобезопасен: вызывать с одного ядра. */
#ifndef T16_PSHEAP_H
#define T16_PSHEAP_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct psheap {
    uint8_t* base;
    uint32_t size;                      /* байт в области, включая концевую метку */
    uint32_t head;                      /* первый свободный блок (смещение) или PSHEAP_NIL */
    uint32_t used, peak;                /* занято блоками (с заголовками) */
    uint32_t blocks;                    /* занятых блоков */
} psheap_t;

#define PSHEAP_NIL 0xFFFFFFFFu

int psheap_init(psheap_t* h, void* base, size_t size);          /* 0 -- область слишком мала */
void* psheap_alloc(psheap_t* h, size_t n);
void psheap_free(psheap_t* h, void* p);
void* psheap_realloc(psheap_t* h, void* p, size_t n);
int psheap_owns(const psheap_t* h, const void* p);
size_t psheap_usable(const psheap_t* h, const void* p);         /* байт данных в блоке */
uint32_t psheap_largest(const psheap_t* h);                     /* самый большой свободный кусок (данных) */
int psheap_check(const psheap_t* h);                            /* 0 -- цела; иначе номер нарушения (стенд) */

#ifdef __cplusplus
}
#endif
#endif
