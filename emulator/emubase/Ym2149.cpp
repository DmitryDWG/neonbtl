/*  This file is part of NEONBTL.
    NEONBTL is free software: you can redistribute it and/or modify it under the terms
of the GNU Lesser General Public License as published by the Free Software Foundation,
either version 3 of the License, or (at your option) any later version.
    NEONBTL is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
See the GNU Lesser General Public License for more details.
    You should have received a copy of the GNU Lesser General Public License along with
NEONBTL. If not, see <http://www.gnu.org/licenses/>. */

// Ym2149.cpp -- NEONBTL-NG: YM2149F / AY-3-8910 model, see Ym2149.h.

#include "stdafx.h"
#include "Ym2149.h"
#include <cmath>

// unused bits of the registers read as 0 (AY-3-8910 register map): R1/R3/R5 4 bits, R6 5 bits, R8-R10 5 bits, R13 4 bits
static const uint8_t g_regMask[16] = { 0xff, 0x0f, 0xff, 0x0f, 0xff, 0x0f, 0x1f, 0xff, 0x1f, 0x1f, 0x1f, 0xff, 0xff, 0x0f, 0xff, 0xff };

CYm2149::CYm2149()
{
    m_clock = 1750000.0;
    m_stereo = STEREO_ACB;
    for (int i = 0; i < 32; i++)
        m_dac[i] = (i == 0) ? 0.0f : (float)pow(10.0, (i - 31) * 1.5 / 20.0);
    Reset();
}

void CYm2149::Reset()
{
    ::memset(m_reg, 0, sizeof(m_reg));
    for (int i = 0; i < 3; i++) { m_toneCnt[i] = 0; m_toneOut[i] = false; }
    m_noiseCnt = 0;
    m_noiseLfsr = 1;
    m_noiseOut = false;
    m_noiseHalf = false;
    m_envCnt = 0;
    m_envStep = 0;
    m_envHold = true;
    m_envAttack = false;
    m_envAlt = m_envCont = m_envHoldBit = false;
    m_phase = 0.0;
}

void CYm2149::Write(int reg, uint8_t value)
{
    reg &= 15;
    m_reg[reg] = value & g_regMask[reg];
    if (reg == 13)  // envelope shape: restart (CONT bit 3, ATT bit 2, ALT bit 1, HOLD bit 0)
    {
        m_envCont = (value & 8) != 0;
        m_envAttack = (value & 4) != 0;
        m_envAlt = (value & 2) != 0;
        m_envHoldBit = (value & 1) != 0;
        m_envStep = 0;
        m_envCnt = 0;
        m_envHold = false;
    }
}

void CYm2149::StepClock8()
{
    for (int ch = 0; ch < 3; ch++)
    {
        int tp = m_reg[ch * 2] | ((m_reg[ch * 2 + 1] & 0x0f) << 8);
        if (tp == 0) tp = 1;
        if (++m_toneCnt[ch] >= tp)
        {
            m_toneCnt[ch] = 0;
            m_toneOut[ch] = !m_toneOut[ch];
        }
    }
    int np = m_reg[6] & 0x1f;
    if (np == 0) np = 1;
    if (++m_noiseCnt >= 2 * np)  // noise LFSR shifts at clock / (16 * NP)
    {
        m_noiseCnt = 0;
        uint32_t bit = (m_noiseLfsr ^ (m_noiseLfsr >> 3)) & 1;  // 17-bit LFSR, taps 17 and 14
        m_noiseLfsr = (m_noiseLfsr >> 1) | (bit << 16);
        m_noiseOut = (m_noiseLfsr & 1) != 0;
    }
    int ep = m_reg[11] | (m_reg[12] << 8);
    if (ep == 0) ep = 1;
    if (!m_envHold && ++m_envCnt >= ep)  // YM2149: 32 steps per segment
    {
        m_envCnt = 0;
        if (++m_envStep >= 32)
        {
            if (!m_envCont)
            {
                m_envHold = true;          // shapes 0-7: one segment, then level 0
                m_envAttack = false;
                m_envStep = 31;            // level = 31 - 31 = 0 with attack false
            }
            else if (m_envHoldBit)
            {
                // hold: final level = 31 if (ATT xor ALT) else 0 (shapes 9/11/13/15); level = attack ? step : 31 - step
                if (m_envAlt) m_envAttack = !m_envAttack;
                m_envHold = true;
                m_envStep = 31;
            }
            else
            {
                if (m_envAlt) m_envAttack = !m_envAttack;
                m_envStep = 0;
            }
        }
    }
}

void CYm2149::Render(double seconds, float* pLeft, float* pRight)
{
    double steps = seconds * m_clock / 8.0;
    double accL = 0.0, accR = 0.0, tot = 0.0;
    for (;;)
    {
        // current output levels
        int envLevel = m_envAttack ? m_envStep : 31 - m_envStep;
        float v[3];
        for (int ch = 0; ch < 3; ch++)
        {
            uint8_t vol = m_reg[8 + ch];
            int amp = (vol & 0x10) ? envLevel : ((vol & 0x0f) ? (vol & 0x0f) * 2 + 1 : 0);
            bool toneOn = (m_reg[7] & (1 << ch)) != 0 || m_toneOut[ch];
            bool noiseOn = (m_reg[7] & (8 << ch)) != 0 || m_noiseOut;
            v[ch] = (toneOn && noiseOn) ? m_dac[amp] : 0.0f;
        }
        float l, r;
        switch (m_stereo)
        {
        case STEREO_ABC: l = (v[0] + 0.5f * v[1]) / 1.5f; r = (v[2] + 0.5f * v[1]) / 1.5f; break;
        case STEREO_ACB: l = (v[0] + 0.5f * v[2]) / 1.5f; r = (v[1] + 0.5f * v[2]) / 1.5f; break;
        default: l = r = (v[0] + v[1] + v[2]) / 3.0f; break;
        }
        double span = 1.0 - m_phase;  // time (in clock/8 steps) until the next step
        if (span > steps)
        {
            accL += l * steps; accR += r * steps; tot += steps;
            m_phase += steps;
            break;
        }
        accL += l * span; accR += r * span; tot += span;
        steps -= span;
        m_phase = 0.0;
        StepClock8();
    }
    *pLeft = tot > 0 ? (float)(accL / tot) : 0.0f;
    *pRight = tot > 0 ? (float)(accR / tot) : 0.0f;
}
