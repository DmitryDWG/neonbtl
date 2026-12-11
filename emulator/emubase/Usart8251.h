/*  This file is part of NEONBTL.
    NEONBTL is free software: you can redistribute it and/or modify it under the terms
of the GNU Lesser General Public License as published by the Free Software Foundation,
either version 3 of the License, or (at your option) any later version.
    NEONBTL is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
See the GNU Lesser General Public License for more details.
    You should have received a copy of the GNU Lesser General Public License along with
NEONBTL. If not, see <http://www.gnu.org/licenses/>. */

// Usart8251.h -- NEONBTL-NG: KR580VV51A (i8251A) USART, asynchronous mode, character-level timing.
// Source: Intel M8251A datasheet (datasheets/8251/Intel_8251A_REI_MR8251A_LCSC.pdf, pp. 7-1..7-10), board wiring:
// reference/schematic/pk11-16_mod.net (D17). See docs/ai/research/emu-ng-serial-sound.md par. 2.

#pragma once

#include <deque>

// Serial byte from the USART transmitter to the host (end of the character on TxD)
typedef void (CALLBACK* SERIALOUTCALLBACK)(uint8_t byte);

class CUsart8251
{
public:
    CUsart8251();
    void        PowerOn();            // power-up: the chip waits for a mode instruction (RESET pin of D17 is tied to GND on the board)
    // CPU side: C/D = A01 (161060 data, 161062 control/status)
    uint8_t     ReadData();
    uint8_t     ReadStatus();
    void        WriteData(uint8_t byte);
    void        WriteControl(uint8_t byte);
    uint8_t     PeekStatus() const;   // for the debugger: no side effects
    uint8_t     PeekData() const { return m_rxData; }
    // TxC = RxC = OUT1 of the timer D16: one call per clock period (falling edge)
    void        Clock();
    // Output pins (to the PIC: RxRDY -> IR2 INT2-RX, TxRDY -> IR3 INT3-TX)
    bool        GetRxRdyPin() const { return m_rxRdy; }
    bool        GetTxRdyPin() const { return !m_txBufFull && (m_command & CMD_TXEN) != 0 && m_cts; }
    // rising edges of the pins (the PIC D47 is programmed edge-triggered: ICW1 = 022, LTIM = 0 -- P16INI.MAC dxtbl)
    uint32_t    GetRxRdyRises() const { return m_rxRises; }
    uint32_t    GetTxRdyRises() const { return m_txRises; }
    bool        GetDtr() const { return (m_command & CMD_DTR) != 0; }
    bool        GetRts() const { return (m_command & CMD_RTS) != 0; }
    // Host side
    void        SetOutCallback(SERIALOUTCALLBACK cb) { m_outCallback = cb; }
    void        HostPush(const uint8_t* data, size_t len);   // bytes from the host (terminal) to RxD, queued
    size_t      HostQueued() const { return m_hostQueue.size(); }
    void        HostClear() { m_hostQueue.clear(); }
    // true (default): the host sends the next character only after the program has read the previous one (RxRDY = 0)
    // -- no overrun on paste; false: the host sends at the line rate regardless (overrun as on a real line)
    void        SetHostPacing(bool on) { m_pacing = on; }
    bool        IsAsyncReady() const { return m_state == ST_COMMAND && !m_sync; }
    int         GetCharClocks() const { return m_charClocks; }   // TxC periods per character (0 = not programmed)
    uint8_t     GetMode() const { return m_mode; }
    uint8_t     GetCommand() const { return m_command; }
    uint32_t    GetOverruns() const { return m_overruns; }
    void        SaveState(uint8_t* p) const;   // 24 bytes (the host queue is not saved)
    void        LoadState(const uint8_t* p);
public:
    enum
    {
        CMD_TXEN = 0x01, CMD_DTR = 0x02, CMD_RXE = 0x04, CMD_SBRK = 0x08, CMD_ER = 0x10, CMD_RTS = 0x20, CMD_IR = 0x40, CMD_EH = 0x80,
        ST_TXRDY = 0x01, ST_RXRDY = 0x02, ST_TXEMPTY = 0x04, ST_PE = 0x08, ST_OE = 0x10, ST_FE = 0x20, ST_SYNDET = 0x40, ST_DSR = 0x80,
    };
private:
    enum { ST_MODE = 0, ST_SYNC1 = 1, ST_SYNC2 = 2, ST_COMMAND = 3 };
    void        InternalReset();
    void        StartTx();
    void        TryStartRx();
    void        UpdatePins();       // count rising edges of TxRDY/RxRDY after every state change
    uint8_t     m_state;        // what the next control write is: mode / sync char 1 / sync char 2 / command
    uint8_t     m_mode;         // mode instruction
    uint8_t     m_command;      // command instruction (bits 6 IR, 4 ER are actions, not stored)
    bool        m_sync;         // synchronous mode programmed (NOT emulated: transmitter/receiver idle)
    int         m_charClocks;   // async: TxC periods per character = factor * (start + data + parity + stop)
    int         m_dataBits;
    // transmitter
    uint8_t     m_txBuf;        // Tx data input register
    bool        m_txBufFull;
    bool        m_txBufEnabled; // the byte was written while TxEN = 1 (sent even if TxEN is dropped later)
    uint8_t     m_txShift;
    bool        m_txBusy;       // a character is on TxD
    int         m_txLeft;       // TxC periods left of the current character
    // receiver
    uint8_t     m_rxData;       // Rx data output register
    bool        m_rxRdy;
    uint8_t     m_rxShift;
    bool        m_rxBusy;       // a character from the host is on RxD
    int         m_rxLeft;
    uint8_t     m_errors;       // PE / OE / FE status bits
    uint32_t    m_overruns;
    bool        m_cts;          // CTS input active (low): assumed (see the report)
    bool        m_dsr;          // DSR input active (low): assumed
    bool        m_pacing;
    bool        m_txPin, m_rxPin;   // last seen pin levels
    uint32_t    m_txRises, m_rxRises;
    std::deque<uint8_t> m_hostQueue;
    SERIALOUTCALLBACK m_outCallback;
};
