/*  This file is part of NEONBTL.
    NEONBTL is free software: you can redistribute it and/or modify it under the terms
of the GNU Lesser General Public License as published by the Free Software Foundation,
either version 3 of the License, or (at your option) any later version.
    NEONBTL is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
See the GNU Lesser General Public License for more details.
    You should have received a copy of the GNU Lesser General Public License along with
NEONBTL. If not, see <http://www.gnu.org/licenses/>. */

// Board.h
//

#pragma once

#include "Defines.h"
#include "Usart8251.h"  // NEONBTL-NG: KR580VV51A model
#include "SoundBoard.h"    // NEONBTL-NG: sound output (D24 -> analog stage -> PCM)
#include "CardT16.h"    // NEONBTL-NG: ARGON slot card (YM2149F + network), window 161500-161577

class CProcessor;
class Motherboard;
class CFloppyController;
class CHardDrive;


//////////////////////////////////////////////////////////////////////

// Valid RAM slot combinations:
//  BANK 0      BANK 1
// 2 х 256K              = 0.5M
// 2 х 256K  + 2 х 256K  = 1M
// 2 х 256K  + 2 х 1M    = 2.5M
// 2 х 1M                = 2M
// 2 х 1M    + 2 х 256K  = 2.5M
// 2 х 1M    + 2 х 1M    = 4M

// Machine configurations
enum NeonConfiguration
{
    NEON_COPT_BKWIN = 2,  // RDC BK register window, USER 177700-177777
    NEON_COPT_RAMBANK0_MASK = 3 << 4,  // bits 4-5
    NEON_COPT_RAMBANK1_MASK = 3 << 6,  // bits 6-7
    NEON_COPT_RAMSIZE_MASK = 4096 | 2048 | 1024 | 512,  // bits 9-12
};

const uint32_t NEON_RAM_MAX_BYTES = 4096u * 1024u;
inline int NeonConfRamKb(int conf) { return conf & NEON_COPT_RAMSIZE_MASK; }
inline int NeonConfSetRam(int conf, int kb)
{
    int banks = kb == 4096 ? ((2 << 4) | (2 << 6)) : kb == 2048 ? (2 << 4) : kb == 1024 ? ((1 << 4) | (1 << 6)) : (1 << 4);
    return (conf & ~(NEON_COPT_RAMSIZE_MASK | NEON_COPT_RAMBANK0_MASK | NEON_COPT_RAMBANK1_MASK)) | kb | banks;
}
inline bool NeonConfBkWinWithoutBank1(int conf)
{
    return (conf & NEON_COPT_BKWIN) && !(conf & NEON_COPT_RAMBANK1_MASK);
}

//////////////////////////////////////////////////////////////////////


// TranslateAddress result code
#define ADDRTYPE_RAM     0  // RAM
#define ADDRTYPE_RAM2    1  // RAM with masking 2bit/pixel on write
#define ADDRTYPE_RAM4    2  // RAM with masking 4bit/pixel on write
#define ADDRTYPE_ROM     4  // ROM 
#define ADDRTYPE_IO     16  // I/O port
#define ADDRTYPE_EMUL   32  // I/O port emulation, USER mode only
#define ADDRTYPE_NULL   64  // RAM but no physical RAM here
#define ADDRTYPE_DENY  128  // Access denied

//floppy debug
#define FLOPPY_FSM_WAITFORLSB   0
#define FLOPPY_FSM_WAITFORMSB   1
#define FLOPPY_FSM_WAITFORTERM1 2
#define FLOPPY_FSM_WAITFORTERM2 3

// Trace flags
#define TRACE_NONE         0  // Turn off all tracing
#define TRACE_FLOPPY    0100  // Trace floppies
#define TRACE_CPU      01000  // Trace CPU instructions
#define TRACE_CPUINT   02000  // Trace CPU interrupts
#define TRACE_ALL    0177777  // Trace all

// Emulator image constants
#define NEONIMAGE_HEADER1 0x6E6F654E  // "Neon"
#define NEONIMAGE_HEADER2 0x214C5442  // "BTL!"
#define NEONIMAGE_VERSION 0x00010003  // 1.3: tagged PIT state, USART, RDC BK window

// PIC 8259A flags
#define PIC_MODE_ICW1      1  // Wait for ICW1 after RESET
#define PIC_MODE_ICW2      2  // Wait for ICW2 after ICW1
#define PIC_MODE_MASK    255  // Mask for mode bits, usage: (m_PICflags & PIC_MODE_MASK)
#define PIC_CMD_POLL     256  // Flag for Poll Command

// Breakpoints
#define NOBREAKPOINT 0xFFFFFFFF
#define BREAKPOINT_HALT 0x80000000


//////////////////////////////////////////////////////////////////////
// Special key codes

// Sound generator callback function type: SOUNDGENCALLBACK in SoundBoard.h (NEONBTL-NG: signed 16-bit samples)
// Serial port output callback: SERIALOUTCALLBACK in Usart8251.h (NEONBTL-NG: called at the end of the character on TxD)

// Parallel port output callback
typedef void (CALLBACK* PARALLELOUTCALLBACK)(uint8_t byte);

// Instruction execution callback -- called by CPU just before an instruction is executed,
// memory and registers are still in pre-execution state
// Input:
//   pProc      Processor executing the instruction
//   address    Address of the instruction, PC value before the fetch
//   opcode     First word of the instruction as fetched
typedef void (CALLBACK* INSTRUCTIONCALLBACK)(const CProcessor* pProc, uint16_t address, uint16_t opcode);

// Interrupt callback -- called by CPU when an interrupt or trap has been taken: the old PC/PSW
// are saved and the new PC/PSW are loaded from the vector
// Input:
//   pProc      Processor that took the interrupt;
//              pProc->GetPC() / GetPSW() are the handler address and PSW
//   oldPc      PC where the interrupt appeared: the address of the code that was interrupted
//   vector     Interrupt vector address
//   okHalt     true = the interrupted code was running in HALT mode
typedef void (CALLBACK* INTERRUPTCALLBACK)(const CProcessor* pProc, uint16_t oldPc, uint16_t vector, bool okHalt);


//////////////////////////////////////////////////////////////////////

// NEONBTL-NG: KR580VI53 (i8253) counter, rewritten by the datasheet (Intel 8254 231164-005, datasheets/8253/: "Mode Definitions"
// pp. 10-16, Fig. 21 "Gate Pin Operations Summary", "Operation Common to All Modes" p. 17; modes 0-5 of the 8254 = 8253, the
// 8254 Read-Back command does not exist in the 8253). One Tick() = one CLK pulse (rising edge: GATE sampled; falling edge:
// count loaded/decremented). See docs/ai/research/emu-ng-serial-sound.md §3.1.
struct PIT8253_chan
{
    uint8_t     control;    // Last control word, bits 5-0: RW1 RW0 M2 M1 M0 BCD
    uint8_t     mode;       // 0..5 (M2 M1 M0, "X1x" = 2/3)
    uint16_t    cr;         // Count register (CRM:CRL)
    uint16_t    ce;         // Counting element
    uint16_t    ol;         // Output latch (valid while latched)
    bool        latched;    // Counter Latch Command given, OL holds the count until read
    bool        writeMsb;   // RW=3: next write is the MSB
    bool        readMsb;    // RW=3: next read is the MSB
    bool        loadPending;// count written: CR -> CE on the next CLK pulse (modes 0, 2, 3, 4)
    bool        armed;      // a full count is in CR (modes 1, 5 wait for a trigger; 2, 3 reload from it)
    bool        counting;   // CE loaded, the counter runs
    bool        disabled;   // mode 0: the first byte of a 2-byte count written -- counting disabled
    bool        oddExtra;   // mode 3, odd count: one more CLK pulse before OUT goes low
    bool        strobeDone; // modes 4, 5: the strobe of this count is given
    bool        gate;       // GATE input level
    bool        trig;       // GATE rising edge flip-flop (sampled and reset on the next CLK)
    bool        output;     // OUT level: false = low, true = high
public:
    PIT8253_chan();
};

class PIT8253
{
    friend class CMotherboard;
    PIT8253_chan    m_chan[3];
public:
    PIT8253();
    void        Write(uint8_t address, uint8_t byte);
    uint8_t     Read(uint8_t address);
    void        SetGate(uint8_t chan, bool gate);
    void        Tick() { Tick(0); Tick(1); Tick(2); }
    bool        GetOutput(uint8_t chan) const;
    void        SaveState(uint8_t* p) const;   // 30 bytes (10 per channel)
    void        LoadState(const uint8_t* p);
private:
    void        Tick(uint8_t channel);
    void        CountWritten(PIT8253_chan& chan);
};

inline void PIT8253::SetGate(uint8_t chan, bool gate)
{
    if (chan >= 3) return;
    PIT8253_chan& c = m_chan[chan];
    if (gate && !c.gate)
        c.trig = true;  // trigger = rising edge of GATE (modes 1, 2, 3, 5)
    else if (!gate && c.gate && (c.mode == 2 || c.mode == 3))
        c.output = true;  // modes 2, 3: GATE low sets OUT high immediately (Fig. 21)
    c.gate = gate;
}
inline bool PIT8253::GetOutput(uint8_t chan) const
{
    if (chan >= 3) return false;
    return m_chan[chan].output;
}


//////////////////////////////////////////////////////////////////////

// Soyuz-Neon computer
class CMotherboard
{
public:  // Construct / destruct
    CMotherboard();
    ~CMotherboard();
private:  // Devices
    uint16_t    m_Configuration;  // See NEON_COPT_Xxx flag constants
    CProcessor* m_pCPU;  // CPU device
    CFloppyController* m_pFloppyCtl;  // FDD control
    CHardDrive* m_pHardDrive;  // HDD control
public:  // Getting devices
    CProcessor* GetCPU() { return m_pCPU; }
    void        DebugSetMmuRegs(const uint16_t* hr, const uint16_t* ur) { for (int i = 0; i < 8; i++) { m_HR[i] = hr[i]; m_UR[i] = ur[i]; } }  // for test harnesses
    bool        IsBkWindow() const { return m_okBkWin; }
private:
    bool        m_okBkWin;  // RDC modification: extended emulated register window
private:  // Memory
    uint8_t*    m_pROM;  // ROM, 16 KB
    uint8_t*    m_pRAM;  // RAM, 4 MB
    uint16_t    m_HR[8];
    uint16_t    m_UR[8];
    uint32_t    m_nRamSizeBytes;  // Actual RAM size
    uint8_t*    m_pHDbuff;  // HD buffers, 2K
public:  // Memory access
    uint16_t    GetRAMWord(uint32_t offset) const;
    uint8_t     GetRAMByte(uint32_t offset) const;
    void        SetRAMWord(uint32_t offset, uint16_t word) { *((uint16_t*)(m_pRAM + offset)) = word; }
    void        SetRAMWord2(uint32_t offset, uint16_t word);
    void        SetRAMWord4(uint32_t offset, uint16_t word);
    void        SetRAMByte(uint32_t offset, uint8_t byte) { m_pRAM[offset] = byte; }
    void        SetRAMByte2(uint32_t offset, uint8_t byte);
    void        SetRAMByte4(uint32_t offset, uint8_t byte);
    uint16_t    GetROMWord(uint16_t offset) const;
    uint8_t     GetROMByte(uint16_t offset) const;
    uint32_t    GetRamSizeBytes() const { return m_nRamSizeBytes; }
public:  // Debug
    void        DebugTicks();  // One Debug CPU tick -- use for debug step or debug breakpoint
    void        SetCPUBreakpoints(const uint32_t* bps) { m_CPUbps = bps; } // Set CPU breakpoint list
    uint32_t    GetTrace() const { return m_dwTrace; }
    void        SetTrace(uint32_t dwTrace);
    // Assign callback for CPU instruction execution, nullptr to remove
    void        SetInstructionCallback(INSTRUCTIONCALLBACK callback);
    // Assign callback for CPU interrupts, nullptr to remove
    void        SetInterruptCallback(INTERRUPTCALLBACK callback);
public:  // System control
    void        SetConfiguration(uint16_t conf);
    uint16_t    GetConfiguration() const { return m_Configuration; }
    void        SetTimer50or64(bool value) { m_timer50or64 = value; }
    int         GetSoundChanges() const { return m_sound.GetChanges(); }  ///< Sound output value changes since the beginning of the frame
    void        SetIdeFloat(bool value) { m_ideFloat = value; }  // original board without the IDE mod: reads 177777 (worst case)
    void        LoadROM(const uint8_t* pBuffer);  // Load 16 KB ROM image from the buffer
    void        Reset();  // Reset computer
    void        Tick50();           // Tick 50 Hz
    void        TimerTick();        // Timer Tick
    void        ResetDevices();     // INIT signal
    bool        SystemFrame();  // Do one frame -- use for normal run
    void        UpdateKeyboardMatrix(const uint8_t matrix[8]);
    void        MouseMove(short dx, short dy, bool btnLeft, bool btnRight);
    uint16_t    GetPrinterOutPort() const { return m_PPIBwr; }
public:  // Floppy
    bool        AttachFloppyImage(int slot, LPCTSTR sFileName);
    void        DetachFloppyImage(int slot);
    bool        IsFloppyImageAttached(int slot) const;
    bool        IsFloppyReadOnly(int slot) const;
    // Check if the floppy drive engine rotates the disks.
    bool        IsFloppyEngineOn() const;
    // Fill the current HD buffer, to call from floppy controller only
    bool        FillHDBuffer(const uint8_t* data);
    const uint8_t* GetHDBuffer();
public:  // IDE HDD
    // Attach hard drive image
    bool        AttachHardImage(LPCTSTR sFileName);
    // Detach hard drive image
    void        DetachHardImage();
    // Check if the hard drive attached
    bool        IsHardImageAttached() const;
    // Check if the attached hard drive image is read-only
    bool        IsHardImageReadOnly() const;
    uint16_t    GetHardPortWord(uint16_t port);  // To use from CMotherboard only
    void        SetHardPortWord(uint16_t port, uint16_t data);  // To use from CMotherboard only
public:  // Callbacks
    void        SetSoundGenCallback(SOUNDGENCALLBACK callback);
    void        SetSerialOutCallback(SERIALOUTCALLBACK outcallback);
    void        SetParallelOutCallback(PARALLELOUTCALLBACK outcallback);
public:  // NEONBTL-NG: serial port host side (TCP console, bench), sound output mode
    void        SerialHostPush(const uint8_t* data, size_t len) { m_usart.HostPush(data, len); }
    size_t      SerialHostQueued() const { return m_usart.HostQueued(); }
    void        SetSerialPacing(bool on) { m_usart.SetHostPacing(on); }
    const CUsart8251& GetUsart() const { return m_usart; }
    void        SetSoundMode(int mode) { m_sound.SetMode(mode); }
    // NEONBTL-NG ARGON: slot card XS4/XS5 (both machines); without it the window 1615XX behaves as before
    void        EnableCardT16(bool on);
    CCardT16*   GetCardT16() { return m_pCard; }
    void        SetSoundTimersMuted(bool on) { m_sound.SetTimersMuted(on); }
    int         GetSoundMode() const { return m_sound.GetMode(); }
public:  // Memory
    // Read command for execution
    uint16_t GetWordExec(uint16_t address, bool okHaltMode) { return GetWord(address, okHaltMode, true); }
    // Read word from memory
    uint16_t GetWord(uint16_t address, bool okHaltMode) { return GetWord(address, okHaltMode, false); }
    // Read word
    uint16_t GetWord(uint16_t address, bool okHaltMode, bool okExec);
    // Write word
    void SetWord(uint16_t address, bool okHaltMode, uint16_t word, bool isRMW = false);
    // Read byte
    uint8_t GetByte(uint16_t address, bool okHaltMode);
    // Write byte
    void SetByte(uint16_t address, bool okHaltMode, uint8_t byte, bool isRMW = false);
    // Read word from memory for video renderer and debugger
    uint8_t GetRAMByteView(uint32_t offset) const;
    uint16_t GetRAMWordView(uint32_t offset) const;
    uint16_t GetWordView(uint16_t address, bool okHaltMode, bool okExec, int* pAddrType) const;
    uint32_t GetRAMFullAddress(uint16_t address, bool okHaltMode) const;
    // Read word from port for debugger
    uint16_t GetPortView(uint16_t address) const;
    // Read SEL register
    static uint16_t GetSelRegister() { return 0; }
    // Determine memory type for the given address - see ADDRTYPE_Xxx constants
    //   okHaltMode - processor mode (USER/HALT)
    //   okExec - true: read instruction for execution; false: read memory
    //   pOffset - result - offset in memory plane
    int TranslateAddress(uint16_t address, bool okHaltMode, bool okExec, uint32_t* pOffset) const;
    int TranslateAddressOrig(uint16_t address, bool okHaltMode, uint32_t* pOffset) const;
private:  // Access to I/O ports
    uint16_t    GetPortWord(uint16_t address);
    void        SetPortWord(uint16_t address, uint16_t word);
    uint8_t     GetPortByte(uint16_t address);
    void        SetPortByte(uint16_t address, uint8_t byte);
public:  // Saving/loading emulator status
    void        SaveToImage(uint8_t* pImage);
    uint32_t    GetImageRamBytes() const { return NEON_RAM_MAX_BYTES; }
    static uint32_t ImageRamBytesForConf(uint16_t) { return NEON_RAM_MAX_BYTES; }
    void        LoadFromImage(const uint8_t* pImage);
private:  // Ports/devices: implementation
    uint16_t    m_PICflags;         // PIC 8259A flags, see PIC_Xxx constants
    uint8_t     m_PICRR;            // PIC interrupt request register
    uint8_t     m_PICMR;            // PIC mask register
    uint8_t     m_PPIAwr, m_PPIArd;
    uint8_t     m_PPIBwr, m_PPIBrd; // 161032 printer data (W) / flags (R)
    uint16_t    m_PPIC;             // 161034
    uint16_t    m_hdsdh;            // 161054 HD.SDH
    uint8_t     m_hdscnt;
    uint8_t     m_hdsnum;           // HDD sector number
    uint16_t    m_hdcnum;           // HDD cylinder number
    bool        m_hdint;            // HDD interrupt flag
    bool        m_ideFloat = false; // no IDE image: the window 161120-161136 reads 177777 instead of 0
    uint8_t     m_nHDbuff;          // Index of the current FD/HD buffer, 0..3
    uint16_t    m_nHDbuffpos;       // Current position in the current FD/HD buffer, 0..511
    bool        m_HDbuffdir;        // FD/HD buffer current direction: false = read, true = write
    uint8_t     m_keymatrix[8];     // Keyboard matrix
    uint16_t    m_keypos;           // Keyboard reading position 0..7
    bool        m_keyint;           // Keyboard interrupt flag
    // NEONBTL-NG T24: MSX mouse by the edges of MSTB (PA7), as the driver MSCX.MAC and the T07 adapter
    // (docs/ai/research/t07-ps2-mouse.md): rising edge -> high nibble, falling -> low nibble, X then Y
    int16_t     m_mousedx, m_mousedy;   // accumulated raw deltas (-dx, -dy of the host), -1024..1023
    uint8_t     m_mousest;              // bit 0: last MSTB level; bit 1: phase Y
    int8_t      m_mouselx, m_mousely;   // values being sent (latched at the first edge after a pause)
    uint16_t    m_mouseidle;            // us since the last MSTB edge (saturating)
    PIT8253     m_snd, m_snl;       // D16 (161010-161016, "volume") and D24 (161020-161026, "frequency"), CLK = 2 MHz
    CUsart8251  m_usart;            // NEONBTL-NG: D17 KR580VV51A (161060 data, 161062 control/status)
    uint32_t    m_usartRxSeen, m_usartTxSeen;  // NEONBTL-NG: rising edges of RxRDY/TxRDY already taken by the PIC
    bool        m_usartIrqRx, m_usartIrqTx;    // NEONBTL-NG: edge-triggered requests IR2/IR3 not yet acknowledged
    CCardT16*   m_pCard;                       // NEONBTL-NG ARGON: slot card or nullptr
    bool        m_cardIrqPrev, m_cardIrq;      // INT7-SLOT: last level, edge-triggered request not yet acknowledged
    CSoundBoard    m_sound;            // NEONBTL-NG: OUT0-2 of D24 -> speaker / stereo output
    uint8_t     m_rtcalarmsec, m_rtcalarmmin, m_rtcalarmhour;
    uint8_t     m_rtcmemory[50];
    uint16_t    m_rtcticks;         // Counter for 64 Hz RTC ticks
    bool        m_timer50or64;      // Timer frequency: false = 64 Hz RTC, true = 50 Hz
    int         m_SoundChanges;     // Sound output value changes since the beginning of the frame
    uint16_t    m_SoundPrevValue;   // Previous mixed sound output value
private:
    void        ProcessPICWrite(bool a, uint8_t byte);
    uint8_t     ProcessPICRead(bool a);
    void        SetPICInterrupt(int signal, bool set = true);  // Set/reset PIC interrupt signal 0..7
    void        UpdateInterrupts();
    uint8_t     ProcessRtcRead(uint16_t address) const;
    void        ProcessRtcWrite(uint16_t address, uint8_t byte);
    void        ProcessTimerWrite(uint16_t address, uint8_t byte);
    uint8_t     ProcessTimerRead(uint16_t address);
    void        ProcessKeyboardWrite(uint8_t byte);
    void        ProcessMouseWrite(uint8_t byte);
private:
    const uint32_t* m_CPUbps;  // CPU breakpoint list, ends with NOBREAKPOINT value
    uint32_t    m_dwTrace;  // Trace flags
private:
    SOUNDGENCALLBACK m_SoundGenCallback;
    PARALLELOUTCALLBACK m_ParallelOutCallback;
};


//////////////////////////////////////////////////////////////////////
