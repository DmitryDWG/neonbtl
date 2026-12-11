/*  This file is part of NEONBTL.
    NEONBTL is free software: you can redistribute it and/or modify it under the terms
of the GNU Lesser General Public License as published by the Free Software Foundation,
either version 3 of the License, or (at your option) any later version.
    NEONBTL is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
See the GNU Lesser General Public License for more details.
    You should have received a copy of the GNU Lesser General Public License along with
NEONBTL. If not, see <http://www.gnu.org/licenses/>. */

// CardT16Net.h -- NEONBTL-NG: host sockets for the "virtual modem" of the ARGON card (emubase/CardT16.cpp): ATDT host:port opens an
// OUTGOING TCP connection (non-blocking Winsock), polled once per frame. Only 127.0.0.1 / localhost is allowed unless the user
// explicitly allows any address (GUI ini CardT16NetAny=1, bench --t16-net-any).
// v3 service NET (ADR-0181): the network below the service (netb_t) -- NET_NSOCK host sockets: TCP out, TCP listen (127.0.0.1
// only unless any address is allowed), UDP; names: localhost, others -- getaddrinfo only when any address is allowed.

#pragma once

#include <string>
#include "emubase/CardT16.h"

class CCardT16Net : public ICardT16Net
{
public:
    CCardT16Net();
    virtual ~CCardT16Net();
    void        Attach(CCardT16* card);
    void        SetAllowAny(bool on) { m_allowAny = on; }
    void        SetNtpTime(long long t) { m_ntpTime = t; }   // T19: AT+NTP answer, UTC seconds since 1970; < 0 -- host clock
    virtual bool Connect(const std::string& host, int port);
    virtual bool NtpTime(const std::string& host, int64_t& unixTime)
    { (void)host; unixTime = m_ntpTime >= 0 ? (int64_t)m_ntpTime : (int64_t)time(nullptr); return true; }
    virtual void Close();
    void        Poll();                 // progress the connection, move data both ways
    bool        IsConnected() const { return m_state == 2; }
    std::string GetPeer() const { return m_peer; }
    uint64_t    GetBytesIn() const { return m_in; }
    uint64_t    GetBytesOut() const { return m_out; }
    std::string GetLastRefused() const { return m_refused; }
private:
    CCardT16*   m_card;
    uintptr_t   m_sock;
    int         m_state;                // 0 idle, 1 connecting, 2 connected
    bool        m_allowAny;
    std::string m_peer, m_refused;
    std::string m_pendingOut;           // taken from the card, not yet accepted by send()
    std::string m_pendingIn;            // received, not yet accepted by the card (RX FIFO full)
    uint64_t    m_in, m_out;
    long long   m_ntpTime = -1;
public:
    // v3 NET (ADR-0181): the network below the service (callbacks in CardT16Net.cpp)
    struct NetSock { uintptr_t h; int st; uint8_t ip[4]; uint16_t port; };
    NetSock     m_ns[NET_NSOCK];
    int         m_resState = 0;         // 1 address, -1 failed
    uint8_t     m_resIp[4] = { 0, 0, 0, 0 };
    int         m_ntpState = 0;         // 1 done, -1 failed
    int64_t     m_ntpValue = 0;
    netb_t      m_nb;
    net_ifcfg_t m_cfg;                  // CONFIG (ADR-0201): kept and shown only
    bool        AllowAny() const { return m_allowAny; }
    bool        Allowed(const uint8_t ip[4]) const { return m_allowAny || ip[0] == 127; }
    void        NsClose(int s);
};
