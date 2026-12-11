/* svc_net.c -- карта ARGON: служба 1 NET канала v3 (см. svc_net.h). Переносимый C: прошивка, эмулятор, стенд. Ядро 0. */
#include "svc_net.h"
#include <string.h>

#define NET_NTP_DEFAULT "pool.ntp.org"

static void nt_put16(uint8_t* d, unsigned v) { d[0] = (uint8_t)v; d[1] = (uint8_t)(v >> 8); }
static unsigned nt_get16(const uint8_t* d) { return d[0] | ((unsigned)d[1] << 8); }

static int nt_parse_ip(const char* s, uint8_t ip[4])       /* 1 -- запись a.b.c.d */
{
    int k = 0;
    unsigned v = 0, digits = 0;
    for (;; s++) {
        if (*s >= '0' && *s <= '9') {
            v = v * 10 + (unsigned)(*s - '0');
            if (++digits > 3 || v > 255) return 0;
        } else if (*s == '.' || *s == 0) {
            if (!digits || k > 3) return 0;
            ip[k++] = (uint8_t)v;
            v = 0; digits = 0;
            if (*s == 0) break;
        } else
            return 0;
    }
    return k == 4;
}

/* Счётчики TCP для USB netstat; до следующего OPEN/LISTEN, в протокол не входят. */
static void nt_diag_reset(nsock_t* s)
{
    s->diag_rx = s->diag_data = s->diag_frames = s->diag_closed = 0;
    s->diag_last_rx = s->diag_last_data = 0;
}

static void nt_diag_read(nsock_t* s, size_t k)
{
    s->diag_rx += (uint32_t)k;
    s->diag_last_rx = (uint16_t)k;
}

static void nt_diag_data(nsock_t* s)
{
    s->diag_data += s->rx_n - 1;
    s->diag_frames++;
    s->diag_last_data = s->rx_n - 1;
}

static void nt_close_sock(net_t* n, int i)
{
    nsock_t* s = &n->s[i];
    if (n->b && s->st != NK_FREE && s->st != NK_RESOLVE) n->b->close(n->b->ctx, i);
    if (n->res_owner == i) n->res_owner = -1;               /* ответ DNS для него -- выбросить */
    s->st = NK_FREE;
    s->opened_ev = s->closed_ev = 0;
    s->tx_n = s->rx_n = 0;
}

void net_init(net_t* n, const netb_t* b)
{
    memset(n, 0, sizeof(*n));
    n->b = b;
    n->res_owner = -1;
    n->link_sent = -1;
}

void net_reset(net_t* n)
{
    int i;
    for (i = 0; i < NET_NSOCK; i++) nt_close_sock(n, i);
    n->res_owner = -1;
    n->res_pending = n->ntp_pending = n->acc_pending = 0;
    n->ntp_busy = 0;
    n->link_sent = -1;
}

static int nt_free_sock(const net_t* n)
{
    int i;
    for (i = 0; i < NET_NSOCK; i++)
        if (n->s[i].st == NK_FREE && !n->s[i].closed_ev) return i;
    return -1;
}

/* соединение по готовому адресу */
static void nt_connect(net_t* n, int i)
{
    nsock_t* s = &n->s[i];
    if (n->b->connect(n->b->ctx, i, s->ip, s->port)) s->st = NK_CONNECT;
    else { s->st = NK_FREE; s->closed_ev = 1; s->reason = NR_REFUSED; }
}

/* CONFIG: ответ -- флаги, IP, маска, шлюз, DNS1, DNS2 */
static void nt_cfg_out(const netb_t* nb, uint8_t* r)
{
    net_ifcfg_t c;
    memset(&c, 0, sizeof(c));
    if (nb && nb->getcfg) nb->getcfg(nb->ctx, &c);
    r[0] = c.flags;
    memcpy(r + 1, c.ip, 4); memcpy(r + 5, c.mask, 4); memcpy(r + 9, c.gw, 4);
    memcpy(r + 13, c.dns[0], 4); memcpy(r + 17, c.dns[1], 4);
}

/* CONFIG: задать. Смена адреса -- все сокеты службы закрыты (CLOSED, причина LINK), RESOLVE -- ENOENT */
static int nt_config(net_t* n, const uint8_t* b)
{
    const netb_t* nb = n->b;
    net_ifcfg_t c;
    unsigned what = b[0];
    int i;
    if (!what || (what & ~(unsigned)(NW_ADDR | NW_DNS)) || (b[1] & ~NC_DHCP)) return CH_EARG;
    memset(&c, 0, sizeof(c));
    c.flags = b[1];
    memcpy(c.ip, b + 2, 4); memcpy(c.mask, b + 6, 4); memcpy(c.gw, b + 10, 4);
    memcpy(c.dns[0], b + 14, 4); memcpy(c.dns[1], b + 18, 4);
    if ((what & NW_ADDR) && !(c.flags & NC_DHCP) && !(c.ip[0] | c.ip[1] | c.ip[2] | c.ip[3])) return CH_EARG;
    if (!nb->setcfg) return CH_ECMD;
    if (what & NW_ADDR) {
        for (i = 0; i < NET_NSOCK; i++) {
            nsock_t* s = &n->s[i];
            if (s->st == NK_FREE) continue;
            nt_close_sock(n, i);
            s->closed_ev = 1;
            s->reason = NR_LINK;
        }
        if (n->res_owner == NET_NSOCK) {                        /* RESOLVE не кончился */
            n->res_owner = -1;
            n->res_ev[0] = CH_ENOENT;
            memset(n->res_ev + 1, 0, 4);
            n->res_pending = 1;
        }
    }
    return nb->setcfg(nb->ctx, what, &c) ? CH_OK : CH_EIO;
}

/* ------------------------------------------------------------------ команды */
static int nt_begin(void* ctx, unsigned num, unsigned len)
{
    (void)ctx;
    switch (num) {
    case NT_STATUS: return len == 0 ? CH_OK : CH_EARG;
    case NT_RESOLVE: return len >= 1 && len <= NET_NAME_MAX ? CH_OK : CH_EARG;
    case NT_OPEN: return len >= 4 && len <= 3 + NET_NAME_MAX ? CH_OK : CH_EARG;
    case NT_SEND: return len >= 1 && len <= 1 + NET_TXBUF && len <= CHAN_BODY_MAX ? CH_OK : CH_EARG;
    case NT_CLOSE: return len == 1 ? CH_OK : CH_EARG;
    case NT_LISTEN: return len == 2 ? CH_OK : CH_EARG;
    case NT_TIME: return len <= NET_NAME_MAX ? CH_OK : CH_EARG;
    case NT_CONFIG: return len == 0 || len == NET_CFG_SET ? CH_OK : CH_EARG;
    default: return CH_ECMD;
    }
}

static int nt_exec(void* ctx, unsigned num, const uint8_t* b, unsigned len, uint8_t* r, unsigned* rn)
{
    net_t* n = (net_t*)ctx;
    const netb_t* nb = n->b;
    int i;
    *rn = 0;
    if (num == NT_STATUS) {
        r[0] = (uint8_t)(nb && nb->link(nb->ctx));
        memset(r + 1, 0, 22);
        if (nb) nb->info(nb->ctx, r + 1);
        r[23] = NET_NSOCK;
        for (i = 0; i < NET_NSOCK; i++) r[24 + i] = n->s[i].st;
        *rn = 24 + NET_NSOCK;
        return CH_OK;
    }
    if (!nb) return CH_ESTATE;
    if (num == NT_CONFIG) {
        int rc = len ? nt_config(n, b) : CH_OK;
        if (rc != CH_OK) return rc;
        nt_cfg_out(nb, r);
        *rn = NET_CFG_LEN;
        return CH_OK;
    }
    switch (num) {
    case NT_RESOLVE: {
        char name[NET_NAME_MAX + 1];
        if (n->res_owner >= 0 || n->res_pending) return CH_EBUSY;
        memcpy(name, b, len);
        name[len] = 0;
        if (nt_parse_ip(name, n->res_ev + 1)) {               /* уже адрес */
            n->res_ev[0] = CH_OK;
            n->res_pending = 1;
            return CH_OK;
        }
        if (!nb->resolve_start(nb->ctx, name)) return CH_EIO;
        n->res_owner = NET_NSOCK;
        return CH_OK;
    }
    case NT_OPEN: {
        nsock_t* s;
        unsigned nl = len - 3;
        if (b[0] & ~NF_UDP) return CH_EARG;
        i = nt_free_sock(n);
        if (i < 0) return CH_EBUSY;
        s = &n->s[i];
        nt_diag_reset(s);
        memset(s->ip, 0, 4);
        s->port = (uint16_t)nt_get16(b + 1);
        s->tx_n = s->rx_n = 0;
        s->opened_ev = s->closed_ev = 0;
        memcpy(s->name, b + 3, nl);
        s->name[nl] = 0;
        if (b[0] & NF_UDP) {
            if (!nt_parse_ip(s->name, s->ip)) return CH_EARG;      /* UDP -- только адрес */
            s->lport = (uint16_t)(49300 + i);
            if (!nb->udp(nb->ctx, i, s->lport)) return CH_EIO;
            s->st = NK_UDP;
        } else if (nt_parse_ip(s->name, s->ip)) {
            nt_connect(n, i);
            if (s->st == NK_FREE) { s->closed_ev = 0; return CH_EIO; }
        } else
            s->st = NK_RESOLVE;                                /* DNS -- когда освободится (poll) */
        r[0] = (uint8_t)i;
        *rn = 1;
        return CH_OK;
    }
    case NT_SEND: {
        nsock_t* s;
        unsigned k = len - 1;
        if (b[0] >= NET_NSOCK) return CH_ENOENT;
        s = &n->s[b[0]];
        if (s->st != NK_OPEN && s->st != NK_UDP) return CH_ESTATE;
        if (s->st == NK_UDP) {                                  /* дейтаграмма -- сразу целиком */
            if (nb->sendto(nb->ctx, b[0], s->ip, s->port, b + 1, k) != k) return CH_WAIT;
            n->bytes_out += k;
            return CH_OK;
        }
        if (NET_TXBUF - s->tx_n < k) return CH_WAIT;           /* очередь в сеть полна -- канал ждёт */
        memcpy(s->tx + s->tx_n, b + 1, k);
        s->tx_n = (uint16_t)(s->tx_n + k);
        return CH_OK;
    }
    case NT_CLOSE:
        if (b[0] >= NET_NSOCK) return CH_ENOENT;
        if (n->s[b[0]].st == NK_FREE) return CH_ENOENT;
        nt_close_sock(n, b[0]);
        return CH_OK;
    case NT_LISTEN:
        i = nt_free_sock(n);
        if (i < 0) return CH_EBUSY;
        nt_diag_reset(&n->s[i]);
        n->s[i].lport = (uint16_t)nt_get16(b);
        n->s[i].tx_n = n->s[i].rx_n = 0;
        n->s[i].opened_ev = n->s[i].closed_ev = 0;
        if (!nb->listen(nb->ctx, i, n->s[i].lport)) return CH_EIO;
        n->s[i].st = NK_LISTEN;
        r[0] = (uint8_t)i;
        *rn = 1;
        return CH_OK;
    case NT_TIME: {
        char host[NET_NAME_MAX + 1];
        if (n->ntp_busy || n->ntp_pending) return CH_EBUSY;
        if (!nb->ntp_start) return CH_ESTATE;
        if (len) { memcpy(host, b, len); host[len] = 0; } else strcpy(host, NET_NTP_DEFAULT);
        if (!nb->ntp_start(nb->ctx, host)) return CH_EIO;
        n->ntp_busy = 1;
        return CH_OK;
    }
    }
    return CH_ECMD;
}

/* ------------------------------------------------------------------ события */
static void nt_poll(void* ctx, chan_t* ch)
{
    net_t* n = (net_t*)ctx;
    const netb_t* nb = n->b;
    int i, l;
    if (!nb) return;
    l = nb->link(nb->ctx) ? 1 : 0;                              /* LINK: событие при смене (начальное -- STATUS) */
    if (n->link_sent < 0)
        n->link_sent = l;
    else if (l != n->link_sent) {
        uint8_t d = (uint8_t)l;
        if (chan_event(ch, SVC_NET, NE_LINK, &d, 1)) n->link_sent = l;
    }
    /* DNS: RESOLVE или OPEN по имени; освободился -- следующий сокет в очереди */
    if (n->res_owner >= 0) {
        uint8_t ip[4];
        int r = nb->resolve_poll(nb->ctx, ip);
        if (r != 0) {
            if (n->res_owner == NET_NSOCK) {
                n->res_ev[0] = r > 0 ? CH_OK : CH_ENOENT;
                memcpy(n->res_ev + 1, r > 0 ? ip : (const uint8_t*)"\0\0\0\0", 4);
                n->res_pending = 1;
            } else {
                nsock_t* s = &n->s[n->res_owner];
                if (r > 0) { memcpy(s->ip, ip, 4); nt_connect(n, n->res_owner); }
                else { s->st = NK_FREE; s->closed_ev = 1; s->reason = NR_RESOLVE; }
            }
            n->res_owner = -1;
        }
    }
    if (n->res_owner < 0 && !n->res_pending)
        for (i = 0; i < NET_NSOCK; i++)
            if (n->s[i].st == NK_RESOLVE) {
                if (nb->resolve_start(nb->ctx, n->s[i].name)) n->res_owner = i;
                else { n->s[i].st = NK_FREE; n->s[i].closed_ev = 1; n->s[i].reason = NR_RESOLVE; }
                break;
            }
    if (n->res_pending && chan_event(ch, SVC_NET, NE_RESOLVED, n->res_ev, 5)) n->res_pending = 0;
    /* SNTP */
    if (n->ntp_busy) {
        int64_t t = 0;
        int r = nb->ntp_poll(nb->ctx, &t);
        if (r != 0) {
            uint32_t u = r > 0 ? (uint32_t)t : 0;
            n->ntp_ev[0] = r > 0 ? CH_OK : CH_ETIME;
            nt_put16(n->ntp_ev + 1, u & 0xFFFFu);
            nt_put16(n->ntp_ev + 3, u >> 16);
            n->ntp_pending = 1;
            n->ntp_busy = 0;
        }
    }
    if (n->ntp_pending && chan_event(ch, SVC_NET, NE_TIME, n->ntp_ev, 5)) n->ntp_pending = 0;
    if (n->acc_pending && chan_event(ch, SVC_NET, NE_ACCEPT, n->acc_ev, 8)) n->acc_pending = 0;
    /* сокеты */
    for (i = 0; i < NET_NSOCK; i++) {
        nsock_t* s = &n->s[i];
        int bs;
        if (s->closed_ev) {                                     /* CLOSED ждёт места */
            uint8_t d[2] = { (uint8_t)i, s->reason };
            if (s->rx_n) {                                      /* сначала недоставленные данные */
                if (!chan_event(ch, SVC_NET, NE_DATA, s->rx, s->rx_n)) continue;
                nt_diag_data(s);
                s->rx_n = 0;
            }
            if (chan_event(ch, SVC_NET, NE_CLOSED, d, 2)) { s->closed_ev = 0; s->diag_closed++; }
            continue;
        }
        if (s->st == NK_FREE || s->st == NK_RESOLVE) continue;
        bs = nb->state(nb->ctx, i);
        if (s->st == NK_CONNECT) {
            if (bs == NB_OPEN) { s->st = NK_OPEN; s->opened_ev = 1; }
            else if (bs == NB_FAILED || bs == NB_CLOSED || bs == NB_FREE) {
                nb->close(nb->ctx, i);
                s->st = NK_FREE; s->closed_ev = 1; s->reason = NR_REFUSED;
                continue;
            }
        }
        if (s->st == NK_LISTEN && bs == NB_OPEN && !n->acc_pending) {   /* входящее: этот сокет -- соединение */
            int j = nt_free_sock(n);
            uint16_t pp = 0;
            s->st = NK_OPEN;
            n->acc_ev[0] = (uint8_t)i;
            n->acc_ev[1] = 0377;
            if (j >= 0 && j != i && nb->listen(nb->ctx, j, s->lport)) {
                nt_diag_reset(&n->s[j]);
                n->s[j].st = NK_LISTEN;
                n->s[j].lport = s->lport;
                n->s[j].tx_n = n->s[j].rx_n = 0;
                n->acc_ev[1] = (uint8_t)j;
            }
            nb->peer(nb->ctx, i, n->acc_ev + 2, &pp);
            nt_put16(n->acc_ev + 6, pp);
            n->acc_pending = !chan_event(ch, SVC_NET, NE_ACCEPT, n->acc_ev, 8);
        }
        if (s->opened_ev) {
            uint8_t d = (uint8_t)i;
            if (!chan_event(ch, SVC_NET, NE_OPENED, &d, 1)) continue;
            s->opened_ev = 0;
        }
        if (s->st == NK_OPEN) {
            if (s->tx_n) {                                      /* в сеть */
                size_t k = nb->send(nb->ctx, i, s->tx, s->tx_n);
                if (k) {
                    memmove(s->tx, s->tx + k, s->tx_n - k);
                    s->tx_n = (uint16_t)(s->tx_n - k);
                    n->bytes_out += (uint32_t)k;
                }
            }
            if (!s->rx_n) {                                     /* из сети -- событием DATA */
                size_t k = nb->recv(nb->ctx, i, s->rx + 1, NET_DATA_MAX);
                if (k) { nt_diag_read(s, k); s->rx[0] = (uint8_t)i; s->rx_n = (uint16_t)(k + 1); n->bytes_in += (uint32_t)k; }
            }
            if (s->rx_n && chan_event(ch, SVC_NET, NE_DATA, s->rx, s->rx_n)) {
                nt_diag_data(s);
                s->rx_n = 0;
            }
            if (!s->rx_n && (bs == NB_CLOSED || bs == NB_FAILED || bs == NB_FREE)) {   /* разрыв -- после данных */
                size_t k = nb->recv(nb->ctx, i, s->rx + 1, NET_DATA_MAX);
                if (k) { nt_diag_read(s, k); s->rx[0] = (uint8_t)i; s->rx_n = (uint16_t)(k + 1); n->bytes_in += (uint32_t)k; continue; }
                nb->close(nb->ctx, i);
                s->st = NK_FREE; s->tx_n = 0; s->closed_ev = 1; s->reason = NR_PEER;
            }
        } else if (s->st == NK_UDP) {
            if (!s->rx_n) {
                uint16_t pp = 0;
                int k = nb->recvfrom(nb->ctx, i, s->rx + 1, &pp, s->rx + 7, NET_DATA_MAX);
                if (k >= 0) {
                    s->rx[0] = (uint8_t)i;
                    nt_put16(s->rx + 5, pp);
                    s->rx_n = (uint16_t)(k + 7);
                    n->bytes_in += (uint32_t)k;
                }
            }
            if (s->rx_n && chan_event(ch, SVC_NET, NE_DATA, s->rx, s->rx_n)) {
                s->rx_n = 0;
            }
        }
    }
}

int net_register(net_t* n, chan_t* ch)
{
    chan_svc_t s;
    memset(&s, 0, sizeof(s));
    s.id = SVC_NET;
    s.ver = NET_VER;
    s.ctx = n;
    s.begin = nt_begin;
    s.exec = nt_exec;
    s.poll = nt_poll;
    return chan_add_svc(ch, &s);
}
