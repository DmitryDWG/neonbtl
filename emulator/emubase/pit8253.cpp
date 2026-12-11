/*  This file is part of NEONBTL.
    NEONBTL is free software: you can redistribute it and/or modify it under the terms
of the GNU Lesser General Public License as published by the Free Software Foundation,
either version 3 of the License, or (at your option) any later version.
    NEONBTL is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
See the GNU Lesser General Public License for more details.
    You should have received a copy of the GNU Lesser General Public License along with
NEONBTL. If not, see <http://www.gnu.org/licenses/>. */

// pit8253.cpp -- KR580VI53 (i8253) programmable interval timer
//
// NEONBTL-NG: rewritten by the datasheet (the NEONBTL model had: count 0 not = 65536 in modes 2/3, mode 2 OUT stuck low
// after the first period, mode 3 decremented by 1 with the duty cycle "value > count/2", odd counts not as specified,
// mode 1/5 triggers lost in some phases, counting started after the first byte of a 2-byte count, a Counter Latch
// Command overwrote the RW bits of the control word). Source: Intel 8254 Programmable Interval Timer, order 231164-005
// (datasheets/8253/Intel_8254_231164-005_stanford.pdf): "Write Operations" p. 6, "Counter Latch Command" pp. 7-8,
// "Mode Definitions" pp. 10-16, Fig. 21 (GATE) and Fig. 22 (min/max counts) p. 17, "Operation Common to All Modes" p. 17.
// The 8254 is a superset of the 8253 (KR580VI53): modes 0-5 are the same; the Read-Back command (SC = 11) does not exist
// in the 8253 and is ignored here.

#include "stdafx.h"
#include "Board.h"


//////////////////////////////////////////////////////////////////////

// Mode bits 110 and 111 are aliases of modes 2 and 3; software (e.g. the sound demos) relies on that
static inline uint8_t PIT8253_GetMode(const PIT8253_chan& chan)
{
    uint8_t mode = (chan.control >> 1) & 7;
    return (mode >= 6) ? (mode & 3) : mode;
}

PIT8253_chan::PIT8253_chan() :
    control(0), mode(0), cr(0), ce(0), ol(0), latched(false), writeMsb(false), readMsb(false),
    loadPending(false), armed(false), counting(false), disabled(false), oddExtra(false), strobeDone(false),
    gate(true), trig(false), output(true)
{
    // NEONBTL-NG: after power-up "the Mode, count value, and output of all Counters are undefined" (8254 p. 5); OUT high is chosen
    // (the idle level of modes 1-5): the BIOS programs D24 in mode 2 at once (P16INI dxtbl: 064, 164, 264 -> OUT high), so the
    // sound output has no step (no power-on thump from the model). NEONBTL started with OUT low.
}

PIT8253::PIT8253() : m_chan()
{
}

// Decrement of the counting element: binary (16 bit, wraps 0 -> FFFF) or BCD (4 decades, 0 = 10000 -> 9999)
static inline uint16_t PitDec(uint16_t v, bool bcd)
{
    if (!bcd)
        return (uint16_t)(v - 1);
    if (v == 0)
        return 0x9999;
    for (int i = 0; i < 4; i++)
    {
        uint16_t d = (v >> (4 * i)) & 0xF;
        if (d != 0)
            return (uint16_t)(v - (1 << (4 * i)));
        v |= (uint16_t)(9 << (4 * i));
    }
    return v;
}
static inline bool PitOdd(uint16_t v) { return (v & 1) != 0; }  // also for BCD (the low decade)
// Mode 3: "Even counts: the initial count is loaded; odd counts: the initial count minus one is loaded" (p. 13)
static inline uint16_t PitMode3Load(uint16_t cr, bool bcd) { return PitOdd(cr) ? PitDec(cr, bcd) : cr; }

void PIT8253::Write(uint8_t address, uint8_t byte)
{
    int channel = address & 3;
    if (channel == 3)  // Control Word Register
    {
        channel = byte >> 6;
        if (channel == 3)
            return;  // SC = 11: Read-Back command of the 8254, not in the 8253
        PIT8253_chan& chan = m_chan[channel];
        if ((byte & 0x30) == 0)  // Counter Latch Command (p. 7): does not change the mode/RW of the counter
        {
            if (!chan.latched)  // a second latch before reading is ignored (p. 8)
            {
                chan.ol = chan.ce;
                chan.latched = true;
            }
            return;
        }
        // Control word: "all Control Logic is immediately reset and OUT goes to a known initial state" (p. 17);
        // "CRM and CRL are cleared when the Counter is programmed" (p. 5); the counter waits for a new count.
        chan.control = byte & 0x3f;
        uint8_t mode = (chan.control >> 1) & 7;
        chan.mode = (mode >= 6) ? (uint8_t)(mode - 4) : mode;  // M2 is "don't care" for modes 2 and 3
        chan.cr = 0;
        chan.latched = false;
        chan.writeMsb = chan.readMsb = false;
        chan.loadPending = chan.armed = chan.counting = chan.disabled = false;
        chan.oddExtra = chan.strobeDone = false;
        chan.trig = false;
        chan.output = (chan.mode != 0);  // mode 0: OUT initially low; modes 1-5: OUT initially high
        return;
    }

    PIT8253_chan& chan = m_chan[channel];
    uint8_t rw = (chan.control >> 4) & 3;
    switch (rw)
    {
    case 1:  // LSB only (CRM = 0 since programming)
        chan.cr = byte;
        CountWritten(chan);
        break;
    case 2:  // MSB only
        chan.cr = (uint16_t)(byte << 8);
        CountWritten(chan);
        break;
    default:  // 3: LSB, then MSB (0: counter never programmed -- treated the same)
        if (!chan.writeMsb)
        {
            chan.cr = (uint16_t)((chan.cr & 0xff00) | byte);
            chan.writeMsb = true;
            if (chan.mode == 0)  // mode 0: "Writing the first byte disables counting. OUT is set low immediately" (p. 10)
            {
                chan.disabled = true;
                chan.output = false;
            }
        }
        else
        {
            chan.cr = (uint16_t)((chan.cr & 0x00ff) | (byte << 8));
            chan.writeMsb = false;
            CountWritten(chan);
        }
        break;
    }
}

// A complete initial count is in CR
void PIT8253::CountWritten(PIT8253_chan& chan)
{
    chan.armed = true;
    switch (chan.mode)
    {
    case 0:  // loaded on the next CLK pulse; OUT low until the count expires
        chan.loadPending = true;
        chan.disabled = false;
        chan.output = false;
        break;
    case 1:  // armed: loaded only by a trigger; a running one-shot is not affected
    case 5:
        break;
    case 2:  // first count after the control word: loaded on the next CLK pulse; later counts at the end of the period/half-cycle
    case 3:
        if (!chan.counting)
            chan.loadPending = true;
        break;
    case 4:  // software trigger: loaded on the next CLK pulse, a new strobe
        chan.loadPending = true;
        chan.strobeDone = false;
        break;
    }
}

uint8_t PIT8253::Read(uint8_t address)
{
    int channel = address & 3;
    if (channel == 3)
        return 0;  // control register is write-only (8253: no-operation, bus 3-state); as in NEONBTL
    PIT8253_chan& chan = m_chan[channel];
    uint16_t value = chan.latched ? chan.ol : chan.ce;  // OL follows CE unless latched (p. 5)
    uint8_t rw = (chan.control >> 4) & 3;
    uint8_t result;
    switch (rw)
    {
    case 1:
        result = (uint8_t)(value & 0xff);
        chan.latched = false;
        break;
    case 2:
        result = (uint8_t)(value >> 8);
        chan.latched = false;
        break;
    default:  // 3 (0: never programmed)
        if (!chan.readMsb)
            result = (uint8_t)(value & 0xff);
        else
        {
            result = (uint8_t)(value >> 8);
            chan.latched = false;
        }
        chan.readMsb = !chan.readMsb;
        break;
    }
    return result;
}

// One CLK pulse
void PIT8253::Tick(uint8_t channel)
{
    PIT8253_chan& chan = m_chan[channel];
    bool trig = chan.trig;  // the edge flip-flop is sampled on the rising edge of CLK and reset (p. 17)
    chan.trig = false;
    bool bcd = (chan.control & 1) != 0;
    bool wasLow = !chan.output;

    switch (chan.mode)
    {
    case 0:  // Interrupt on terminal count: N+1 pulses after the count is written OUT goes high; GATE=0 disables counting
        if (chan.loadPending)
        {
            chan.ce = chan.cr;  // the load pulse does not decrement
            chan.loadPending = false;
            chan.counting = true;
            return;
        }
        if (chan.counting && !chan.disabled && chan.gate)
        {
            chan.ce = PitDec(chan.ce, bcd);
            if (chan.ce == 0)
                chan.output = true;  // stays high until a new count / control word; the counter wraps and goes on
        }
        break;

    case 1:  // Hardware retriggerable one-shot: the pulse after a trigger loads CE and sets OUT low for N pulses
        if (trig && chan.armed)
        {
            chan.ce = chan.cr;
            chan.counting = true;
            chan.output = false;
            return;
        }
        if (chan.counting)
        {
            chan.ce = PitDec(chan.ce, bcd);
            if (chan.ce == 0)
                chan.output = true;
        }
        break;

    case 2:  // Rate generator: period N, OUT low for one pulse when CE = 1; GATE=0 disables counting (OUT high), trigger reloads
        if (!chan.gate)
        {
            chan.output = true;
            return;
        }
        if (chan.armed && (trig || chan.loadPending))
        {
            chan.ce = chan.cr;
            chan.loadPending = false;
            chan.counting = true;
            chan.output = true;
            return;
        }
        if (chan.counting)
        {
            if (chan.ce == 1)  // end of the period: reload (a new count written meanwhile takes effect here), OUT high
            {
                chan.ce = chan.cr;
                chan.output = true;
            }
            else
            {
                chan.ce = PitDec(chan.ce, bcd);
                if (chan.ce == 1)
                    chan.output = false;
            }
        }
        break;

    case 3:  // Square wave: CE decremented by 2; even N: N/2 high + N/2 low; odd N: (N+1)/2 high + (N-1)/2 low (p. 13)
        if (!chan.gate)
        {
            chan.output = true;
            return;
        }
        if (chan.armed && (trig || chan.loadPending))
        {
            chan.ce = PitMode3Load(chan.cr, bcd);
            chan.loadPending = false;
            chan.oddExtra = false;
            chan.counting = true;
            chan.output = true;
            return;
        }
        if (chan.counting)
        {
            if (chan.oddExtra)  // odd count: "one CLK pulse after the count expires, OUT goes low" and CE is reloaded
            {
                chan.oddExtra = false;
                chan.output = false;
                chan.ce = PitMode3Load(chan.cr, bcd);
                return;
            }
            chan.ce = PitDec(PitDec(chan.ce, bcd), bcd);
            if (chan.ce == 0)  // the half-cycle expired
            {
                if (chan.output && PitOdd(chan.cr))
                    chan.oddExtra = true;
                else
                {
                    chan.output = !chan.output;
                    chan.ce = PitMode3Load(chan.cr, bcd);
                }
            }
        }
        break;

    case 4:  // Software triggered strobe: N+1 pulses after the count is written OUT goes low for one pulse; GATE=0 disables counting
    case 5:  // Hardware triggered strobe (retriggerable): N+1 pulses after a trigger OUT goes low for one pulse
        if (chan.mode == 4 ? chan.loadPending : (trig && chan.armed))
        {
            chan.ce = chan.cr;  // the load pulse does not decrement
            chan.loadPending = false;
            chan.counting = true;
            chan.strobeDone = false;
            if (wasLow) chan.output = true;
            return;
        }
        if (chan.counting && (chan.mode == 5 || chan.gate))
        {
            chan.ce = PitDec(chan.ce, bcd);
            if (chan.ce == 0 && !chan.strobeDone)
            {
                chan.output = false;
                chan.strobeDone = true;
                return;
            }
        }
        if (wasLow) chan.output = true;  // the strobe lasts one CLK pulse
        break;
    }
}

// Emulator state image: 10 bytes per channel
void PIT8253::SaveState(uint8_t* p) const
{
    for (int i = 0; i < 3; i++, p += 10)
    {
        const PIT8253_chan& c = m_chan[i];
        p[0] = c.control;
        p[1] = (uint8_t)c.cr;  p[2] = (uint8_t)(c.cr >> 8);
        p[3] = (uint8_t)c.ce;  p[4] = (uint8_t)(c.ce >> 8);
        p[5] = (uint8_t)c.ol;  p[6] = (uint8_t)(c.ol >> 8);
        uint16_t f = (c.latched ? 1 : 0) | (c.writeMsb ? 2 : 0) | (c.readMsb ? 4 : 0) | (c.loadPending ? 8 : 0) |
                (c.armed ? 16 : 0) | (c.counting ? 32 : 0) | (c.disabled ? 64 : 0) | (c.oddExtra ? 128 : 0) |
                (c.strobeDone ? 256 : 0) | (c.gate ? 512 : 0) | (c.trig ? 1024 : 0) | (c.output ? 2048 : 0);
        p[7] = (uint8_t)f;  p[8] = (uint8_t)(f >> 8);
        p[9] = 0xa3;  // Upstream 10-byte channels use a different layout.
    }
}
void PIT8253::LoadState(const uint8_t* p)
{
    for (int i = 0; i < 3; i++, p += 10)
    {
        PIT8253_chan& c = m_chan[i];
        c.control = p[0] & 0x3f;
        uint8_t mode = (c.control >> 1) & 7;
        c.mode = (mode >= 6) ? (uint8_t)(mode - 4) : mode;
        if (p[9] != 0xa3)  // Import the upstream v1.2 fixed 10-byte state layout.
        {
            c = PIT8253_chan();
            c.control = p[0] & 0x3f;
            c.mode = (mode >= 6) ? (uint8_t)(mode - 4) : mode;
            c.ce = (uint16_t)(p[2] | (p[3] << 8));
            c.cr = (uint16_t)(p[4] | (p[5] << 8));
            c.ol = (uint16_t)(p[6] | (p[7] << 8));
            c.gate = (p[8] & 1) != 0;
            c.trig = c.gate && !(p[8] & 2);
            c.writeMsb = (p[8] & 4) != 0;
            c.readMsb = (p[8] & 8) != 0;
            c.output = (p[8] & 16) != 0;
            c.armed = (p[8] & 32) != 0 || p[1] != 0;
            c.loadPending = p[1] == 1 && c.mode != 1 && c.mode != 5;
            c.counting = p[1] >= 2;
            c.latched = (c.control & 0x30) == 0;
            continue;
        }
        c.cr = (uint16_t)(p[1] | (p[2] << 8));
        c.ce = (uint16_t)(p[3] | (p[4] << 8));
        c.ol = (uint16_t)(p[5] | (p[6] << 8));
        uint16_t f = (uint16_t)(p[7] | (p[8] << 8));
        c.latched = (f & 1) != 0;  c.writeMsb = (f & 2) != 0;  c.readMsb = (f & 4) != 0;  c.loadPending = (f & 8) != 0;
        c.armed = (f & 16) != 0;  c.counting = (f & 32) != 0;  c.disabled = (f & 64) != 0;  c.oddExtra = (f & 128) != 0;
        c.strobeDone = (f & 256) != 0;  c.gate = (f & 512) != 0;  c.trig = (f & 1024) != 0;  c.output = (f & 2048) != 0;
    }
}


//////////////////////////////////////////////////////////////////////
