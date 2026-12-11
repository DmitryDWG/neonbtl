/*  This file is part of NEONBTL.
    NEONBTL is free software: you can redistribute it and/or modify it under the terms
of the GNU Lesser General Public License as published by the Free Software Foundation,
either version 3 of the License, or (at your option) any later version.
    NEONBTL is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
See the GNU Lesser General Public License for more details.
    You should have received a copy of the GNU Lesser General Public License along with
NEONBTL. If not, see <http://www.gnu.org/licenses/>. */

// CardT16Net.cpp -- NEONBTL-NG: host sockets of the ARGON "virtual modem", see CardT16Net.h.

#define _WINSOCK_DEPRECATED_NO_WARNINGS  // inet_addr
#include "stdafx.h"
#include <winsock2.h>
#include <ws2tcpip.h>
#include "CardT16Net.h"

#pragma comment(lib, "ws2_32.lib")

namespace
{
const uintptr_t NOSOCK = ~(uintptr_t)0;
bool g_wsa = false;
}

namespace
{
bool WsaUp() { if (!g_wsa) { WSADATA w; if (WSAStartup(MAKEWORD(2, 2), &w) != 0) return false; g_wsa = true; } return true; }

// v3 NET (ADR-0181): the network below the service (svc_net.h, netb_t) on host sockets; ctx = CCardT16Net
CCardT16Net* N(void* c) { return (CCardT16Net*)c; }
const uint8_t IP_LO[4] = { 127, 0, 0, 1 }, IP_ANY[4] = { 0, 0, 0, 0 };

int NbLink(void* c) { (void)c; return 1; }
void NbInfo(void* c, uint8_t o[22])
{
    // IP / mask / gateway / DNS -- as set by CONFIG (start: 127.0.0.1, 255.0.0.0, none, none), MAC 02:4E:45:4F:4E:16 ("NEON")
    static const uint8_t mac[6] = { 2, 0x4E, 0x45, 0x4F, 0x4E, 0x16 };
    const net_ifcfg_t& k = N(c)->m_cfg;
    ::memcpy(o, k.ip, 4); ::memcpy(o + 4, k.mask, 4); ::memcpy(o + 8, k.gw, 4); ::memcpy(o + 12, k.dns[0], 4);
    ::memcpy(o + 16, mac, 6);
}
// CONFIG (ADR-0201): the settings are only kept and shown -- host sockets do not depend on them. DHCP "gives" 127.0.0.1/8.
void NbGetCfg(void* c, net_ifcfg_t* o) { *o = N(c)->m_cfg; }
int NbSetCfg(void* c, unsigned what, const net_ifcfg_t* n)
{
    net_ifcfg_t& k = N(c)->m_cfg;
    if (what & NW_ADDR)
    {
        k.flags = (uint8_t)((k.flags & NC_DNSMAN) | NC_ADDR | (n->flags & NC_DHCP));
        if (n->flags & NC_DHCP)
        {
            ::memcpy(k.ip, IP_LO, 4);
            static const uint8_t m8[4] = { 255, 0, 0, 0 };
            ::memcpy(k.mask, m8, 4); ::memset(k.gw, 0, 4);
        }
        else { ::memcpy(k.ip, n->ip, 4); ::memcpy(k.mask, n->mask, 4); ::memcpy(k.gw, n->gw, 4); }
    }
    if (what & NW_DNS)
    {
        bool man = false;
        for (int i = 0; i < 4; i++) man = man || n->dns[0][i] != 0 || n->dns[1][i] != 0;
        k.flags = (uint8_t)((k.flags & ~NC_DNSMAN) | (man ? NC_DNSMAN : 0));
        if (man) ::memcpy(k.dns, n->dns, sizeof(k.dns)); else ::memset(k.dns, 0, sizeof(k.dns));
        if (man && (k.dns[0][0] | k.dns[0][1] | k.dns[0][2] | k.dns[0][3]) == 0)
        { ::memcpy(k.dns[0], k.dns[1], 4); ::memset(k.dns[1], 0, 4); }
    }
    return 1;
}
int NbResolveStart(void* c, const char* name)
{
    CCardT16Net* n = N(c);
    n->m_resState = -1;
    if (::_stricmp(name, "localhost") == 0) { ::memcpy(n->m_resIp, IP_LO, 4); n->m_resState = 1; return 1; }
    if (!n->AllowAny() || !WsaUp()) return 1;  // no DNS traffic of the host unless any address is allowed: ENOENT
    addrinfo hints, *res = nullptr;
    ::memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    if (getaddrinfo(name, nullptr, &hints, &res) == 0 && res != nullptr)
    {
        ::memcpy(n->m_resIp, &((sockaddr_in*)res->ai_addr)->sin_addr, 4);
        n->m_resState = 1;
    }
    if (res != nullptr) freeaddrinfo(res);
    return 1;
}
int NbResolvePoll(void* c, uint8_t ip[4])
{
    CCardT16Net* n = N(c);
    int r = n->m_resState;
    if (r > 0) ::memcpy(ip, n->m_resIp, 4);
    n->m_resState = 0;
    return r > 0 ? 1 : -1;
}
SOCKET NbSocket(int type)
{
    if (!WsaUp()) return INVALID_SOCKET;
    SOCKET s = socket(AF_INET, type, type == SOCK_STREAM ? IPPROTO_TCP : IPPROTO_UDP);
    if (s == INVALID_SOCKET) return s;
    u_long nb = 1;
    ioctlsocket(s, FIONBIO, &nb);
    return s;
}
void NbAddr(sockaddr_in& a, const uint8_t ip[4], uint16_t port)
{
    ::memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    ::memcpy(&a.sin_addr, ip, 4);
}
void NbNoDelay(SOCKET h) { BOOL nd = TRUE; setsockopt(h, IPPROTO_TCP, TCP_NODELAY, (const char*)&nd, sizeof(nd)); }
int NbConnect(void* c, int s, const uint8_t ip[4], uint16_t port)
{
    CCardT16Net* n = N(c);
    n->NsClose(s);
    if (!n->Allowed(ip)) return 0;  // safety: only 127.x by default
    SOCKET h = NbSocket(SOCK_STREAM);
    if (h == INVALID_SOCKET) return 0;
    sockaddr_in a;
    NbAddr(a, ip, port);
    if (connect(h, (sockaddr*)&a, sizeof(a)) != 0 && WSAGetLastError() != WSAEWOULDBLOCK) { closesocket(h); return 0; }
    CCardT16Net::NetSock& k = n->m_ns[s];
    k.h = (uintptr_t)h;
    k.st = NB_CONNECTING;
    ::memcpy(k.ip, ip, 4);
    k.port = port;
    return 1;
}
int NbListen(void* c, int s, uint16_t port)
{
    CCardT16Net* n = N(c);
    n->NsClose(s);
    SOCKET h = NbSocket(SOCK_STREAM);
    if (h == INVALID_SOCKET) return 0;
    BOOL on = TRUE;
    setsockopt(h, SOL_SOCKET, SO_REUSEADDR, (const char*)&on, sizeof(on));
    sockaddr_in a;
    NbAddr(a, n->AllowAny() ? IP_ANY : IP_LO, port);
    if (bind(h, (sockaddr*)&a, sizeof(a)) != 0 || listen(h, 1) != 0) { closesocket(h); return 0; }
    n->m_ns[s].h = (uintptr_t)h;
    n->m_ns[s].st = NB_LISTEN;
    return 1;
}
int NbUdp(void* c, int s, uint16_t lport)
{
    CCardT16Net* n = N(c);
    (void)lport;  // the host picks a free port
    n->NsClose(s);
    SOCKET h = NbSocket(SOCK_DGRAM);
    if (h == INVALID_SOCKET) return 0;
    sockaddr_in a;
    NbAddr(a, n->AllowAny() ? IP_ANY : IP_LO, 0);
    if (bind(h, (sockaddr*)&a, sizeof(a)) != 0) { closesocket(h); return 0; }
    n->m_ns[s].h = (uintptr_t)h;
    n->m_ns[s].st = NB_UDP;
    return 1;
}
int NbState(void* c, int s)
{
    CCardT16Net::NetSock& k = N(c)->m_ns[s];
    SOCKET h = (SOCKET)k.h;
    if (k.st == NB_CONNECTING)
    {
        fd_set ws, es;
        FD_ZERO(&ws); FD_ZERO(&es);
        FD_SET(h, &ws); FD_SET(h, &es);
        timeval tv = { 0, 0 };
        if (select(0, nullptr, &ws, &es, &tv) > 0)
        {
            if (FD_ISSET(h, &es)) k.st = NB_FAILED;
            else { NbNoDelay(h); k.st = NB_OPEN; }
        }
    }
    else if (k.st == NB_LISTEN)  // incoming: the connection takes the place of the listener (as on the W5500)
    {
        sockaddr_in a;
        int al = sizeof(a);
        SOCKET cl = accept(h, (sockaddr*)&a, &al);
        if (cl != INVALID_SOCKET)
        {
            u_long nb = 1;
            ioctlsocket(cl, FIONBIO, &nb);
            NbNoDelay(cl);
            closesocket(h);
            k.h = (uintptr_t)cl;
            ::memcpy(k.ip, &a.sin_addr, 4);
            k.port = ntohs(a.sin_port);
            k.st = NB_OPEN;
        }
    }
    return k.st;
}
void NbPeer(void* c, int s, uint8_t ip[4], uint16_t* port) { ::memcpy(ip, N(c)->m_ns[s].ip, 4); *port = N(c)->m_ns[s].port; }
size_t NbSend(void* c, int s, const uint8_t* p, size_t k)
{
    CCardT16Net::NetSock& ns = N(c)->m_ns[s];
    if (ns.st != NB_OPEN) return 0;
    int r = send((SOCKET)ns.h, (const char*)p, (int)k, 0);
    if (r > 0) return (size_t)r;
    if (WSAGetLastError() != WSAEWOULDBLOCK) ns.st = NB_CLOSED;
    return 0;
}
size_t NbRecv(void* c, int s, uint8_t* p, size_t max)
{
    CCardT16Net::NetSock& ns = N(c)->m_ns[s];
    if (ns.st != NB_OPEN) return 0;
    int r = recv((SOCKET)ns.h, (char*)p, (int)max, 0);
    if (r > 0) return (size_t)r;
    if (r == 0 || WSAGetLastError() != WSAEWOULDBLOCK) ns.st = NB_CLOSED;  // closed by the remote: CLOSED after the data
    return 0;
}
size_t NbSendTo(void* c, int s, const uint8_t ip[4], uint16_t port, const uint8_t* p, size_t k)
{
    CCardT16Net* n = N(c);
    if (n->m_ns[s].st != NB_UDP) return 0;
    if (!n->Allowed(ip)) return k;  // dropped, as a datagram the network did not deliver
    sockaddr_in a;
    NbAddr(a, ip, port);
    int r = sendto((SOCKET)n->m_ns[s].h, (const char*)p, (int)k, 0, (sockaddr*)&a, sizeof(a));
    return r == (int)k ? k : 0;
}
int NbRecvFrom(void* c, int s, uint8_t ip[4], uint16_t* port, uint8_t* p, size_t max)
{
    CCardT16Net::NetSock& ns = N(c)->m_ns[s];
    if (ns.st != NB_UDP) return -1;
    sockaddr_in a;
    int al = sizeof(a);
    int r = recvfrom((SOCKET)ns.h, (char*)p, (int)max, 0, (sockaddr*)&a, &al);
    if (r < 0) return -1;
    ::memcpy(ip, &a.sin_addr, 4);
    *port = ntohs(a.sin_port);
    return r;
}
void NbClose(void* c, int s) { N(c)->NsClose(s); }
int NbNtpStart(void* c, const char* host)  // the time of the host clock (or --t16-ntp), as AT+NTP of the modem
{
    CCardT16Net* n = N(c);
    n->m_ntpState = n->NtpTime(host, n->m_ntpValue) ? 1 : -1;
    return 1;
}
int NbNtpPoll(void* c, int64_t* t)
{
    CCardT16Net* n = N(c);
    int r = n->m_ntpState;
    n->m_ntpState = 0;
    if (r > 0) *t = n->m_ntpValue;
    return r > 0 ? 1 : -1;
}
}

CCardT16Net::CCardT16Net()
    : m_card(nullptr), m_sock(NOSOCK), m_state(0), m_allowAny(false), m_in(0), m_out(0)
{
    for (int i = 0; i < NET_NSOCK; i++) { m_ns[i].h = NOSOCK; m_ns[i].st = NB_FREE; }
    m_nb = { this, NbLink, NbInfo, NbResolveStart, NbResolvePoll, NbConnect, NbListen, NbUdp, NbState, NbPeer,
             NbSend, NbRecv, NbSendTo, NbRecvFrom, NbClose, NbNtpStart, NbNtpPoll, NbGetCfg, NbSetCfg };
    static const net_ifcfg_t c0 = { NC_ADDR, { 127, 0, 0, 1 }, { 255, 0, 0, 0 }, { 0, 0, 0, 0 }, { { 0, 0, 0, 0 }, { 0, 0, 0, 0 } } };
    m_cfg = c0;
}

CCardT16Net::~CCardT16Net()
{
    if (m_sock != NOSOCK) closesocket((SOCKET)m_sock);
    for (int i = 0; i < NET_NSOCK; i++) NsClose(i);
}

void CCardT16Net::Attach(CCardT16* card)
{
    if (m_card != nullptr && m_card != card) m_card->SetNetB(nullptr);
    for (int i = 0; i < NET_NSOCK; i++) NsClose(i);
    m_card = card;
    if (card) { card->SetNet(this); card->SetNetB(&m_nb); }
}

void CCardT16Net::NsClose(int s)
{
    if (m_ns[s].h != NOSOCK) closesocket((SOCKET)m_ns[s].h);
    m_ns[s].h = NOSOCK;
    m_ns[s].st = NB_FREE;
}

bool CCardT16Net::Connect(const std::string& host, int port)
{
    if (!WsaUp()) return false;
    if (m_sock != NOSOCK) { closesocket((SOCKET)m_sock); m_sock = NOSOCK; }
    sockaddr_in a;
    ::memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons((u_short)port);
    if (host == "localhost")
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    else
    {
        unsigned long ip = inet_addr(host.c_str());  // inet_pton needs Vista+ (the project also targets XP)
        if (ip == INADDR_NONE)
        {
            if (!m_allowAny) { m_refused = host; return false; }  // names other than localhost only when any address is allowed
            addrinfo hints, *res = nullptr;
            ::memset(&hints, 0, sizeof(hints));
            hints.ai_family = AF_INET;
            hints.ai_socktype = SOCK_STREAM;
            if (getaddrinfo(host.c_str(), nullptr, &hints, &res) != 0 || res == nullptr) { m_refused = host; return false; }
            ip = ((sockaddr_in*)res->ai_addr)->sin_addr.s_addr;
            freeaddrinfo(res);
        }
        a.sin_addr.s_addr = ip;
    }
    if (!m_allowAny && ntohl(a.sin_addr.s_addr) != INADDR_LOOPBACK)  // safety: only 127.0.0.1 by default
    {
        m_refused = host;
        return false;
    }
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return false;
    u_long nb = 1;
    ioctlsocket(s, FIONBIO, &nb);
    if (connect(s, (sockaddr*)&a, sizeof(a)) != 0 && WSAGetLastError() != WSAEWOULDBLOCK)
    {
        closesocket(s);
        return false;
    }
    m_sock = (uintptr_t)s;
    m_state = 1;
    m_peer = host + ":" + std::to_string(port);
    m_pendingIn.clear();
    m_pendingOut.clear();
    return true;
}

void CCardT16Net::Close()
{
    if (m_sock != NOSOCK)
    {
        shutdown((SOCKET)m_sock, SD_BOTH);
        closesocket((SOCKET)m_sock);
        m_sock = NOSOCK;
    }
    m_state = 0;
    m_pendingIn.clear();
    m_pendingOut.clear();
}

void CCardT16Net::Poll()
{
    if (m_card == nullptr || m_sock == NOSOCK)
        return;
    SOCKET s = (SOCKET)m_sock;
    if (m_state == 1)
    {
        fd_set ws, es;
        FD_ZERO(&ws); FD_ZERO(&es);
        FD_SET(s, &ws); FD_SET(s, &es);
        timeval tv = { 0, 0 };
        if (select(0, nullptr, &ws, &es, &tv) <= 0)
            return;  // still connecting
        if (FD_ISSET(s, &es))
        {
            Close();
            m_card->NetConnected(false);
            return;
        }
        BOOL nodelay = TRUE;
        setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char*)&nodelay, sizeof(nodelay));
        m_state = 2;
        m_card->NetConnected(true);
    }
    // to the remote
    uint8_t buf[2048];
    size_t n = m_card->NetTakeTx(buf, sizeof(buf));
    if (n) m_pendingOut.append((const char*)buf, n);
    while (!m_pendingOut.empty())
    {
        int k = send(s, m_pendingOut.data(), (int)m_pendingOut.size(), 0);
        if (k > 0) { m_out += k; m_pendingOut.erase(0, k); continue; }
        if (k < 0 && WSAGetLastError() == WSAEWOULDBLOCK) break;
        Close();
        m_card->NetClosed();
        return;
    }
    // from the remote (only as much as the card RX FIFO takes: TCP flow control does the rest)
    if (!m_pendingIn.empty())
    {
        size_t t = m_card->NetReceive((const uint8_t*)m_pendingIn.data(), m_pendingIn.size());
        m_pendingIn.erase(0, t);
    }
    while (m_pendingIn.empty())
    {
        int k = recv(s, (char*)buf, sizeof(buf), 0);
        if (k > 0)
        {
            m_in += k;
            size_t t = m_card->NetReceive(buf, (size_t)k);
            if (t < (size_t)k) m_pendingIn.assign((const char*)buf + t, k - t);
            continue;
        }
        if (k == 0 || WSAGetLastError() != WSAEWOULDBLOCK)  // closed by the remote
        {
            Close();
            m_card->NetClosed();
        }
        break;
    }
}
