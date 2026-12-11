/*  This file is part of NEONBTL.
    NEONBTL is free software: you can redistribute it and/or modify it under the terms
of the GNU Lesser General Public License as published by the Free Software Foundation,
either version 3 of the License, or (at your option) any later version.
    NEONBTL is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
See the GNU Lesser General Public License for more details.
    You should have received a copy of the GNU Lesser General Public License along with
NEONBTL. If not, see <http://www.gnu.org/licenses/>. */

// CardT16.h -- NEONBTL-NG: model of the ARGON slot card (XS4/XS5): YM2149F + network "virtual modem", window 161500-161577
// (PHA18/&O1615XX). Register specification: docs/ai/research/t16-card-regs.md. Interrupt: INT7-SLOT (IR7 of the PIC D47).
// The card answers reads from a register mirror (no computation at read time; the only read side effect is the pop of
// NET_RXD, after which the "firmware" refreshes the mirror) -- the same rule the RP2350 firmware must follow. Transmit data has its
// own register NET_TXD: on the 1806VM2 a byte write (MOVB) is a read-modify-write cycle, so a write to NET_RXD would pop a byte.

#pragma once

#include <deque>
#include <string>
#include <ctime>
#include <stdint.h>
#include "Ym2149.h"
// v3: service channel and its services -- the firmware code (CardT16Chan.cpp, CardT16Xmp.c). In the source tree it lives in
// neon-sw/t16-card; a copied tree (tools/build_neonbtl_ng.sh) carries it as t16/ next to emubase/.
#include "../t16/src/chan.h"
#include "../t16/src/svc_play.h"
#include "../t16/src/t16mem.h"
#include "../t16/src/svc_midi.h"
#include "../t16/src/svc_gen.h"
#include "../t16/src/svc_net.h"
#include "../t16/src/svc_sfx.h"
#include "../t16/src/snd.h"

#include "SoundBoard.h"

// Host side of the network (sockets): implemented outside the core (emulator/CardT16Net.cpp)
class ICardT16Net
{
public:
    virtual ~ICardT16Net() {}
    virtual bool Connect(const std::string& host, int port) = 0;  // start an outgoing connection; false = refused at once
    virtual void Close() = 0;                                       // hang up
    // T19 (ADR-0111): AT+NTP -- UTC seconds since 1970; the emulator answers from the host clock (the card asks an SNTP server)
    virtual bool NtpTime(const std::string& host, int64_t& unixTime) { (void)host; unixTime = (int64_t)time(nullptr); return true; }
};

class CCardT16 : public ICardPcm
{
public:
    enum
    {
        // register indexes: (address - 161500) / 2
        R_YM_ADDR = 0, R_YM_DATA = 1, R_YM_CTRL = 2,
        R_NET_STAT = 4, R_NET_RXD = 5, R_NET_CTRL = 3, R_NET_TXD = 7, R_NET_RXCNT = 12,   // v2: NET_CTRL 161514 -> 161506
        R_BK_PORT = 6,      // v2 (T17 2v): 161514 = "BK port" -- the BK register 177714 (U1 v7a sends it here): word write -> YM_ADDR =
                            // (~w) & 17, byte write -> YM data ~b (BKBTL AY protocol), read -> input port (joystick: BK_JOY; none: 0)
        R_ID = 8, R_VER = 9, R_CAPS = 10, R_SCRATCH = 11,
        R_BK_JOY = 13,      // v2.1 (T17 stage 3): 161532 = BK_JOY -- the input port that BK_PORT reads (written by the host program:
                            // joystick emulated from the Neon keyboard by BKNG); reads back as written; v2 cards: reserved (0)
        R_XTX = 14, R_XRX = 15,  // v3 (ADR-0173): 161534 XTX -- write: bytes into the service channel (word = 2 bytes), read:
                            // XSTAT; 161536 XRX -- read: next byte of the channel output (pops it), write: channel reset
        R_YM_DIRECT = 16,   // 161540 + 2*N: YM register N (0..15); v3.1: read of D15..D8 -- the next register of the four
                            // (as the PIO of the card: ADR-0180), 0 for N = 3, 7, 11
        R_XRXW = 30, R_XRXH = 31,  // v3.1 (ADR-0180): read 161574 -- next 2 bytes of the channel output (pops them); 161576 -- the
                            // second one (no side effect); writes -- YM R14/R15 as before
        // NET_STAT bits
        NS_RXRDY = 1, NS_TXRDY = 2, NS_DCD = 4, NS_CMD = 8, NS_LINK = 16, NS_RXIE = 64, NS_IRQ = 128,
        // NET_CTRL bits (write)
        NC_HANGUP = 1, NC_FLUSH = 2, NC_TXIE = 32, NC_RXIE = 64,
        CARD_ID = 0131,     // 'Y'
        CARD_VER = 3,       // v3: service channel 161534/161536 (docs/ai/research/t16-channel.md); v2: BK_PORT 161514, NET_CTRL 161506
        CAPS_YM = 1, CAPS_NET = 2, CAPS_BKPORT = 4, CAPS_CHAN = 8, CAPS_XRXW = 16,
        RXFIFO = 4096, TXFIFO = 1024,
        TN_OFF = 0, TN_ON = 1, TN_AUTO = 2,      // T19: AT+TN -- telnet protocol on the card (AUTO: port 23, not ATDTUSB)
    };
    CCardT16();
    ~CCardT16();
    void        NextPcm(int16_t* l, int16_t* r) override;   // v3 PLAY: one 48 kHz frame of the card player (SoundBoard)
    bool        LoadBank(const uint8_t* data, size_t size);   // GM bank: SF2 or a bank image (T16BANK1, tools/mkbank.py); false -- kept
    const char* BankName() const;                     // the GM bank in use (INFO/INAM)
    void        Reset();                            // power-up
    uint16_t    Read(uint16_t address);            // 161500..161576: the word the card puts on the bus (byte registers: D15..D8 = 0)
    uint16_t    Peek(uint16_t address) const;      // debugger: no side effects
    void        Write(uint16_t address, uint16_t data, bool isByte = true);  // data: AD15..0 (v2 registers take D7..D0);
                                                    // isByte: ~WTBT = 0 in the data phase (byte write)
    bool        GetIrq() const;                     // INT7-SLOT level
    void        Frame20ms();                        // time base (guard time of "+++")
    CYm2149&    Ym() { return m_ym; }
    uint32_t    SoundClock() const { return m_snd.clk.taken; }   // ADR-0215: 48 kHz frames taken by the sound path
    // network host interface
    void        SetNet(ICardT16Net* net) { m_net = net; }
    void        SetNetB(const netb_t* b);           // v3 NET: the network below the service (host sockets, bench stub); NULL -- none
    void        NetConnected(bool ok);              // result of Connect()
    size_t      NetReceive(const uint8_t* data, size_t len);  // bytes from the remote; returns how many were taken (RX FIFO space)
    void        NetClosed();                        // remote closed / error
    size_t      NetTakeTx(uint8_t* buf, size_t max);  // bytes to send to the remote (data mode)
    bool        IsOnline() const { return m_online; }
    bool        IsCommandMode() const { return !m_dataMode; }
    int         GetTimeZone() const { return m_tzMin; }   // T19: AT+TZ, minutes
    void        SetTimeZone(int minutes) { m_tzMin = minutes; }
private:
    int         TelnetRx(uint8_t b);                // T19: byte from the remote -> data byte or -1 (protocol)
    void        TelnetTx(uint8_t b);                // T19: byte to the remote (IAC doubling, CR -> CR LF)
    void        TelnetSend(uint8_t verb, uint8_t opt);
    void        TxPut(uint8_t b) { if (m_tx.size() < TXFIFO) m_tx.push_back(b); }
    void        RefreshMirror();                    // "firmware": recompute the read mirror after every change
    void        ClockEvents();                      // ADR-0215: events due by the sound clock -> channel output
    void        ModemWrite(uint8_t b);
    void        CommandLine(const std::string& line);
    void        Respond(const char* text);          // "\r\nTEXT\r\n" into the RX FIFO
    void        RxPush(uint8_t b);
    CYm2149     m_ym;
    uint8_t     m_ymAddr;
    uint8_t     m_ymCtrl;
    uint8_t     m_scratch;
    uint8_t     m_bkJoy;                            // v2.1: BK_JOY (input port of the BK port)
    uint8_t     m_netCtrl;
    std::deque<uint8_t> m_rx;                       // to the machine
    std::deque<uint8_t> m_tx;                       // to the remote (data mode)
    std::string m_line;                             // command line being typed
    bool        m_echo;
    bool        m_dataMode;                         // false = command mode
    bool        m_online;                           // connected (DCD)
    bool        m_connecting;
    int         m_plusCount;                        // escape "+++" detection
    uint32_t    m_msNow, m_msLastTx, m_msPlus;
    uint8_t     m_mirror[32];
    chan_t      m_chan;                             // v3: service channel (firmware code, one thread: "core 0" runs at once)
    play_t*     m_play;                             // v3: service PLAY (libxmp): rendered per 20 ms frame into its FIFO
    midi_t*     m_midi;                             // v3: service MIDI (GM synthesizer, ADR-0176): rendered per frame too
    gen_t*      m_gen;                              // v3: service GEN (fractals): computed in chan_poll
    net_t*      m_netsvc;                           // v3: service NET (sockets, ADR-0181); the network below -- SetNetB()
    sfx_t*      m_sfx;                              // v3: service SFX (ADR-0215): voices mixed per 48 kHz frame in NextPcm
    snd_t       m_snd;                              // mixer of the services + sound clock (frames taken = WAV sample index)
    uint32_t    m_pcmFrames;                        // NextPcm calls since the last Frame20ms (0 -- no sound output: self-consume)
    ICardT16Net* m_net;
    // T19: telnet (RFC 854/855/857/858) and AT+TZ
    int         m_tnMode, m_tnState, m_tnVerb;
    bool        m_tnOn, m_tnCr, m_tnRemoteEcho, m_tnRemoteSga, m_tnLocalSga;
    int         m_tzMin;
};
