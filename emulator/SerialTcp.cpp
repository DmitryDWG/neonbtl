/*  This file is part of NEONBTL.
    NEONBTL is free software: you can redistribute it and/or modify it under the terms
of the GNU Lesser General Public License as published by the Free Software Foundation,
either version 3 of the License, or (at your option) any later version.
    NEONBTL is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
See the GNU Lesser General Public License for more details.
    You should have received a copy of the GNU Lesser General Public License along with
NEONBTL. If not, see <http://www.gnu.org/licenses/>. */

// SerialTcp.cpp -- NEONBTL-NG: TCP console for the serial port, see SerialTcp.h.
// The server binds to 127.0.0.1 only (INADDR_LOOPBACK): the port is not reachable from the network, so Windows Firewall
// does not ask for a permission.

#include "stdafx.h"
#include <winsock2.h>
#include <ws2tcpip.h>
#include "SerialTcp.h"

#pragma comment(lib, "ws2_32.lib")

namespace
{
const uintptr_t NOSOCK = ~(uintptr_t)0;
const uint8_t T_IAC = 255, T_DONT = 254, T_DO = 253, T_WONT = 252, T_WILL = 251, T_SB = 250, T_SE = 240;
const uint8_t OPT_ECHO = 1, OPT_SGA = 3;
const size_t OUT_MAX = 1 << 20;  // pending output limit (oldest bytes dropped beyond it)
enum { TS_DATA, TS_IAC, TS_OPT, TS_SB, TS_SBIAC, TS_CR };
bool g_wsaReady = false;
bool WsaInit()
{
    if (g_wsaReady) return true;
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return false;
    g_wsaReady = true;
    return true;
}
}

CSerialTcpServer::CSerialTcpServer()
    : m_listen(NOSOCK), m_client(NOSOCK), m_port(0), m_connections(0), m_telnet(false), m_firstByte(true), m_tstate(TS_DATA), m_tcmd(0)
{
    ::memset(m_usWill, 0, sizeof(m_usWill));
    ::memset(m_himDo, 0, sizeof(m_himDo));
}

CSerialTcpServer::~CSerialTcpServer()
{
    Stop();
}

bool CSerialTcpServer::Start(unsigned short port, std::string* error)
{
    Stop();
    if (!WsaInit()) { if (error) *error = "WSAStartup failed"; return false; }
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) { if (error) *error = "socket() failed"; return false; }
    BOOL excl = TRUE;  // nobody else may bind the same port while we listen
    setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char*)&excl, sizeof(excl));
    sockaddr_in addr;
    ::memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);  // 127.0.0.1 only
    addr.sin_port = htons(port);
    if (bind(s, (sockaddr*)&addr, sizeof(addr)) != 0)
    {
        if (error) { char buf[96]; sprintf(buf, "bind 127.0.0.1:%u failed (error %d)", (unsigned)port, WSAGetLastError()); *error = buf; }
        closesocket(s);
        return false;
    }
    if (listen(s, 1) != 0)
    {
        if (error) *error = "listen() failed";
        closesocket(s);
        return false;
    }
    u_long nb = 1;
    ioctlsocket(s, FIONBIO, &nb);
    m_listen = (uintptr_t)s;
    m_port = port;
    return true;
}

void CSerialTcpServer::Stop()
{
    CloseClient();
    if (m_listen != NOSOCK)
    {
        closesocket((SOCKET)m_listen);
        m_listen = NOSOCK;
    }
}

void CSerialTcpServer::CloseClient()
{
    if (m_client != NOSOCK)
    {
        shutdown((SOCKET)m_client, SD_BOTH);
        closesocket((SOCKET)m_client);
        m_client = NOSOCK;
    }
    m_out.clear();
}

void CSerialTcpServer::Disconnect()
{
    Flush();
    CloseClient();
}

void CSerialTcpServer::Accept()
{
    if (m_listen == NOSOCK)
        return;
    for (;;)
    {
        SOCKET c = accept((SOCKET)m_listen, nullptr, nullptr);
        if (c == INVALID_SOCKET)
            return;
        if (m_client != NOSOCK)  // one client only: refuse the second one
        {
            static const char busy[] = "NEONBTL-NG: the serial port is busy (another client is connected)\r\n";
            send(c, busy, (int)sizeof(busy) - 1, 0);
            closesocket(c);
            continue;
        }
        u_long nb = 1;
        ioctlsocket(c, FIONBIO, &nb);
        BOOL nodelay = TRUE;
        setsockopt(c, IPPROTO_TCP, TCP_NODELAY, (const char*)&nodelay, sizeof(nodelay));
        m_client = (uintptr_t)c;
        m_connections++;
        m_telnet = false;
        m_firstByte = true;
        m_tstate = TS_DATA;
        ::memset(m_usWill, 0, sizeof(m_usWill));
        ::memset(m_himDo, 0, sizeof(m_himDo));
        m_out.clear();
    }
}

bool CSerialTcpServer::WaitForClient(int ms)
{
    if (m_listen == NOSOCK)
        return false;
    if (m_client != NOSOCK)
        return true;
    fd_set rs;
    FD_ZERO(&rs);
    FD_SET((SOCKET)m_listen, &rs);
    timeval tv;
    tv.tv_sec = ms / 1000;
    tv.tv_usec = (ms % 1000) * 1000;
    if (select(0, &rs, nullptr, nullptr, &tv) > 0)
        Accept();
    return m_client != NOSOCK;
}

void CSerialTcpServer::Poll(std::vector<uint8_t>& received)
{
    Accept();
    if (m_client == NOSOCK)
        return;
    uint8_t buf[4096];
    for (;;)
    {
        int n = recv((SOCKET)m_client, (char*)buf, sizeof(buf), 0);
        if (n > 0)
        {
            FilterIncoming(buf, n, received);
            continue;
        }
        if (n == 0 || WSAGetLastError() != WSAEWOULDBLOCK)  // closed by the client or error: wait for the next one
        {
            CloseClient();
            return;
        }
        break;
    }
    Flush();
}

void CSerialTcpServer::Send(uint8_t byte)
{
    if (m_client == NOSOCK)
        return;
    if (m_telnet && byte == T_IAC)
        m_out.push_back(T_IAC);  // IAC IAC = data byte 255
    m_out.push_back(byte);
    if (m_out.size() > OUT_MAX)
        m_out.erase(m_out.begin(), m_out.begin() + (m_out.size() - OUT_MAX));
}

void CSerialTcpServer::SendRaw(const uint8_t* data, size_t len)
{
    m_out.insert(m_out.end(), data, data + len);
}

void CSerialTcpServer::Flush()
{
    if (m_client == NOSOCK || m_out.empty())
        return;
    size_t done = 0;
    while (done < m_out.size())
    {
        int n = send((SOCKET)m_client, (const char*)m_out.data() + done, (int)(m_out.size() - done), 0);
        if (n > 0) { done += (size_t)n; continue; }
        if (n < 0 && WSAGetLastError() == WSAEWOULDBLOCK) break;
        CloseClient();
        return;
    }
    m_out.erase(m_out.begin(), m_out.begin() + done);
}

// Minimal Telnet (RFC 854/855): refuse every option except ECHO and SUPPRESS-GO-AHEAD (we echo nothing ourselves: the program on
// the emulated machine echoes, so the client must not echo locally); answer only on a state change (no negotiation loops).
void CSerialTcpServer::Negotiate(uint8_t cmd, uint8_t opt)
{
    uint8_t reply[3] = { T_IAC, 0, opt };
    switch (cmd)
    {
    case T_DO:
        if (opt == OPT_ECHO || opt == OPT_SGA)
        {
            if (m_usWill[opt]) return;
            m_usWill[opt] = true;
            reply[1] = T_WILL;
        }
        else
            reply[1] = T_WONT;
        break;
    case T_DONT:
        if (!m_usWill[opt]) return;
        m_usWill[opt] = false;
        reply[1] = T_WONT;
        break;
    case T_WILL:
        if (opt == OPT_SGA)
        {
            if (m_himDo[opt]) return;
            m_himDo[opt] = true;
            reply[1] = T_DO;
        }
        else
            reply[1] = T_DONT;
        break;
    default:  // T_WONT: acknowledged, nothing to say
        return;
    }
    SendRaw(reply, 3);
}

void CSerialTcpServer::FilterIncoming(const uint8_t* data, int len, std::vector<uint8_t>& out)
{
    for (int i = 0; i < len; i++)
    {
        uint8_t b = data[i];
        if (m_firstByte)
        {
            m_firstByte = false;
            if (b == T_IAC)  // a Telnet client: say once that the far end echoes and goes without GA
            {
                m_telnet = true;
                static const uint8_t offer[] = { T_IAC, T_WILL, OPT_ECHO, T_IAC, T_WILL, OPT_SGA };
                SendRaw(offer, sizeof(offer));
                m_usWill[OPT_ECHO] = m_usWill[OPT_SGA] = true;
            }
        }
        if (!m_telnet)
        {
            out.push_back(b);  // raw: bytes as they are
            continue;
        }
        switch (m_tstate)
        {
        case TS_CR:  // NVT end of line: CR LF and CR NUL are one CR (the Return key of a terminal)
            m_tstate = TS_DATA;
            if (b == 0 || b == '\n')
                break;
            // fall through: another byte after CR
        case TS_DATA:
            if (b == T_IAC) m_tstate = TS_IAC;
            else if (b == '\r') { out.push_back(b); m_tstate = TS_CR; }
            else out.push_back(b);
            break;
        case TS_IAC:
            if (b == T_IAC) { out.push_back(T_IAC); m_tstate = TS_DATA; }
            else if (b == T_WILL || b == T_WONT || b == T_DO || b == T_DONT) { m_tcmd = b; m_tstate = TS_OPT; }
            else if (b == T_SB) m_tstate = TS_SB;
            else m_tstate = TS_DATA;  // NOP, GA, BRK, IP, AYT ... ignored
            break;
        case TS_OPT:
            Negotiate(m_tcmd, b);
            m_tstate = TS_DATA;
            break;
        case TS_SB:
            if (b == T_IAC) m_tstate = TS_SBIAC;
            break;
        case TS_SBIAC:
            m_tstate = (b == T_SE) ? TS_DATA : TS_SB;
            break;
        }
    }
}
