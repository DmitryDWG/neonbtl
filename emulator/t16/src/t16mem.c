/* t16mem.c -- карта ARGON: куча libxmp в двух памятях (PSRAM / SRAM), см. t16mem.h. */
#include "t16mem.h"
#include <stdlib.h>
#include <string.h>
#include "psheap.h"

static psheap_t g_big;
static int g_scope;
static uint32_t g_fail;

static void* counted(void* p, size_t n)
{
    if (!p && n) g_fail++;
    return p;
}

int t16mem_init(void* base, size_t size)
{
    g_scope = 0;
    return psheap_init(&g_big, base, size);
}

int t16mem_big(int on)
{
    int o = g_scope;
    g_scope = on;
    return o;
}

void* t16mem_big_alloc(size_t n)
{
    return counted(g_big.base ? psheap_alloc(&g_big, n) : malloc(n), n);
}

void* t16mem_malloc(size_t n)
{
    void* p;
    if (g_scope && g_big.base)              /* модуль: только большая область -- SRAM остаётся прошивке */
        return counted(psheap_alloc(&g_big, n), n);
    p = malloc(n);
    if (!p && g_big.base)                   /* SRAM кончилась -- медленнее, но работает */
        p = psheap_alloc(&g_big, n);
    return counted(p, n);
}

void* t16mem_calloc(size_t n, size_t m)
{
    void* p;
    if (m && n > (size_t)-1 / m)
        return 0;
    p = t16mem_malloc(n * m);
    if (p) memset(p, 0, n * m);
    return p;
}

void* t16mem_realloc(void* p, size_t n)
{
    if (!p)
        return t16mem_malloc(n);
    if (psheap_owns(&g_big, p))
        return counted(psheap_realloc(&g_big, p, n), n);
    return counted(realloc(p, n), n);
}

void t16mem_free(void* p)
{
    if (!p)
        return;
    if (psheap_owns(&g_big, p))
        psheap_free(&g_big, p);
    else
        free(p);
}

void t16mem_stat(t16mem_stat_t* s)
{
    memset(s, 0, sizeof(*s));
    if (!g_big.base)
        return;
    s->big_size = g_big.size;
    s->big_used = g_big.used;
    s->big_peak = g_big.peak;
    s->big_largest = psheap_largest(&g_big);
    s->big_blocks = g_big.blocks;
}

uint32_t t16mem_failures(void) { return g_fail; }

int t16mem_check(void)
{
    return psheap_check(&g_big);
}
