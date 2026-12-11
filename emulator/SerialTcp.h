/*  This file is part of NEONBTL.
    NEONBTL is free software: you can redistribute it and/or modify it under the terms
of the GNU Lesser General Public License as published by the Free Software Foundation,
either version 3 of the License, or (at your option) any later version.
    NEONBTL is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
See the GNU Lesser General Public License for more details.
    You should have received a copy of the GNU Lesser General Public License along with
NEONBTL. If not, see <http://www.gnu.org/licenses/>. */

// SerialTcp.h -- NEONBTL-NG: the serial port (KR580VV51A) of the emulated machine as a TCP server on 127.0.0.1 only.
// One client; non-blocking Winsock, polled once per emulated frame. Raw mode (PuTTY "Raw") is the main one; a client that starts
// with a Telnet IAC sequence gets a minimal Telnet treatment (options refused except ECHO/SGA, IAC IAC <-> 0xFF, CR NUL / CR LF
// -> CR). Used by the GUI (Emulator.cpp) and the headless bench (emulation-ng/headless/main.cpp).

#pragma once

#include <vector>
#include <string>

class CSerialTcpServer
{
public:
    CSerialTcpServer();
    ~CSerialTcpServer();
    bool        Start(unsigned short port, std::string* error);  // listen on 127.0.0.1:port
    void        Stop();
    bool        IsListening() const { return m_listen != ~(uintptr_t)0; }
    bool        IsConnected() const { return m_client != ~(uintptr_t)0; }
    bool        IsTelnet() const { return m_telnet; }
    unsigned short GetPort() const { return m_port; }
    unsigned    GetConnectionCount() const { return m_connections; }
    // Accept a client, read what it sent (filtered) into 'received', send the queued output. Never blocks.
    void        Poll(std::vector<uint8_t>& received);
    // Wait up to 'ms' for a client (blocking; for the bench)
    bool        WaitForClient(int ms);
    // Queue one byte from the emulated machine to the client (dropped while nobody is connected, as on an open line)
    void        Send(uint8_t byte);
    void        Flush();          // try to send the queued output now
    void        Disconnect();     // drop the current client (keeps listening)
private:
    void        Accept();
    void        CloseClient();
    void        FilterIncoming(const uint8_t* data, int len, std::vector<uint8_t>& out);
    void        SendRaw(const uint8_t* data, size_t len);
    void        Negotiate(uint8_t cmd, uint8_t opt);
    uintptr_t   m_listen;         // SOCKET (kept as uintptr_t: no winsock2.h in this header)
    uintptr_t   m_client;
    unsigned short m_port;
    unsigned    m_connections;
    bool        m_telnet;         // the client started with IAC
    bool        m_firstByte;      // nothing received from this client yet
    int         m_tstate;         // Telnet parser state
    uint8_t     m_tcmd;
    bool        m_usWill[256];    // options we agreed to (WILL sent)
    bool        m_himDo[256];     // options we asked the client to do (DO sent)
    std::vector<uint8_t> m_out;   // pending output
};
