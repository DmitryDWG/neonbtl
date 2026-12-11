/*  This file is part of NEONBTL.
    NEONBTL is free software: you can redistribute it and/or modify it under the terms
of the GNU Lesser General Public License as published by the Free Software Foundation,
either version 3 of the License, or (at your option) any later version.
    NEONBTL is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
See the GNU Lesser General Public License for more details.
    You should have received a copy of the GNU Lesser General Public License along with
NEONBTL. If not, see <http://www.gnu.org/licenses/>. */

// CardT16.cpp -- NEONBTL-NG: ARGON slot card model (YM2149F + "virtual modem"), see CardT16.h and docs/ai/research/t16-card-regs.md.

#include "stdafx.h"
#include "CardT16.h"
#include <cctype>
#include <cstdio>
#include <vector>
#include "../t16/src/bank_min.h"


// T19 (ADR-0111): telnet commands and options (RFC 854/857/858)
enum { TN_IAC = 255, TN_DONT = 254, TN_DO = 253, TN_WONT = 252, TN_WILL = 251, TN_SB = 250, TN_SE = 240, TNO_ECHO = 1, TNO_SGA = 3 };
enum { TNS_DATA = 0, TNS_IAC = 1, TNS_OPT = 2, TNS_SUB = 3, TNS_SUB_IAC = 4 };

CCardT16::CCardT16()
{
    m_net = nullptr;
    m_tzMin = 0;
    static uint8_t* s_psram = nullptr;              // the card's PSRAM (8 MB, APS6404L): module and file of PLAY live there,
    if (!s_psram)                                   // with the same allocator as the firmware (t16mem.c, psheap.c) --
    {                                               // the same "no memory" limits. One per process, kept until exit.
        s_psram = (uint8_t*)::malloc(8u << 20);
        t16mem_init(s_psram, s_psram ? 8u << 20 : 0);
    }
    if (!synth_bank_info()->source)                 // GM bank: the built-in "ARGON mini GM" as the card without a bank in flash
        synth_bank_load(bank_min, BANK_MIN_SIZE, BANK_SRC_BUILTIN);
    m_play = (play_t*)::calloc(1, sizeof(play_t));  // ~17 KB (PCM FIFO); libxmp context -- once
    play_init(m_play, 8u << 20);                    // modules up to 8 MB (the card: PSRAM)
    m_midi = (midi_t*)::calloc(1, sizeof(midi_t));  // ~8 KB (PCM FIFO) + a synthesizer copy
    midi_init(m_midi);
    m_gen = (gen_t*)::calloc(1, sizeof(gen_t));
    gen_init(m_gen);
    m_netsvc = (net_t*)::calloc(1, sizeof(net_t));  // ~17 KB (socket queues)
    net_init(m_netsvc, nullptr);
    m_sfx = (sfx_t*)::calloc(1, sizeof(sfx_t));     // ~19 KB (stream queue, voices)
    sfx_init(m_sfx);
    memset(&m_chan, 0, sizeof(m_chan));
    snd_init(&m_snd, m_play, m_midi, m_sfx, &m_chan, 0, nullptr);   // lat 0: the clock = frames taken = WAV sample index
    m_pcmFrames = 0;
    Reset();
}

CCardT16::~CCardT16()
{
    play_reset(m_play);
    synth_free(m_play->syn);
    synth_free(m_midi->syn);
    ::free(m_play);  // the libxmp context stays (one per card object, freed at exit)
    ::free(m_midi);
    ::free(m_gen);
    net_reset(m_netsvc);
    ::free(m_netsvc);
    sfx_reset(m_sfx);
    ::free(m_sfx);
}

void CCardT16::NextPcm(int16_t* l, int16_t* r)
{
    int16_t lr[2];
    snd_mix(&m_snd, lr, 1);  // PLAY + MIDI + SFX with a limit, as the firmware (audio_fill); SoundBoard: -6 dB
    *l = lr[0];
    *r = lr[1];
    m_pcmFrames++;
    if ((m_snd.clk.taken % 48u) == 0)  // ADR-0215: every 1 ms of sound -- events due by the clock (PLAY ROW/MARK, SFX END)
        ClockEvents();
}

void CCardT16::ClockEvents()
{
    uint32_t seq = m_chan.seq;
    play_events(m_play, &m_chan);
    sfx_events(m_sfx, &m_chan);
    if (m_chan.seq != seq) RefreshMirror();
}

bool CCardT16::LoadBank(const uint8_t* data, size_t size)
{
    static std::vector<uint8_t> s_bank;             // the synthesizers read the samples in place: the image must stay
    const uint8_t* sf2 = data;
    uint32_t n = (uint32_t)size;
    synth_bank_image(data, (uint32_t)size, &sf2, &n);   // a bank image (header + SF2) or a bare SF2
    std::vector<uint8_t> img(sf2, sf2 + n);
    play_reset(m_play);
    synth_free(m_play->syn);
    synth_free(m_midi->syn);
    bool ok = synth_bank_load(img.data(), n, BANK_SRC_FILE) != 0;
    if (ok) s_bank.swap(img);
    else synth_bank_load(bank_min, BANK_MIN_SIZE, BANK_SRC_BUILTIN);
    m_play->syn = synth_new();
    m_midi->syn = synth_new();
    midi_reset(m_midi);
    return ok;
}

const char* CCardT16::BankName() const { return synth_bank_info()->name; }

void CCardT16::Reset()
{
    m_ym.Reset();
    m_ymAddr = 0;
    m_ymCtrl = 0;
    m_scratch = 0;
    m_bkJoy = 0;
    m_netCtrl = 0;
    m_rx.clear();
    m_tx.clear();
    m_line.clear();
    m_echo = true;
    m_dataMode = false;
    m_online = m_connecting = false;
    m_plusCount = 0;
    m_msNow = m_msLastTx = m_msPlus = 0;
    m_tnMode = TN_AUTO;
    m_tnOn = m_tnCr = m_tnRemoteEcho = m_tnRemoteSga = m_tnLocalSga = false;
    m_tnState = TNS_DATA; m_tnVerb = 0;
    chan_init(&m_chan, "NEON-NG ARGON card, channel v3");  // v3: same text as the firmware default
    play_reset(m_play);
    play_register(m_play, &m_chan);  // v3: service PLAY
    midi_reset(m_midi);
    midi_register(m_midi, &m_chan);  // v3: service MIDI
    gen_reset(m_gen);
    gen_register(m_gen, &m_chan);    // v3: service GEN
    net_reset(m_netsvc);
    net_register(m_netsvc, &m_chan); // v3: service NET (the network below stays: SetNetB)
    sfx_reset(m_sfx);
    sfx_register(m_sfx, &m_chan);    // v3: service SFX (ADR-0215)
    chan_poll(&m_chan);              // the output holds the SYS READY event
    RefreshMirror();
}

void CCardT16::SetNetB(const netb_t* b)
{
    net_reset(m_netsvc);  // the sockets of the previous network are closed
    m_netsvc->b = b;
}

void CCardT16::TelnetSend(uint8_t verb, uint8_t opt)  // a negotiation answer goes whole or not at all
{
    if (m_tx.size() + 3 > TXFIFO) return;
    TxPut(TN_IAC); TxPut(verb); TxPut(opt);
}

// accept the server's ECHO and SGA, own SGA; refuse everything else; skip subnegotiations
int CCardT16::TelnetRx(uint8_t b)
{
    switch (m_tnState)
    {
    case TNS_DATA:
        if (b == TN_IAC) { m_tnState = TNS_IAC; return -1; }
        return b;
    case TNS_IAC:
        if (b == TN_IAC) { m_tnState = TNS_DATA; return TN_IAC; }
        if (b >= TN_WILL && b <= TN_DONT) { m_tnVerb = b; m_tnState = TNS_OPT; return -1; }
        m_tnState = b == TN_SB ? TNS_SUB : TNS_DATA;
        return -1;
    case TNS_OPT:
        m_tnState = TNS_DATA;
        if (m_tnVerb == TN_WILL)
        {
            if (b == TNO_ECHO) { if (!m_tnRemoteEcho) { m_tnRemoteEcho = true; TelnetSend(TN_DO, b); } }
            else if (b == TNO_SGA) { if (!m_tnRemoteSga) { m_tnRemoteSga = true; TelnetSend(TN_DO, b); } }
            else TelnetSend(TN_DONT, b);
        }
        else if (m_tnVerb == TN_WONT)
        {
            if (b == TNO_ECHO && m_tnRemoteEcho) { m_tnRemoteEcho = false; TelnetSend(TN_DONT, b); }
            else if (b == TNO_SGA && m_tnRemoteSga) { m_tnRemoteSga = false; TelnetSend(TN_DONT, b); }
        }
        else if (m_tnVerb == TN_DO)
        {
            if (b == TNO_SGA) { if (!m_tnLocalSga) { m_tnLocalSga = true; TelnetSend(TN_WILL, b); } }
            else TelnetSend(TN_WONT, b);
        }
        else
        {
            if (b == TNO_SGA && m_tnLocalSga) { m_tnLocalSga = false; TelnetSend(TN_WONT, b); }
        }
        return -1;
    case TNS_SUB:
        if (b == TN_IAC) m_tnState = TNS_SUB_IAC;
        return -1;
    default:
        m_tnState = b == TN_SE ? TNS_DATA : TNS_SUB;
        return -1;
    }
}

void CCardT16::TelnetTx(uint8_t b)
{
    if (b == '\n' && m_tnCr) { m_tnCr = false; return; }
    m_tnCr = b == '\r';
    if (b == TN_IAC) { TxPut(TN_IAC); TxPut(TN_IAC); }
    else if (b == '\r') { TxPut('\r'); TxPut('\n'); }
    else TxPut(b);
}

// "+NTP: YYYY-MM-DD HH:MM:SS" from seconds since 1970-01-01 (inverse of days_from_civil)
static void FormatNtp(int64_t t, char* o, size_t max)
{
    int64_t days = t >= 0 ? t / 86400 : -((-t + 86399) / 86400);
    int64_t sod = t - days * 86400;
    int64_t z = days + 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    unsigned mp = (5 * doy + 2) / 153;
    unsigned d = doy - (153 * mp + 2) / 5 + 1;
    unsigned mo = mp < 10 ? mp + 3 : mp - 9;
    int64_t y = (int64_t)yoe + era * 400 + (mo <= 2);
    snprintf(o, max, "+NTP: %04d-%02u-%02u %02u:%02u:%02u", (int)y, mo, d,
             (unsigned)(sod / 3600), (unsigned)(sod / 60 % 60), (unsigned)(sod % 60));
}

// The read mirror: what the bus interface (PIO + DMA on the RP2350) answers without any computation at read time
void CCardT16::RefreshMirror()
{
    ::memset(m_mirror, 0, sizeof(m_mirror));
    chan_bus_sync(&m_chan);  // v3: output cleanup after a channel reset (as core 1 of the card)
    m_mirror[R_XTX] = chan_xstat(&m_chan);
    m_mirror[R_XRX] = chan_xrx(&m_chan);
    m_mirror[R_XRXW] = chan_xrx(&m_chan);   // v3.1: 161574 = this byte + the next one (161576)
    m_mirror[R_XRXH] = chan_xrx2(&m_chan);
    m_mirror[R_YM_ADDR] = m_ymAddr;
    m_mirror[R_YM_DATA] = m_ym.Read(m_ymAddr);
    m_mirror[R_YM_CTRL] = m_ymCtrl;
    uint8_t st = NS_LINK;
    if (!m_rx.empty()) st |= NS_RXRDY;
    if (m_tx.size() < TXFIFO) st |= NS_TXRDY;
    if (m_online) st |= NS_DCD;
    if (!m_dataMode) st |= NS_CMD;
    if (m_netCtrl & NC_RXIE) st |= NS_RXIE;
    if (((st & NS_RXRDY) && (m_netCtrl & NC_RXIE)) || ((st & NS_TXRDY) && (m_netCtrl & NC_TXIE))) st |= NS_IRQ;
    m_mirror[R_NET_STAT] = st;
    m_mirror[R_NET_RXD] = m_rx.empty() ? 0 : m_rx.front();
    m_mirror[R_NET_TXD] = 0;  // write-only; the read of a MOVB (read-modify-write) sees 0 and has no side effect
    m_mirror[R_NET_CTRL] = m_netCtrl & (NC_RXIE | NC_TXIE);
    m_mirror[R_NET_RXCNT] = (uint8_t)(m_rx.size() > 255 ? 255 : m_rx.size());
    m_mirror[R_ID] = CARD_ID;
    m_mirror[R_VER] = CARD_VER;
    m_mirror[R_CAPS] = CAPS_YM | CAPS_NET | CAPS_BKPORT | CAPS_CHAN | CAPS_XRXW;  // bits: 0 YM, 1 network, 2 BK port (v2), 3 channel (v3), 4 XRXW (v3.1)
    m_mirror[R_BK_PORT] = m_bkJoy;  // input port of the BK (joystick): nothing connected -- 0, as BKBTL/MAME without a joystick; v2.1: BK_JOY
    m_mirror[R_BK_JOY] = m_bkJoy;
    m_mirror[R_SCRATCH] = m_scratch;
    for (int r = 0; r < 14; r++)  // v3.1: 161574/161576 read the channel (XRXW); R14/R15 (ports) are write-only now
        m_mirror[R_YM_DIRECT + r] = m_ym.Read(r);
}

uint16_t CCardT16::Peek(uint16_t address) const
{
    int idx = (address >> 1) & 31;
    // the PIO of the card (ADR-0180): SM0 (161500..161536) drives D7..D0 only; SM1 (161540..161576) drives the byte and the next
    // register of its group of four in D15..D8 (zero after the last of the group)
    uint8_t hi = (idx >= 16 && (idx & 3) != 3) ? m_mirror[idx + 1] : 0;
    return (uint16_t)(m_mirror[idx] | (hi << 8));
}

uint16_t CCardT16::Read(uint16_t address)
{
    int idx = (address >> 1) & 31;
    uint16_t v = Peek(address);
    if (idx == R_NET_RXD && !m_rx.empty())  // the only read with a side effect: pop the RX FIFO, then refresh the mirror
    {
        m_rx.pop_front();
        RefreshMirror();
    }
    else if (idx == R_XRX || idx == R_XRXW)  // v3: pop a byte of the channel output (v3.1 XRXW: two); the "firmware" may now
    {                                        // answer what waited for room
        if (idx == R_XRX) chan_bus_pop(&m_chan); else chan_bus_pop2(&m_chan);
        chan_poll(&m_chan);
        RefreshMirror();
    }
    return v;
}

bool CCardT16::GetIrq() const
{
    return (m_mirror[R_NET_STAT] & NS_IRQ) != 0 || (m_mirror[R_XTX] & XS_IRQ) != 0;  // INT7: modem or channel (v3)
}

void CCardT16::Write(uint16_t address, uint16_t data, bool isByte)
{
    int idx = (address >> 1) & 31;
    uint8_t byte = (uint8_t)data;  // v2 registers: D7..D0
    switch (idx)
    {
    case R_BK_PORT:  // v2: the BK port (177714 of the BK through U1 v7a): the AY protocol of the BK (BKBTL)
        if (isByte) m_ym.Write(m_ymAddr, (uint8_t)~byte);
        else m_ymAddr = (uint8_t)(~byte) & 15;
        break;
    case R_YM_ADDR: m_ymAddr = byte & 15; break;
    case R_YM_DATA: m_ym.Write(m_ymAddr, byte); break;
    case R_YM_CTRL:
        if (byte & 1) { m_ym.Reset(); m_ymAddr = 0; }
        m_ymCtrl = byte & 0xfe;
        break;
    case R_NET_TXD: ModemWrite(byte); break;
    case R_NET_CTRL:
        if (byte & NC_FLUSH) m_rx.clear();
        if ((byte & NC_HANGUP) && (m_online || m_connecting))
        {
            if (m_net) m_net->Close();
            m_online = m_connecting = false;
            m_dataMode = false;
            m_tx.clear();
            Respond("NO CARRIER");
        }
        m_netCtrl = byte & (NC_RXIE | NC_TXIE);
        break;
    case R_SCRATCH: m_scratch = byte; break;
    case R_BK_JOY: m_bkJoy = byte; break;  // v2.1 (T17 stage 3)
    case R_XTX: chan_bus_write(&m_chan, data, isByte ? 1 : 0); break;  // v3: word = 2 bytes, byte = 1
    case R_XRX: chan_bus_reset(&m_chan); break;                         // v3: channel reset
    default:
        if (idx >= R_YM_DIRECT) m_ym.Write(idx - R_YM_DIRECT, byte);
        break;  // other registers: read-only / reserved
    }
    chan_poll(&m_chan);  // v3: the card "firmware" (core 0) parses the channel at once
    RefreshMirror();
}

void CCardT16::RxPush(uint8_t b)
{
    if (m_rx.size() < RXFIFO) m_rx.push_back(b);
}

void CCardT16::Respond(const char* text)
{
    RxPush('\r'); RxPush('\n');
    for (const char* p = text; *p; p++) RxPush((uint8_t)*p);
    RxPush('\r'); RxPush('\n');
}

void CCardT16::Frame20ms()
{
    m_msNow += 20;
    if (m_pcmFrames == 0)  // ADR-0215: no sound output -- the card's sound path still runs: 960 frames per 20 ms (the clock goes on)
    {
        int16_t buf[2 * 240];
        for (int i = 0; i < 4; i++)
            snd_mix(&m_snd, buf, 240);
        ClockEvents();
    }
    m_pcmFrames = 0;
    // v3 PLAY: as the card renders ahead into its FIFO, here exactly 20 ms per frame; without sound output (or ahead of it)
    // the FIFO keeps at most 3 frames -- the module time follows the emulated time
    if (play_level(m_play) > 3 * PLAY_TICK)
        play_drop(m_play, play_level(m_play) - 3 * PLAY_TICK);
    play_pump(m_play, PLAY_TICK);
    if (play_level(m_play) < 2 * PLAY_TICK)  // start: one frame in reserve -- the sound path never runs dry at a frame edge
        play_pump(m_play, PLAY_TICK);
    if (midi_level(m_midi) > 3 * PLAY_TICK)  // v3 MIDI: the same, events of the frame sound from the next one
        midi_drop(m_midi, midi_level(m_midi) - 3 * PLAY_TICK);
    midi_pump(m_midi, 2 * PLAY_TICK);
    uint32_t seq = m_chan.seq;
    chan_poll(&m_chan);  // events of the services (STATE, END)
    if (m_chan.seq != seq) RefreshMirror();
    // escape: guard time >= 1 s, "+++", guard time >= 1 s -> command mode (connection kept)
    if (m_dataMode && m_plusCount == 3 && m_msNow - m_msPlus >= 1000)
    {
        m_dataMode = false;
        m_plusCount = 0;
        Respond("OK");
        RefreshMirror();
    }
}

void CCardT16::ModemWrite(uint8_t b)
{
    if (m_dataMode)
    {
        if (b == '+' && (m_plusCount > 0 || m_msNow - m_msLastTx >= 1000) && m_plusCount < 3)
        {
            m_plusCount++;
            m_msPlus = m_msNow;
        }
        else
            m_plusCount = 0;
        m_msLastTx = m_msNow;
        if (m_tnOn) TelnetTx(b);
        else TxPut(b);
        return;
    }
    // command mode: line editing, echo
    if (m_echo) RxPush(b);
    if (b == '\r')
    {
        std::string line = m_line;
        m_line.clear();
        CommandLine(line);
    }
    else if (b == 8 || b == 127)
    {
        if (!m_line.empty()) m_line.pop_back();
    }
    else if (b >= ' ' && m_line.size() < 80)
        m_line.push_back((char)b);
}

void CCardT16::CommandLine(const std::string& raw)
{
    std::string s;
    for (char c : raw) if (c != ' ') s.push_back((char)toupper((unsigned char)c));
    if (s.size() < 2 || s[0] != 'A' || s[1] != 'T')
        return;  // not a command: ignored (as a Hayes modem)
    size_t i = 2;
    while (i < s.size())
    {
        char c = s[i++];
        if (c == 'E') { m_echo = !(i < s.size() && s[i] == '0'); if (i < s.size() && isdigit((unsigned char)s[i])) i++; }
        else if (c == 'Z') { if (m_online || m_connecting) { if (m_net) m_net->Close(); } m_online = m_connecting = false; m_dataMode = false; m_tx.clear(); m_echo = true; m_tnMode = TN_AUTO; }
        else if (c == 'H') { if (i < s.size() && isdigit((unsigned char)s[i])) i++; if (m_online || m_connecting) { if (m_net) m_net->Close(); } m_online = m_connecting = false; m_tx.clear(); }
        else if (c == 'I') { if (i < s.size() && isdigit((unsigned char)s[i])) i++; Respond("NEON-NG ARGON VIRTUAL MODEM 1"); }
        else if (c == 'O')
        {
            if (!m_online) { Respond("NO CARRIER"); return; }
            m_dataMode = true; m_plusCount = 0; m_msLastTx = m_msNow;
            Respond("CONNECT");
            return;
        }
        else if (c == 'D')
        {
            // ATDT/ATDP/ATD host[:port] -- outgoing TCP connection (only hosts the host side allows; default 127.0.0.1 only)
            if (i < s.size() && (s[i] == 'T' || s[i] == 'P')) i++;
            std::string t;  // host names are case-insensitive: the rest of the line, lower case, without spaces
            for (size_t k = i; k < s.size(); k++) t.push_back((char)tolower((unsigned char)s[k]));
            std::string host = t; int port = 23;
            size_t colon = t.rfind(':');
            if (colon != std::string::npos) { host = t.substr(0, colon); port = atoi(t.c_str() + colon + 1); }
            if (m_online || m_connecting || host.empty() || port <= 0 || port > 65535 || m_net == nullptr || !m_net->Connect(host, port))
            {
                Respond("NO CARRIER");
                return;
            }
            m_connecting = true;
            m_tnOn = m_tnMode == TN_ON || (m_tnMode == TN_AUTO && port == 23 && host != "usb");
            m_tnState = TNS_DATA; m_tnCr = false;
            m_tnRemoteEcho = m_tnRemoteSga = m_tnLocalSga = false;
            return;  // the answer (CONNECT / NO CARRIER) comes from NetConnected()
        }
        else if (c == '+')  // T19 extensions: the rest of the line is one command
        {
            char r[40];
            size_t n = s.size();
            if (s.compare(i, 2, "TN") == 0)
            {
                i += 2;
                if (i + 1 == n && s[i] == '?') { snprintf(r, sizeof(r), "+TN: %d", m_tnMode); Respond(r); }
                else if (i + 2 == n && s[i] == '=' && s[i + 1] >= '0' && s[i + 1] <= '2') m_tnMode = s[i + 1] - '0';
                else { Respond("ERROR"); return; }
            }
            else if (s.compare(i, 2, "TZ") == 0)
            {
                i += 2;
                if (i + 1 == n && s[i] == '?')
                {
                    int a = m_tzMin < 0 ? -m_tzMin : m_tzMin;
                    snprintf(r, sizeof(r), "+TZ: %c%02d:%02d", m_tzMin < 0 ? '-' : '+', a / 60, a % 60);
                    Respond(r);
                }
                else if (i + 1 < n && s[i] == '=' && (s[i + 1] == '+' || s[i + 1] == '-'))  // +H, +HH, +HH:MM, +HHMM
                {
                    int sign = s[i + 1] == '-' ? -1 : 1, hh = 0, mm = 0, nd = 0;
                    size_t k = i + 2;
                    while (k < n && isdigit((unsigned char)s[k]) && nd < 2) { hh = hh * 10 + (s[k++] - '0'); nd++; }
                    if (k < n && s[k] == ':') k++;
                    if (k < n)
                    {
                        if (k + 2 != n || !isdigit((unsigned char)s[k]) || !isdigit((unsigned char)s[k + 1])) { Respond("ERROR"); return; }
                        mm = (s[k] - '0') * 10 + (s[k + 1] - '0');
                    }
                    int v = sign * (hh * 60 + mm);
                    if (nd == 0 || mm > 59 || v < -720 || v > 840) { Respond("ERROR"); return; }
                    m_tzMin = v;
                }
                else { Respond("ERROR"); return; }
            }
            else if (s.compare(i, 3, "NTP") == 0)
            {
                i += 3;
                if (i < n && s[i] != '=') { Respond("ERROR"); return; }
                std::string host;
                for (size_t k = i + 1; k < n && host.size() < 63; k++) host.push_back((char)tolower((unsigned char)s[k]));
                if (host.empty()) host = "pool.ntp.org";
                int64_t t = 0;
                if (m_connecting || m_net == nullptr || !m_net->NtpTime(host, t)) { Respond("ERROR"); return; }
                FormatNtp(t + (int64_t)m_tzMin * 60, r, sizeof(r));
                Respond(r);
            }
            else { Respond("ERROR"); return; }
            break;
        }
        else if (c == 'S' || c == 'X' || c == 'V' || c == 'Q' || c == 'L' || c == 'M' || c == '&')  // accepted and ignored (with their digits)
        {
            while (i < s.size() && (isdigit((unsigned char)s[i]) || s[i] == '=' || s[i] == '?')) i++;
        }
        else { Respond("ERROR"); return; }
    }
    Respond("OK");
}

void CCardT16::NetConnected(bool ok)
{
    m_connecting = false;
    if (ok)
    {
        m_online = true;
        m_dataMode = true;
        m_plusCount = 0;
        m_msLastTx = m_msNow;
        Respond("CONNECT");
    }
    else
        Respond("NO CARRIER");
    RefreshMirror();
}

size_t CCardT16::NetReceive(const uint8_t* data, size_t len)
{
    if (!m_online) return len;
    size_t n = 0;
    while (n < len && m_rx.size() < RXFIFO)
    {
        int d = m_tnOn ? TelnetRx(data[n]) : data[n];
        n++;
        if (d >= 0) m_rx.push_back((uint8_t)d);
    }
    RefreshMirror();
    return n;
}

void CCardT16::NetClosed()
{
    bool was = m_online || m_connecting;
    m_online = m_connecting = false;
    m_dataMode = false;
    m_tx.clear();
    if (was) Respond("NO CARRIER");
    RefreshMirror();
}

size_t CCardT16::NetTakeTx(uint8_t* buf, size_t max)
{
    size_t n = 0;
    while (n < max && !m_tx.empty()) { buf[n++] = m_tx.front(); m_tx.pop_front(); }
    if (n) RefreshMirror();
    return n;
}
