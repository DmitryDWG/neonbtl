/* svc_gen.c -- карта ARGON: служба 7 GEN канала v3 (фракталы), см. svc_gen.h.
 * Точка: z -> z^2 + c, выход при |z|^2 > 4; Мандельброт -- z0 = 0, c = точка (кардиоида и круг периода 2 -- сразу «внутри»);
 * Жюлиа -- z0 = точка, c = (jx, jy). Счёт во float; в прошивке файл собирается с -ffp-contract=off -- результат побитно как
 * у эмулятора и стенда (без слияния умножения и сложения). */
#include "svc_gen.h"
#include <string.h>

static void gn_put16(uint8_t* d, unsigned v) { d[0] = (uint8_t)v; d[1] = (uint8_t)(v >> 8); }
static void gn_put32(uint8_t* d, uint32_t v) { gn_put16(d, v & 0xffffu); gn_put16(d + 2, v >> 16); }
static unsigned gn_get16(const uint8_t* d) { return d[0] | ((unsigned)d[1] << 8); }
static void gn_putf(uint8_t* d, float f) { uint32_t v; memcpy(&v, &f, 4); gn_put32(d, v); }

/* синус * 127, 256 отсчётов на период: эффекты целочисленные -- кадр одинаков в прошивке, эмуляторе и стенде */
static const int8_t gn_sin[256] = {
       0,    3,    6,    9,   12,   16,   19,   22,   25,   28,   31,   34,   37,   40,   43,   46,
      49,   51,   54,   57,   60,   63,   65,   68,   71,   73,   76,   78,   81,   83,   85,   88,
      90,   92,   94,   96,   98,  100,  102,  104,  106,  107,  109,  111,  112,  113,  115,  116,
     117,  118,  120,  121,  122,  122,  123,  124,  125,  125,  126,  126,  126,  127,  127,  127,
     127,  127,  127,  127,  126,  126,  126,  125,  125,  124,  123,  122,  122,  121,  120,  118,
     117,  116,  115,  113,  112,  111,  109,  107,  106,  104,  102,  100,   98,   96,   94,   92,
      90,   88,   85,   83,   81,   78,   76,   73,   71,   68,   65,   63,   60,   57,   54,   51,
      49,   46,   43,   40,   37,   34,   31,   28,   25,   22,   19,   16,   12,    9,    6,    3,
       0,   -3,   -6,   -9,  -12,  -16,  -19,  -22,  -25,  -28,  -31,  -34,  -37,  -40,  -43,  -46,
     -49,  -51,  -54,  -57,  -60,  -63,  -65,  -68,  -71,  -73,  -76,  -78,  -81,  -83,  -85,  -88,
     -90,  -92,  -94,  -96,  -98, -100, -102, -104, -106, -107, -109, -111, -112, -113, -115, -116,
    -117, -118, -120, -121, -122, -122, -123, -124, -125, -125, -126, -126, -126, -127, -127, -127,
    -127, -127, -127, -127, -126, -126, -126, -125, -125, -124, -123, -122, -122, -121, -120, -118,
    -117, -116, -115, -113, -112, -111, -109, -107, -106, -104, -102, -100,  -98,  -96,  -94,  -92,
     -90,  -88,  -85,  -83,  -81,  -78,  -76,  -73,  -71,  -68,  -65,  -63,  -60,  -57,  -54,  -51,
     -49,  -46,  -43,  -40,  -37,  -34,  -31,  -28,  -25,  -22,  -19,  -16,  -12,   -9,   -6,   -3,
};

/* atan(k / 64) в 1/256 оборота, k = 0..64 */
static const uint8_t gn_atan[65] = {
     0,  1,  1,  2,  3,  3,  4,  4,  5,  6,  6,  7,  8,  8,  9,  9, 10, 11, 11, 12, 12, 13, 13, 14, 15, 15, 16, 16, 17, 17, 18, 18,
    19, 19, 20, 20, 21, 21, 22, 22, 23, 23, 24, 24, 25, 25, 25, 26, 26, 27, 27, 27, 28, 28, 29, 29, 29, 30, 30, 30, 31, 31, 31, 32,
    32,
};

static int gn_angle(int dx, int dy)                         /* угол (dx, dy) в 1/256 оборота, 0..255 */
{
    int ax = dx < 0 ? -dx : dx, ay = dy < 0 ? -dy : dy, a;
    if (ax == 0 && ay == 0) return 0;
    a = ax >= ay ? gn_atan[ay * 64 / ax] : 64 - gn_atan[ax * 64 / ay];
    if (dx < 0) a = 128 - a;
    if (dy < 0) a = 256 - a;
    return a & 255;
}

static unsigned gn_isqrt(unsigned v)                        /* целая часть корня */
{
    unsigned r = 0, b = 1u << 30;
    while (b > v) b >>= 2;
    while (b) {
        if (v >= r + b) { v -= r + b; r = (r >> 1) + b; } else r >>= 1;
        b >>= 2;
    }
    return r;
}

static uint8_t fx_pixel(const gen_t* g, int x, int y)
{
    int t = g->ft;
    if (g->kind == GK_TUNNEL) {                              /* тоннель: угол и глубина = K / r, центр гуляет */
        int dx = 2 * x - (g->w - 1) - ((gn_sin[(t * 2) & 255] * (int)g->w) >> 8);
        int dy = 2 * y - (g->h - 1) - ((gn_sin[(t * 3 + 64) & 255] * (int)g->h) >> 8);
        int r = (int)gn_isqrt((unsigned)(dx * dx + dy * dy));
        int rmax = (int)g->w + (int)g->h;
        int u = gn_angle(dx, dy) * 2 + t, v = 4096 / (r + 2) + t * 3;
        int fog = r >= rmax ? 31 : r * 32 / rmax;            /* в глубине темно */
        int tile = ((u >> 5) + (v >> 5)) & 7;
        int shade = ((u ^ v) & 16) ? fog : fog * 3 / 4;
        return (uint8_t)(tile * 32 + shade);
    }
    if (g->kind == GK_PLASMA) {                              /* сумма четырёх синусов, в том числе кругового */
        int dx = x - g->w / 2, dy = y - g->h / 2;
        int v = gn_sin[(x * 2 + t) & 255] + gn_sin[(y * 3 - t) & 255] + gn_sin[((x + y) * 2 + 2 * t) & 255] +
                gn_sin[(((dx * dx + dy * dy) >> 6) + 3 * t) & 255];
        return (uint8_t)((v + 512) >> 2);                    /* 0..255; 4 бита -- старший полубайт */
    } else {                                                 /* ротозумер: XOR-текстура, поворот и масштаб от t */
        int a = (t * 2) & 255, s = 256 + gn_sin[(t * 3) & 255];
        int c = gn_sin[(a + 64) & 255], sn = gn_sin[a];
        int dx = x - g->w / 2, dy = y - g->h / 2;
        int u = (((dx * c - dy * sn) * s) >> 13) + t * 2;
        int v = (((dx * sn + dy * c) * s) >> 13) + t;
        return (uint8_t)(((u ^ v) & 0x3F) | ((((u >> 6) ^ (v >> 6)) & 3) << 6));
    }
}

static uint8_t pix(const gen_t* g, unsigned x, unsigned y, uint32_t* used)
{
    if (g->kind >= GK_PLASMA) {
        uint8_t v = fx_pixel(g, (int)x, (int)y);
        *used += 1;
        return g->fmt == GF_4BPP ? (uint8_t)(v >> 4) : v;
    }
    return 0;
}

static void view_default(gen_t* g)
{
    if (g->kind != GK_JULIA) { g->cx = -0.6f; g->cy = 0.0f; g->step = 2.6f / (float)g->h; }
    else { g->cx = 0.0f; g->cy = 0.0f; g->step = 3.0f / (float)g->h; }
}

static unsigned point(const gen_t* g, unsigned x, unsigned y, uint32_t* used)   /* итераций до выхода; iter -- «внутри» */
{
    float px = g->cx + ((float)x - (float)(g->w / 2)) * g->step;
    float py = g->cy + ((float)y - (float)(g->h / 2)) * g->step;
    float zx, zy, ccx, ccy;
    unsigned n;
    if (g->kind == 0) {
        float q, xm = px - 0.25f, y2 = py * py;
        q = xm * xm + y2;
        if (q * (q + xm) <= 0.25f * y2 || (px + 1.0f) * (px + 1.0f) + y2 <= 0.0625f) { *used += 1; return g->iter; }
        zx = 0.0f; zy = 0.0f; ccx = px; ccy = py;
    } else {
        zx = px; zy = py; ccx = g->jx; ccy = g->jy;
    }
    for (n = 0; n < g->iter; n++) {
        float x2 = zx * zx, y2 = zy * zy;
        if (x2 + y2 > 4.0f)
            break;
        zy = 2.0f * zx * zy + ccy;
        zx = x2 - y2 + ccx;
    }
    *used += n + 1;
    return n;
}

static uint8_t color(const gen_t* g, unsigned n)
{
    return n >= g->iter ? 0 : (uint8_t)(1 + n % g->colors);
}

void gen_pixel_row(const gen_t* g, unsigned y, uint8_t* out)
{
    unsigned x;
    uint32_t used = 0;
    for (x = 0; x < g->w; x++)
        out[x] = g->kind >= GK_PLASMA ? pix(g, x, y, &used) : color(g, point(g, x, y, &used));
}

static unsigned pack(const gen_t* g, uint8_t* d)          /* строка в формате вывода; длина */
{
    unsigned i, n;
    if (g->fmt == GF_8BPP) { memcpy(d, g->row, g->w); return g->w; }
    n = (g->w + 1u) / 2u;
    for (i = 0; i < n; i++)
        d[i] = (uint8_t)((g->row[2 * i] & 15) | ((2 * i + 1 < g->w ? g->row[2 * i + 1] & 15 : 0) << 4));
    return n;
}

/* ------------------------------------------------------------------ канал */
static int gn_begin(void* ctx, unsigned num, unsigned len)
{
    (void)ctx;
    switch (num) {
    case GN_STATUS: case GN_RENDER: case GN_STOP: case GN_RESET: return len == 0 ? CH_OK : CH_EARG;
    case GN_SETUP: return len == 6 ? CH_OK : CH_EARG;
    case GN_ZOOM: return len == 5 ? CH_OK : CH_EARG;
    case GN_PAN: return len == 4 ? CH_OK : CH_EARG;
    case GN_ITER: return len == 2 ? CH_OK : CH_EARG;
    case GN_JULIA: return len == 0 || len == 4 ? CH_OK : CH_EARG;
    case GN_FX: return len == 3 ? CH_OK : CH_EARG;
    default: return CH_ECMD;
    }
}

static int gn_exec(void* ctx, unsigned num, const uint8_t* b, unsigned len, uint8_t* r, unsigned* rn)
{
    gen_t* g = (gen_t*)ctx;
    *rn = 0;
    switch (num) {
    case GN_STATUS:
        r[0] = g->busy; gn_put16(r + 1, g->y); gn_put16(r + 3, g->w); gn_put16(r + 5, g->h); gn_put16(r + 7, g->iter);
        r[9] = g->kind; r[10] = g->fmt; r[11] = g->colors;
        gn_putf(r + 12, g->cx); gn_putf(r + 16, g->cy); gn_putf(r + 20, g->step);
        *rn = 24;
        return CH_OK;
    case GN_SETUP: {
        unsigned w = gn_get16(b), h = gn_get16(b + 2);
        if (w < 1 || w > GEN_W_MAX || h < 1 || h > GEN_H_MAX || b[4] > GF_4BPP || b[5] == 0) return CH_EARG;
        if (b[4] == GF_4BPP && b[5] > 15) return CH_EARG;
        g->busy = 0;
        g->w = (uint16_t)w; g->h = (uint16_t)h; g->fmt = b[4]; g->colors = b[5];
        view_default(g);
        return CH_OK;
    }
    case GN_RENDER:
        g->busy = 1; g->y = 0; g->x = 0; g->row_ready = 0; g->t_iter = 0; g->done_pending = 0;
        return CH_OK;
    case GN_STOP:
        g->busy = 0;
        return CH_OK;
    case GN_ZOOM: {                                        /* x, y -- новая середина; степень двойки: + приблизить */
        unsigned x = gn_get16(b), y = gn_get16(b + 2);
        int e = (int8_t)b[4];
        if (x >= g->w || y >= g->h || e < -8 || e > 8) return CH_EARG;
        g->cx += ((float)x - (float)(g->w / 2)) * g->step;
        g->cy += ((float)y - (float)(g->h / 2)) * g->step;
        for (; e > 0; e--) g->step *= 0.5f;
        for (; e < 0; e++) g->step *= 2.0f;
        return CH_OK;
    }
    case GN_PAN:
        g->cx += (float)(int16_t)gn_get16(b) * g->step;
        g->cy += (float)(int16_t)gn_get16(b + 2) * g->step;
        return CH_OK;
    case GN_RESET:
        view_default(g);
        return CH_OK;
    case GN_ITER: {
        unsigned n = gn_get16(b);
        if (n < 1 || n > 65000) return CH_EARG;
        g->iter = (uint16_t)n;
        return CH_OK;
    }
    case GN_FX:                                            /* вид эффекта и номер кадра; RENDER рисует его */
        if (b[0] < GK_PLASMA || b[0] > GK_TUNNEL) return CH_EARG;
        g->kind = b[0];
        g->ft = (uint16_t)gn_get16(b + 1);
        return CH_OK;
    case GN_JULIA:
        if (len == 0) { g->kind = 0; view_default(g); return CH_OK; }
        {
            unsigned x = gn_get16(b), y = gn_get16(b + 2);
            if (x >= g->w || y >= g->h) return CH_EARG;
            g->jx = g->cx + ((float)x - (float)(g->w / 2)) * g->step;
            g->jy = g->cy + ((float)y - (float)(g->h / 2)) * g->step;
            g->kind = 1;
            view_default(g);
        }
        return CH_OK;
    }
    return CH_ECMD;
}

static void gn_poll(void* ctx, chan_t* ch)
{
    gen_t* g = (gen_t*)ctx;
    uint32_t used = 0;
    if (g->done_pending && chan_event(ch, SVC_GEN, GN_EV_DONE, g->done, 8))
        g->done_pending = 0;
    if (!g->busy)
        return;
    while (!g->row_ready && used < GEN_BUDGET) {           /* порция счёта */
        g->row[g->x] = g->kind >= GK_PLASMA ? pix(g, g->x, g->y, &used) : color(g, point(g, g->x, g->y, &used));
        if (++g->x >= g->w) { g->x = 0; g->row_ready = 1; }
    }
    g->t_iter += used;
    if (g->row_ready) {
        uint8_t d[2 + GEN_W_MAX];
        unsigned n;
        gn_put16(d, g->y);
        n = pack(g, d + 2);
        if (!chan_event(ch, SVC_GEN, GN_EV_ROW, d, n + 2))
            return;                                        /* выход занят -- строка ждёт */
        g->row_ready = 0;
        if (++g->y >= g->h) {                              /* кадр готов: итераций, точек */
            g->busy = 0;
            gn_put32(g->done, g->t_iter);
            gn_put32(g->done + 4, (uint32_t)g->w * g->h);
            g->done_pending = !chan_event(ch, SVC_GEN, GN_EV_DONE, g->done, 8);
        }
    }
}

/* ------------------------------------------------------------------ */
void gen_init(gen_t* g)
{
    memset(g, 0, sizeof(*g));
    gen_reset(g);
}

void gen_reset(gen_t* g)
{
    g->busy = 0;
    g->done_pending = 0;
    g->row_ready = 0;
    g->kind = 0;
    g->fmt = GF_4BPP;
    g->colors = 15;
    g->w = 208;
    g->h = 150;
    g->iter = 64;
    view_default(g);
}

int gen_register(gen_t* g, chan_t* ch)
{
    chan_svc_t s;
    memset(&s, 0, sizeof(s));
    s.id = SVC_GEN;
    s.ver = GEN_VER;
    s.ctx = g;
    s.begin = gn_begin;
    s.exec = gn_exec;
    s.poll = gn_poll;
    return chan_add_svc(ch, &s);
}
