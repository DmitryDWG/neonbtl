/*  This file is part of NEONBTL.
    NEONBTL is free software: you can redistribute it and/or modify it under the terms
of the GNU Lesser General Public License as published by the Free Software Foundation,
either version 3 of the License, or (at your option) any later version.
    NEONBTL is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
See the GNU Lesser General Public License for more details.
    You should have received a copy of the GNU Lesser General Public License along with
NEONBTL. If not, see <http://www.gnu.org/licenses/>. */

// SoundBoard.cpp -- sound output of the board (replaces the NEONBTL averaging of both timers).
//
// Only OUT0..OUT2 of D24 (161020-161026) reach the speaker; the timer D16 (161010-161016) acts through the GATE inputs of D24
// (OUT0/1/2 D16 -> GATE0/1/2 D24), i.e. inside the timer model (reference/schematic/pk11-16_mod.net: D24.10/13/17 -> R62/R60/R61,
// D16.10/13/17 -> D24.11/14/16; TO-PV 4.3.6).
//
// Pipeline: 2 MHz 0/1 levels -> CIC decimator (order 4, R = 8, per voice; droop -0.37 dB at 20 kHz, images near k*250 kHz
// rejected by > 80 dB) -> 250 kHz: analog stage (see below) -> polyphase FIR resampler 250 kHz -> 48 kHz (L = 24, M = 125,
// Kaiser window, beta 7.86, passband 0..20 kHz, stopband from 28 kHz, ~80 dB) -> 16-bit PCM.
//
// Analog stage, parameters from the netlist (values) and estimates [assumption] (docs/ai/research/emu-ng-serial-sound.md par. 3.3):
//  MONO_SPEAKER (original): three 11k (R60-R62) into node NET00044 -> C24 4.7uF -> base of VT3 KT972A (Darlington) with R63 5.1k
//   base-GND and R64 5.1k collector-base (shunt feedback), speaker between +5 V and the collector. The base is a low-impedance
//   node, so the input current is (mean of the three outputs) / (11k/3) through C24: high-pass, fc = 1/(2*pi*3.67k*4.7uF) = 9.2 Hz;
//   Vc = Vq - R64 * i, Vq = Vbe * (1 + R64/R63) = 2.6 V [Vbe = 1.3 V assumed], Vc limited to [1.0 V (saturation, assumed), 5.0 V
//   (cut-off)] -- clipping when two or three voices switch together. Output = speaker voltage change (Vq - Vc). Timer output
//   swing 3.3 V (NMOS VOH ~3.5 V / VOL 0.2 V, assumed).
//  STEREO_RDC: RDC mod (reference/mods/Stereo Output/stereo-out.png, README): RIGHT = 0.4*OUT0 + 0.2*OUT1, LEFT = 0.2*OUT1 + 0.4*OUT2,
//   each node 600 Ohm || 0.1 uF -> low-pass 2.65 kHz; model assumes 4.7 uF / 10k line coupling (3.2 Hz high-pass).

#include "stdafx.h"
#include "SoundBoard.h"
#include <cmath>
#include <algorithm>


//////////////////////////////////////////////////////////////////////

namespace
{
const float FS_A = 250000.0f;              // analog-stage sample rate
const float T_A = 1.0f / FS_A;
const float SWING = 3.3f;                  // timer output swing, V [assumption]
// MONO_SPEAKER
const float R_TH = 11000.0f / 3.0f;        // three 11k in parallel (R60, R61, R62)
const float C24 = 4.7e-6f;
const float R64 = 5100.0f, R63 = 5100.0f;
const float VBE = 1.3f;                    // KT972A Darlington Vbe [assumption]
const float VQ = VBE * (1.0f + R64 / R63); // quiescent collector voltage
const float VC_MIN = 1.0f;                 // saturation limit [assumption]
const float VCC = 5.0f;
// STEREO_RDC
const float R_RDC = 600.0f;                // R1 || R2 || R5 = 1.5k || 3k || 1.5k
const float C_RDC = 0.1e-6f;
const float RC_LINE = (600.0f + 10000.0f) * 4.7e-6f;  // assumed line-out coupling: 4.7 uF into 10k
// resampler
const int RS_L = 24, RS_M = 125;           // 250000 * 24 / 125 = 48000
}

static double BesselI0(double x)
{
    double sum = 1.0, term = 1.0, k = 1.0;
    for (int i = 1; i < 50; i++)
    {
        term *= (x / (2.0 * k)) * (x / (2.0 * k));
        sum += term;
        k += 1.0;
        if (term < 1e-12 * sum) break;
    }
    return sum;
}

CSoundBoard::CSoundBoard()
{
    m_mode = NEON_SOUND_MONO_SPEAKER;
    m_callback = nullptr;
    m_ym = nullptr;
    m_cardPcm = nullptr;
    m_timersMuted = false;
    m_ymPrimed = false;
    m_aHp = (float)(R_TH * C24 / (R_TH * C24 + T_A));
    m_aLp = (float)(T_A / (R_RDC * C_RDC + T_A));
    m_aDc = (float)(RC_LINE / (RC_LINE + T_A));
    DesignFir();
    Reset();
}

void CSoundBoard::DesignFir()
{
    // prototype low-pass at FS_A * L = 6 MHz: cutoff 24 kHz (transition 20..28 kHz), Kaiser beta 7.86 (~80 dB)
    const double fsUp = (double)FS_A * RS_L;
    const double fc = 24000.0;
    const double beta = 7.857;
    m_firPhaseLen = 157;
    const int n = m_firPhaseLen * RS_L;
    std::vector<double> h(n);
    double sum = 0.0;
    const double mid = (n - 1) / 2.0;
    const double i0b = BesselI0(beta);
    const double PI = 3.14159265358979323846;
    for (int k = 0; k < n; k++)
    {
        double x = k - mid;
        double s = 2.0 * fc / fsUp;
        double sinc = (x == 0.0) ? s : sin(PI * s * x) / (PI * x);
        double r = 2.0 * k / (n - 1) - 1.0;
        double q = 1.0 - r * r;
        double w = BesselI0(beta * sqrt(q > 0.0 ? q : 0.0)) / i0b;
        h[k] = sinc * w;
        sum += h[k];
    }
    // DC gain L (zero-stuffed input), stored per phase: m_fir[phase * P + j] = h[phase + j * L]
    m_fir.assign(n, 0.0f);
    for (int ph = 0; ph < RS_L; ph++)
        for (int j = 0; j < m_firPhaseLen; j++)
            m_fir[ph * m_firPhaseLen + j] = (float)(h[ph + j * RS_L] * RS_L / sum);
    m_bufL.assign(2 * m_firPhaseLen, 0.0f);
    m_bufR.assign(2 * m_firPhaseLen, 0.0f);
}

void CSoundBoard::Reset()
{
    m_phase = 0;
    ::memset(m_i, 0, sizeof(m_i));
    ::memset(m_c, 0, sizeof(m_c));
    m_primed = false;
    m_warmup = 4;
    m_hpX = m_hpY = 0.0f;
    m_lpL = m_lpR = 0.0f;
    m_dcXL = m_dcYL = m_dcXR = m_dcYR = 0.0f;
    std::fill(m_bufL.begin(), m_bufL.end(), 0.0f);
    std::fill(m_bufR.begin(), m_bufR.end(), 0.0f);
    m_bufPos = 0;
    m_tNext = RS_L;
}

void CSoundBoard::SetMode(int mode)
{
    if (mode < NEON_SOUND_MONO_SPEAKER || mode > NEON_SOUND_STEREO_RDC)
        mode = NEON_SOUND_MONO_SPEAKER;
    if (mode != m_mode)
    {
        m_mode = mode;
        Reset();
    }
}

void CSoundBoard::Decimated()
{
    float v[3];
    for (int k = 0; k < 3; k++)
    {
        uint32_t y = m_i[k][3];
        for (int s = 0; s < 4; s++)
        {
            uint32_t t = y - m_c[k][s];
            m_c[k][s] = y;
            y = t;
        }
        v[k] = (float)(int32_t)y * (1.0f / 4096.0f);  // R^N = 8^4: 0..1 = share of the 4 us the output was high
    }

    if (m_warmup > 0)  // the CIC output is not valid yet: silence, the filters are primed with the first valid sample (no click)
    {
        m_warmup--;
        Emit(0.0f, 0.0f);
        return;
    }
    float outL, outR;
    if (m_mode == NEON_SOUND_MONO_SPEAKER)
    {
        float vth = SWING * (v[0] + v[1] + v[2]) * (1.0f / 3.0f);
        if (!m_primed) { m_hpX = vth; m_hpY = 0.0f; m_dcXL = 0.0f; m_dcYL = 0.0f; m_primed = true; }
        m_hpY = m_aHp * (m_hpY + vth - m_hpX);  // C24 into the low-impedance base node
        m_hpX = vth;
        float vc = VQ - (R64 / R_TH) * m_hpY;
        if (vc < VC_MIN) vc = VC_MIN;
        if (vc > VCC) vc = VCC;
        float s = VQ - vc;                      // speaker voltage change
        m_dcYL = m_aDc * (m_dcYL + s - m_dcXL);  // the cone does not follow DC (after asymmetric clipping)
        m_dcXL = s;
        outL = outR = m_dcYL * (1.0f / 2.5f);
    }
    else
    {
        float r = SWING * (0.4f * v[0] + 0.2f * v[1]);
        float l = SWING * (0.2f * v[1] + 0.4f * v[2]);
        if (!m_primed) { m_lpL = l; m_lpR = r; m_dcXL = l; m_dcXR = r; m_dcYL = m_dcYR = 0.0f; m_primed = true; }
        m_lpL += (l - m_lpL) * m_aLp;
        m_lpR += (r - m_lpR) * m_aLp;
        {
            m_dcYL = m_aDc * (m_dcYL + m_lpL - m_dcXL);  m_dcXL = m_lpL;
            m_dcYR = m_aDc * (m_dcYR + m_lpR - m_dcXR);  m_dcXR = m_lpR;
            outL = m_dcYL * (0.8f / (0.3f * SWING));
            outR = m_dcYR * (0.8f / (0.3f * SWING));
        }
    }
    if (m_timersMuted)
        outL = outR = 0.0f;
    if (m_ym != nullptr)  // ARGON card: YM levels 0..1 -> AC (3.2 Hz), gain 0.8
    {
        float yl, yr;
        m_ym->Render(T_A, &yl, &yr);
        if (!m_ymPrimed) { m_ymX[0] = yl; m_ymX[1] = yr; m_ymY[0] = m_ymY[1] = 0.0f; m_ymPrimed = true; }
        m_ymY[0] = m_aDc * (m_ymY[0] + yl - m_ymX[0]);  m_ymX[0] = yl;
        m_ymY[1] = m_aDc * (m_ymY[1] + yr - m_ymX[1]);  m_ymX[1] = yr;
        outL += 0.8f * m_ymY[0];
        outR += 0.8f * m_ymY[1];
    }
    Emit(outL, outR);
}

void CSoundBoard::Emit(float l, float r)
{
    const int P = m_firPhaseLen;
    m_bufPos = (m_bufPos == 0) ? P - 1 : m_bufPos - 1;
    m_bufL[m_bufPos] = m_bufL[m_bufPos + P] = l;
    m_bufR[m_bufPos] = m_bufR[m_bufPos + P] = r;
    m_tNext -= RS_L;
    while (m_tNext < RS_L)  // at most once per input sample (M > L)
    {
        const float* h = &m_fir[m_tNext * P];
        const float* xl = &m_bufL[m_bufPos];
        const float* xr = &m_bufR[m_bufPos];
        float al = 0.0f, ar = 0.0f;
        for (int j = 0; j < P; j++)
        {
            al += h[j] * xl[j];
            ar += h[j] * xr[j];
        }
        m_tNext += RS_M;
        if (m_cardPcm != nullptr)  // ARGON v3: the card player, as on the card: module at -6 dB next to the YM
        {
            int16_t pl, pr;
            m_cardPcm->NextPcm(&pl, &pr);
            al += pl * (0.5f / 32768.0f);
            ar += pr * (0.5f / 32768.0f);
        }
        int il = (int)lrintf(al * 32767.0f), ir = (int)lrintf(ar * 32767.0f);
        if (il > 32767) il = 32767;
        if (il < -32768) il = -32768;
        if (ir > 32767) ir = 32767;
        if (ir < -32768) ir = -32768;
        if (il != m_prevL || ir != m_prevR) ++m_changes;
        m_prevL = il; m_prevR = ir;
        if (m_callback != nullptr)
            (*m_callback)((unsigned short)(short)il, (unsigned short)(short)ir);
    }
}


//////////////////////////////////////////////////////////////////////
