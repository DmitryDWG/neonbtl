/*  This file is part of NEONBTL.
    NEONBTL is free software: you can redistribute it and/or modify it under the terms
of the GNU Lesser General Public License as published by the Free Software Foundation,
either version 3 of the License, or (at your option) any later version.
    NEONBTL is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
See the GNU Lesser General Public License for more details.
    You should have received a copy of the GNU Lesser General Public License along with
NEONBTL. If not, see <http://www.gnu.org/licenses/>. */

// Usart8251.cpp -- NEONBTL-NG: KR580VV51A (i8251A) USART.
//
// What is modelled (Intel M8251A datasheet, datasheets/8251/Intel_8251A_REI_MR8251A_LCSC.pdf; page numbers as printed):
//  * C/D = 1 control/status, C/D = 0 data (Fig. 3 table, p. 7-3); on the board C/D = A01: 161060 data, 161062 control.
//  * Control sequence (Fig. 7, p. 7-6; "Mode Instruction" / "Command Instruction", p. 7-7): after reset the first control
//    write is the mode instruction; in sync mode one or two SYNC characters follow (none with external sync); all further
//    control writes are commands; command bit 6 (IR) returns to the mode format. Power-up state: "may come up in the Mode,
//    Sync character or Command format" (p. 7-9) -- here: Mode; the BIOS sequence 0, 0, 0, 100 works from any state.
//  * Mode (Fig. 8, p. 7-7): baud factor 1/16/64, 5..8 data bits, parity enable/even, 1/1.5/2 stop bits. SYNC MODE
//    (B2 B1 = 00) IS NOT EMULATED: the mode is accepted, the transmitter and the receiver stay idle.
//  * Command (Fig. 12, p. 7-10): TxEN, DTR, RxE, SBRK, ER (resets PE/OE/FE), RTS, IR (internal reset), EH (sync only).
//  * Status (Fig. 13, p. 7-10): D0 TxRDY = Tx buffer empty (not conditioned by TxEN/CTS), D1 RxRDY, D2 TxEMPTY,
//    D3 PE, D4 OE, D5 FE, D6 SYNDET/BRKDET (always 0 here), D7 DSR.
//  * TxRDY pin = buffer empty & TxEN & CTS (Fig. 13 note); RxRDY pin; "RxEnable, when off, holds RxRDY in the Reset
//    Condition" (p. 7-5); overrun: "the previous character is lost", OE set (pp. 7-5, 7-8).
//  * "Tx Disable command [does not halt] transmission until all data previously written has been transmitted" (p. 7-2);
//    TxEMPTY "remains high when the transmitter is disabled" (p. 7-4).
//  * Timing: one character = factor * (start + data + parity + stop) periods of TxC/RxC (= OUT1 of the timer D16).
//    The line is modelled per character (no bit-level TxD/RxD): the host gets the byte at the end of its stop bit(s),
//    a byte from the host is assembled after the same character time.
// Not modelled: parity/framing errors from the line (the host sends correct frames), break detect/SBRK on the line,
// SYNDET, the false start bit / RxD initialization logic, CLK-related delays (CLK = 2 MHz).

#include "stdafx.h"
#include "Usart8251.h"


//////////////////////////////////////////////////////////////////////

CUsart8251::CUsart8251()
{
    m_outCallback = nullptr;
    m_pacing = true;
    PowerOn();
}

void CUsart8251::PowerOn()
{
    m_cts = true;   // CTS/DSR inputs: see the report (no terminal on the connector -> the receivers give "0" = active)
    m_dsr = true;
    m_overruns = 0;
    m_txPin = m_rxPin = false;
    m_txRises = m_rxRises = 0;
    InternalReset();
    m_rxData = 0;
    m_txBuf = 0;
}

void CUsart8251::InternalReset()
{
    m_state = ST_MODE;
    m_mode = 0;
    m_command = 0;
    m_sync = false;
    m_charClocks = 0;
    m_dataBits = 8;
    m_txBufFull = m_txBufEnabled = false;
    m_txBusy = false;
    m_txShift = 0;
    m_txLeft = 0;
    m_rxRdy = false;
    m_rxBusy = false;
    m_rxShift = 0;
    m_rxLeft = 0;
    m_errors = 0;
    UpdatePins();
}

// The 8259 gets a request on a rising edge of RxRDY/TxRDY. Writing a byte while the transmitter is idle lowers TxRDY on the leading
// edge of WR and raises it again when the byte moves to the shift register (a few CLK later): that pulse is the interrupt of the
// next byte ("TxRDY is automatically reset by the leading edge of WR", p. 7-4) -- WriteData() calls this twice for it.
void CUsart8251::UpdatePins()
{
    bool tx = GetTxRdyPin(), rx = m_rxRdy;
    if (tx && !m_txPin) m_txRises++;
    if (rx && !m_rxPin) m_rxRises++;
    m_txPin = tx;
    m_rxPin = rx;
}

uint8_t CUsart8251::PeekStatus() const
{
    uint8_t st = 0;
    if (!m_txBufFull) st |= ST_TXRDY;
    if (m_rxRdy) st |= ST_RXRDY;
    if (!m_txBusy && (!m_txBufFull || (!m_txBufEnabled && (m_command & CMD_TXEN) == 0))) st |= ST_TXEMPTY;
    st |= m_errors;
    if (m_dsr) st |= ST_DSR;
    return st;
}

uint8_t CUsart8251::ReadStatus()
{
    return PeekStatus();
}

uint8_t CUsart8251::ReadData()
{
    uint8_t value = m_rxData;
    m_rxRdy = false;  // "RxRDY is reset automatically upon the CPU data read operation" (p. 7-6)
    UpdatePins();
    return value;
}

void CUsart8251::WriteData(uint8_t byte)
{
    // a new byte overwrites the buffer if it is still full (the program must wait for TxRDY)
    m_txBuf = byte;
    m_txBufFull = true;
    m_txBufEnabled = (m_command & CMD_TXEN) != 0;
    UpdatePins();  // TxRDY low
    if (!m_txBusy)
        StartTx();
    UpdatePins();  // TxRDY high again if the byte went to the shift register
}

void CUsart8251::WriteControl(uint8_t byte)
{
    switch (m_state)
    {
    case ST_MODE:
        m_mode = byte;
        if ((byte & 3) == 0)  // synchronous mode (not emulated)
        {
            m_sync = true;
            m_charClocks = 0;
            if (byte & 0x40)  // ESD: external sync -- no SYNC characters (Fig. 7 note)
                m_state = ST_COMMAND;
            else
                m_state = (uint8_t)((byte & 0x80) ? ST_SYNC2 : ST_SYNC1);  // SCS = 1: single SYNC character
        }
        else
        {
            m_sync = false;
            static const int factors[4] = { 1, 1, 16, 64 };
            int factor = factors[byte & 3];
            m_dataBits = 5 + ((byte >> 2) & 3);
            int bits = 1 + m_dataBits + ((byte & 0x10) ? 1 : 0);  // start + data + parity
            int stopHalf;  // stop bits * 2
            switch ((byte >> 6) & 3)
            {
            case 2: stopHalf = 3; break;   // 1.5
            case 3: stopHalf = 4; break;   // 2
            default: stopHalf = 2; break;  // 1 (00 = "invalid": taken as 1)
            }
            m_charClocks = factor * bits + (factor * stopHalf + 1) / 2;
            m_state = ST_COMMAND;
        }
        break;
    case ST_SYNC1:
        m_state = ST_SYNC2;
        break;
    case ST_SYNC2:
        m_state = ST_COMMAND;
        break;
    default:  // command instruction
        if (byte & CMD_IR)
        {
            InternalReset();
            return;
        }
        if (byte & CMD_ER)
            m_errors = 0;
        m_command = byte & (uint8_t)~(CMD_IR | CMD_ER);
        if ((m_command & CMD_RXE) == 0)
            m_rxRdy = false;
        if (!m_txBusy)
            StartTx();
        break;
    }
    UpdatePins();
}

// Move the Tx buffer to the shift register when the transmitter may start
void CUsart8251::StartTx()
{
    if (!m_txBufFull || m_txBusy)
        return;
    if (m_state != ST_COMMAND || m_sync || m_charClocks <= 0)
        return;
    if (!m_cts || (m_command & CMD_SBRK) != 0)
        return;
    if (!m_txBufEnabled && (m_command & CMD_TXEN) == 0)
        return;
    m_txShift = m_txBuf;
    m_txBufFull = false;
    m_txBusy = true;
    m_txLeft = m_charClocks;
}

void CUsart8251::TryStartRx()
{
    if (m_rxBusy || m_hostQueue.empty())
        return;
    if (m_state != ST_COMMAND || m_sync || m_charClocks <= 0)
        return;  // the host waits (assumed: the remote side runs at the rate programmed here)
    if (m_pacing && m_rxRdy)
        return;
    m_rxShift = m_hostQueue.front();
    m_hostQueue.pop_front();
    m_rxBusy = true;
    m_rxLeft = m_charClocks;
}

void CUsart8251::Clock()
{
    if (m_txBusy && --m_txLeft <= 0)
    {
        m_txBusy = false;
        uint8_t mask = (uint8_t)((1 << m_dataBits) - 1);
        if (m_outCallback != nullptr)
            (*m_outCallback)((uint8_t)(m_txShift & mask));
        StartTx();
    }
    if (!m_rxBusy && !m_hostQueue.empty())
        TryStartRx();  // the start bit begins in this period
    if (m_rxBusy && --m_rxLeft <= 0)
    {
        m_rxBusy = false;
        if (m_command & CMD_RXE)  // receiver disabled: the character on the line is lost
        {
            if (m_rxRdy)
            {
                m_errors |= ST_OE;  // overrun: the previous character is lost
                m_overruns++;
            }
            m_rxData = (uint8_t)(m_rxShift & ((1 << m_dataBits) - 1));  // unused high bits read as 0 (p. 7-7)
            m_rxRdy = true;
        }
    }
    UpdatePins();
}

void CUsart8251::HostPush(const uint8_t* data, size_t len)
{
    for (size_t i = 0; i < len; i++)
        m_hostQueue.push_back(data[i]);
}

void CUsart8251::SaveState(uint8_t* p) const
{
    ::memset(p, 0, 24);
    p[0] = m_state;  p[1] = m_mode;  p[2] = m_command;  p[3] = m_sync ? 1 : 0;
    p[4] = (uint8_t)m_charClocks;  p[5] = (uint8_t)(m_charClocks >> 8);
    p[6] = (uint8_t)m_dataBits;  p[7] = m_txBuf;
    p[8] = (uint8_t)((m_txBufFull ? 1 : 0) | (m_txBufEnabled ? 2 : 0) | (m_txBusy ? 4 : 0) | (m_rxRdy ? 8 : 0) | (m_rxBusy ? 16 : 0));
    p[9] = m_txShift;  p[10] = (uint8_t)m_txLeft;  p[11] = (uint8_t)(m_txLeft >> 8);
    p[12] = m_rxData;  p[13] = m_rxShift;  p[14] = (uint8_t)m_rxLeft;  p[15] = (uint8_t)(m_rxLeft >> 8);
    p[16] = m_errors;
}
void CUsart8251::LoadState(const uint8_t* p)
{
    m_state = p[0] & 3;  m_mode = p[1];  m_command = p[2];  m_sync = p[3] != 0;
    m_charClocks = p[4] | (p[5] << 8);
    m_dataBits = (p[6] >= 5 && p[6] <= 8) ? p[6] : 8;  m_txBuf = p[7];
    m_txBufFull = (p[8] & 1) != 0;  m_txBufEnabled = (p[8] & 2) != 0;  m_txBusy = (p[8] & 4) != 0;
    m_rxRdy = (p[8] & 8) != 0;  m_rxBusy = (p[8] & 16) != 0;
    m_txShift = p[9];  m_txLeft = p[10] | (p[11] << 8);
    m_rxData = p[12];  m_rxShift = p[13];  m_rxLeft = p[14] | (p[15] << 8);
    m_errors = p[16] & (ST_PE | ST_OE | ST_FE);
    m_txPin = GetTxRdyPin();
    m_rxPin = m_rxRdy;
}


//////////////////////////////////////////////////////////////////////
