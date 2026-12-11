/* psheap.c -- карта ARGON: распределитель памяти в отдельной области (PSRAM), см. psheap.h. */
#include "psheap.h"
#include <string.h>

#define USED 1u
#define HDR 8u                              /* размер|занят, размер предыдущего */
#define MINB 16u                            /* заголовок + ссылки списка свободных */

static uint32_t* W(const psheap_t* h, uint32_t o) { return (uint32_t*)(void*)(h->base + o); }
static uint32_t SZ(const psheap_t* h, uint32_t o) { return W(h, o)[0] & ~USED; }
static uint32_t IS_USED(const psheap_t* h, uint32_t o) { return W(h, o)[0] & USED; }

static void mark(psheap_t* h, uint32_t o, uint32_t sz, uint32_t used)   /* заголовок блока и «размер предыдущего» у следующего */
{
    W(h, o)[0] = sz | used;
    W(h, o + sz)[1] = sz;
}

static void fl_add(psheap_t* h, uint32_t o)
{
    W(h, o)[2] = h->head;
    W(h, o)[3] = PSHEAP_NIL;
    if (h->head != PSHEAP_NIL) W(h, h->head)[3] = o;
    h->head = o;
}

static void fl_del(psheap_t* h, uint32_t o)
{
    uint32_t n = W(h, o)[2], p = W(h, o)[3];
    if (p != PSHEAP_NIL) W(h, p)[2] = n; else h->head = n;
    if (n != PSHEAP_NIL) W(h, n)[3] = p;
}

static uint32_t need_of(size_t n)
{
    uint32_t r = (uint32_t)((n + HDR + 7u) & ~(size_t)7u);
    return r < MINB ? MINB : r;
}

int psheap_init(psheap_t* h, void* base, size_t size)
{
    uintptr_t a = ((uintptr_t)base + 7u) & ~(uintptr_t)7u;
    size_t s;
    memset(h, 0, sizeof(*h));
    h->head = PSHEAP_NIL;
    if (!base || size < (a - (uintptr_t)base) + MINB + HDR)
        return 0;
    s = (size - (a - (uintptr_t)base)) & ~(size_t)7u;
    if (s > 0xFFFFFFF0u) s = 0xFFFFFFF0u;
    h->base = (uint8_t*)a;
    h->size = (uint32_t)s;
    W(h, 0)[1] = 0;
    W(h, h->size - HDR)[0] = USED;              /* концевая метка: «занятый» блок размера 0 -- слияние дальше не идёт */
    mark(h, 0, h->size - HDR, 0);
    fl_add(h, 0);
    return 1;
}

int psheap_owns(const psheap_t* h, const void* p)
{
    return h->base && (const uint8_t*)p >= h->base && (const uint8_t*)p < h->base + h->size;
}

size_t psheap_usable(const psheap_t* h, const void* p)
{
    return SZ(h, (uint32_t)((const uint8_t*)p - h->base) - HDR) - HDR;
}

void* psheap_alloc(psheap_t* h, size_t n)
{
    uint32_t need, o, sz;
    if (!h->base || n > h->size)
        return 0;
    need = need_of(n);
    for (o = h->head; o != PSHEAP_NIL; o = W(h, o)[2])
        if (SZ(h, o) >= need)
            break;
    if (o == PSHEAP_NIL)
        return 0;
    fl_del(h, o);
    sz = SZ(h, o);
    if (sz - need >= MINB) {
        mark(h, o, need, USED);
        mark(h, o + need, sz - need, 0);
        fl_add(h, o + need);
        sz = need;
    } else
        mark(h, o, sz, USED);
    h->used += sz;
    h->blocks++;
    if (h->used > h->peak) h->peak = h->used;
    return h->base + o + HDR;
}

void psheap_free(psheap_t* h, void* p)
{
    uint32_t o, sz, nx;
    if (!p)
        return;
    o = (uint32_t)((uint8_t*)p - h->base) - HDR;
    sz = SZ(h, o);
    h->used -= sz;
    h->blocks--;
    nx = o + sz;
    if (!IS_USED(h, nx)) { fl_del(h, nx); sz += SZ(h, nx); }
    if (o != 0) {
        uint32_t pv = o - W(h, o)[1];
        if (!IS_USED(h, pv)) { fl_del(h, pv); sz += SZ(h, pv); o = pv; }
    }
    mark(h, o, sz, 0);
    fl_add(h, o);
}

void* psheap_realloc(psheap_t* h, void* p, size_t n)
{
    uint32_t o, sz, need, nx;
    void* q;
    if (!p)
        return psheap_alloc(h, n);
    if (n == 0) { psheap_free(h, p); return 0; }
    if (n > h->size)
        return 0;
    o = (uint32_t)((uint8_t*)p - h->base) - HDR;
    sz = SZ(h, o);
    need = need_of(n);
    if (need <= sz) {                           /* уменьшение: хвост -- в свободные (сольётся с соседом) */
        if (sz - need >= MINB) {
            mark(h, o, need, USED);
            mark(h, o + need, sz - need, USED); /* хвост -- отдельный «занятый» блок (уже в used): free вычтет и сольёт */
            h->blocks++;
            psheap_free(h, h->base + o + need + HDR);
        }
        return p;
    }
    nx = o + sz;
    if (!IS_USED(h, nx) && sz + SZ(h, nx) >= need) {   /* рост на месте за счёт свободного соседа */
        uint32_t tot = sz + SZ(h, nx);
        fl_del(h, nx);
        h->used -= sz;
        if (tot - need >= MINB) {
            mark(h, o, need, USED);
            mark(h, o + need, tot - need, 0);
            fl_add(h, o + need);
            h->used += need;
        } else {
            mark(h, o, tot, USED);
            h->used += tot;
        }
        if (h->used > h->peak) h->peak = h->used;
        return p;
    }
    q = psheap_alloc(h, n);
    if (!q)
        return 0;
    memcpy(q, p, sz - HDR);
    psheap_free(h, p);
    return q;
}

uint32_t psheap_largest(const psheap_t* h)
{
    uint32_t o, m = 0;
    for (o = h->head; o != PSHEAP_NIL; o = W(h, o)[2])
        if (SZ(h, o) > m) m = SZ(h, o);
    return m > HDR ? m - HDR : 0;
}

int psheap_check(const psheap_t* h)
{
    uint32_t o = 0, prev = 0, nfree = 0, nlist = 0, used = 0, blocks = 0, f;
    int prev_free = 0;
    if (!h->base)
        return 0;
    while (o < h->size - HDR) {
        uint32_t sz = SZ(h, o);
        if (sz < MINB || (sz & 7u) || o + sz > h->size - HDR) return 1;
        if (W(h, o)[1] != prev) return 2;
        if (!IS_USED(h, o)) {
            if (prev_free) return 3;            /* два свободных подряд -- не слились */
            nfree++;
            prev_free = 1;
        } else {
            used += sz;
            blocks++;
            prev_free = 0;
        }
        prev = sz;
        o += sz;
    }
    if (o != h->size - HDR || W(h, o)[0] != USED || W(h, o)[1] != prev) return 4;
    for (f = h->head; f != PSHEAP_NIL; f = W(h, f)[2]) {
        if (IS_USED(h, f)) return 5;
        if (++nlist > nfree) return 6;
    }
    if (nlist != nfree) return 7;
    if (used != h->used || blocks != h->blocks) return 8;
    return 0;
}
