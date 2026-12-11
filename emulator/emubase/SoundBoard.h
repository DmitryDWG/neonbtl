/*  This file is part of NEONBTL.
    NEONBTL is free software: you can redistribute it and/or modify it under the terms
of the GNU Lesser General Public License as published by the Free Software Foundation,
either version 3 of the License, or (at your option) any later version.
    NEONBTL is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
See the GNU Lesser General Public License for more details.
    You should have received a copy of the GNU Lesser General Public License along with
NEONBTL. If not, see <http://www.gnu.org/licenses/>. */

// SoundBoard.h -- sound output of the board: OUT0..OUT2 of the timer D24 -> analog stage -> PCM.
// 2 MHz (timer clock) -> CIC (order 4, R = 8) -> 250 kHz: analog model -> polyphase FIR 24/125 -> 48 kHz.
// See docs/ai/research/emu-ng-serial-sound.md par. 3.

#pragma once

#include <vector>
#include "Ym2149.h"

// Sound generator callback function type (signed 16-bit PCM samples passed as unsigned short)
typedef void (CALLBACK* SOUNDGENCALLBACK)(unsigned short L, unsigned short R);

enum NeonSoundMode
{
    NEON_SOUND_MONO_SPEAKER = 0,  // original board: R60/R61/R62 11k -> C24 4.7uF -> VT3 KT972A (shunt feedback R64/R63), speaker
    NEON_SOUND_STEREO_RDC = 1,    // RDC "Stereo Output" mod: OUT0 -> right, OUT2 -> left, OUT1 -> both
};

// ARGON v3: PCM of the slot card (service PLAY), 48 kHz frames, mixed into the output after the resampler
class ICardPcm
{
public:
    virtual ~ICardPcm() {}
    virtual void NextPcm(int16_t* l, int16_t* r) = 0;
};

class CSoundBoard
{
public:
    static const int OUTRATE = 48000;     // output sample rate, Hz
    static const int CICRATE = 250000;    // after the CIC decimator (2 MHz / 8)
    CSoundBoard();
    void        SetMode(int mode);
    int         GetMode() const { return m_mode; }
    void        SetCallback(SOUNDGENCALLBACK cb) { m_callback = cb; }
    bool        IsActive() const { return m_callback != nullptr; }
    // ARGON: YM2149 of the slot card (its own 3.5 mm jack; here mixed into the output, as both on one amplifier)
    void        SetYm(CYm2149* ym) { m_ym = ym; m_ymPrimed = false; }
    void        SetCardPcm(ICardPcm* pcm) { m_cardPcm = pcm; }  // ARGON v3: card player (48 kHz, after the resampler)
    void        SetTimersMuted(bool on) { m_timersMuted = on; }   // only the YM (bench --ym-only)
    void        Reset();               // clears filter states (next sample primes the DC blocks: no click)
    // One timer clock (2 MHz): the levels of OUT0..OUT2 of D24
    int GetChanges() const { return m_changes; }
    void BeginFrame() { m_changes = 0; }
    inline void Tick(bool o0, bool o1, bool o2)
    {
        // CIC integrators (order 4) per voice; wrap-around arithmetic is intended
        m_i[0][0] += o0 ? 1u : 0u;  m_i[0][1] += m_i[0][0];  m_i[0][2] += m_i[0][1];  m_i[0][3] += m_i[0][2];
        m_i[1][0] += o1 ? 1u : 0u;  m_i[1][1] += m_i[1][0];  m_i[1][2] += m_i[1][1];  m_i[1][3] += m_i[1][2];
        m_i[2][0] += o2 ? 1u : 0u;  m_i[2][1] += m_i[2][0];  m_i[2][2] += m_i[2][1];  m_i[2][3] += m_i[2][2];
        if (++m_phase >= 8) { m_phase = 0; Decimated(); }
    }
private:
    void        Decimated();           // one 250 kHz sample
    void        Emit(float l, float r);
    void        DesignFir();
    int         m_mode;
    int m_changes = 0, m_prevL = 0, m_prevR = 0;
    SOUNDGENCALLBACK m_callback;
    int         m_phase;
    uint32_t    m_i[3][4];             // CIC integrators (OUT0..OUT2, BK_BEEP)
    uint32_t    m_c[3][4];             // CIC comb delay registers
    // analog stage state
    bool        m_primed;
    CYm2149*    m_ym;
    ICardPcm*   m_cardPcm;
    bool        m_timersMuted, m_ymPrimed;
    float       m_ymX[2], m_ymY[2];        // YM DC block (coupling capacitor of the card output)
    int         m_warmup;              // CIC outputs to skip after Reset (order 4: the comb pipeline is filled after 4 outputs)
    float       m_hpX, m_hpY;          // mono: C24 high-pass (input / output)
    float       m_lpL, m_lpR;          // stereo: C1/C2 low-pass
    float       m_dcXL, m_dcYL, m_dcXR, m_dcYR;  // output coupling / DC block
    float       m_aHp, m_aLp, m_aDc;   // filter coefficients
    // resampler 250 kHz -> 48 kHz (L = 24, M = 125)
    std::vector<float> m_fir;          // prototype at 6 MHz, m_firPhaseLen taps per phase
    int         m_firPhaseLen;
    std::vector<float> m_bufL, m_bufR; // input history, doubled ring
    int         m_bufPos;
    int         m_tNext;               // next output time in 6 MHz units, relative to the current input sample * 24
};
