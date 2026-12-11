/*  This file is part of NEONBTL.
    NEONBTL is free software: you can redistribute it and/or modify it under the terms
of the GNU Lesser General Public License as published by the Free Software Foundation,
either version 3 of the License, or (at your option) any later version.
    NEONBTL is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
See the GNU Lesser General Public License for more details.
    You should have received a copy of the GNU Lesser General Public License along with
NEONBTL. If not, see <http://www.gnu.org/licenses/>. */

// Ym2149.h -- NEONBTL-NG: compact YM2149F / AY-3-8910 sound generator model written for the ARGON slot card (no third-party code).
// Registers R0..R15 as in the AY-3-8910 / YM2149 data sheets: tone periods (12 bit), noise period (5 bit), mixer (R7, active 0),
// amplitudes (4 bit + envelope mode bit 4), envelope period (16 bit) and shape (R13, writing restarts the envelope).
// Clocking: tone/noise counters advance at clock/8 with the output toggling every 2 periods (f = clock / (16 * TP)); the
// envelope steps at clock / (8 * EP) through 32 levels (YM2149; the AY uses 16 levels at clock / (16 * EP) -- same cycle period).
// DAC: 32 levels, 1.5 dB per step (an approximation of the YM2149 curve; the exact measured table is not in the project).
// See docs/ai/research/emu-t16.md.

#pragma once

class CYm2149
{
public:
    enum { STEREO_MONO = 0, STEREO_ABC = 1, STEREO_ACB = 2 };
    CYm2149();
    void        Reset();                       // all registers 0 (the chip RESET input), envelope stopped
    void        SetClock(double hz) { m_clock = hz; }
    double      GetClock() const { return m_clock; }
    void        SetStereo(int mode) { m_stereo = mode; }
    int         GetStereo() const { return m_stereo; }
    void        Write(int reg, uint8_t value);
    uint8_t     Read(int reg) const { return m_reg[reg & 15]; }   // AY masks applied on write (unused bits read 0)
    // Advance by 'seconds' of model time and return the average output (0..1 per channel) over that interval
    void        Render(double seconds, float* pLeft, float* pRight);
private:
    void        StepClock8();                  // one step of clock/8
    double      m_clock;
    int         m_stereo;
    uint8_t     m_reg[16];
    int         m_toneCnt[3];
    bool        m_toneOut[3];
    int         m_noiseCnt;
    uint32_t    m_noiseLfsr;
    bool        m_noiseOut;
    bool        m_noiseHalf;                   // noise shifts every second clock/8 step (clock / 16)
    int         m_envCnt;
    int         m_envStep;                     // 0..31 position in the current segment
    bool        m_envHold;
    bool        m_envAttack;                   // current direction: up
    bool        m_envAlt, m_envCont, m_envHoldBit;
    double      m_phase;                       // fractional clock/8 steps carried over between Render calls
    float       m_dac[32];
};
