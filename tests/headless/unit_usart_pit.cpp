// Модульная проверка моделей КР580ВВ51А (emubase/Usart8251.cpp) и КР580ВИ53 (emubase/pit8253.cpp) форка NeonBTL-NG по даташитам:
//   Intel M8251A (datasheets/8251/Intel_8251A_REI_MR8251A_LCSC.pdf), Intel 8254 231164-005 (datasheets/8253/).
// Собирается и запускается из tests/emu_ng/serial.sh и sound.sh (cl, x64). Вывод: "PASS/FAIL <проверка>", итог "UNIT pass=N fail=M".
#include "stdafx.h"
#include "Board.h"
#include <string>
#include <vector>

static int g_pass = 0, g_fail = 0;
static void Check(bool ok, const char* what)
{
    printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
    if (ok) g_pass++; else g_fail++;
}

// ядру при линковке нужны DebugLog* (как в main.cpp стенда)
void DebugLogFormat(LPCTSTR, ...) {}
void DebugLog(LPCTSTR) {}
void DebugPrint(LPCTSTR) {}
void DebugPrintFormat(LPCTSTR, ...) {}

static std::string g_out;
static void CALLBACK OutCb(uint8_t b) { g_out.push_back((char)b); }

static void Clocks(CUsart8251& u, int n) { for (int i = 0; i < n; i++) u.Clock(); }

static void TestUsart()
{
    CUsart8251 u;
    u.SetOutCallback(OutCb);
    // 1. init sequence of the BIOS (P16INI dxtbl: 0, 0, 0, 100, 316, 5) from the power-up state (expects a mode)
    for (uint8_t b : { 0, 0, 0, 0100 }) u.WriteControl(b);
    u.WriteControl(0316);  // 2 stop, no parity, 8 bits, x16
    u.WriteControl(05);    // TxEN | RxE
    Check(u.IsAsyncReady() && u.GetCharClocks() == 16 * (1 + 8) + 32, "8251: BIOS init 0,0,0,100,316,5 -> async 8N2 x16, 176 TxC periods per character");
    Check(u.ReadStatus() == 0x85, "8251: status after init = 205 (DSR, TxEMPTY, TxRDY)");
    // the same sequence from the command state (chip programmed before: RESET pin not connected on the board)
    for (uint8_t b : { 0, 0, 0, 0100, 0316, 05 }) u.WriteControl(b);
    Check(u.IsAsyncReady() && u.GetCommand() == 05 && u.GetMode() == 0316, "8251: the same sequence from the command state (0,0,0 = commands, 100 = internal reset)");
    // 2. transmitter: double buffering, TxRDY/TxEMPTY
    g_out.clear();
    u.WriteData('A');
    Check((u.ReadStatus() & 0x05) == 0x01, "8251: after 1st byte: TxRDY = 1 (moved to the shift register), TxEMPTY = 0");
    u.WriteData('B');
    Check((u.ReadStatus() & 0x01) == 0 && !u.GetTxRdyPin(), "8251: after 2nd byte: TxRDY status = 0, TxRDY pin = 0");
    Clocks(u, 175);
    Check(g_out.empty(), "8251: nothing on the line before 176 TxC periods");
    Clocks(u, 1);
    Check(g_out == "A" && (u.ReadStatus() & 0x01), "8251: 'A' sent after 176 periods; 'B' moved, TxRDY = 1");
    Clocks(u, 176);
    Check(g_out == "AB" && (u.ReadStatus() & 0x04), "8251: 'B' sent; TxEMPTY = 1");
    // 3. TxEN off: no transmission, TxEMPTY stays high, TxRDY pin low
    u.WriteControl(04);  // RxE only
    u.WriteData('C');
    Clocks(u, 400);
    Check(g_out == "AB" && (u.ReadStatus() & 0x04) && !u.GetTxRdyPin(), "8251: TxEN = 0: byte not sent, TxEMPTY stays 1, TxRDY pin 0 (datasheet p. 7-4)");
    u.WriteControl(05);
    Clocks(u, 176);
    Check(g_out == "ABC", "8251: TxEN = 1: the pending byte goes out");
    // 4. receiver with pacing (default): next byte only after the previous one was read
    u.HostPush((const uint8_t*)"XY", 2);
    Clocks(u, 176);
    Check((u.ReadStatus() & 0x02) && u.GetRxRdyPin(), "8251: RxRDY after one character time");
    Clocks(u, 500);
    Check(u.ReadData() == 'X' && !(u.ReadStatus() & 0x02), "8251: read 'X' clears RxRDY; pacing: 'Y' not overrun");
    Clocks(u, 177);
    Check(u.ReadData() == 'Y' && !(u.ReadStatus() & 0x10), "8251: then 'Y', no OE");
    // 5. strict line rate: overrun
    u.SetHostPacing(false);
    u.HostPush((const uint8_t*)"123", 3);
    Clocks(u, 3 * 176);
    uint8_t st = u.ReadStatus();
    Check((st & 0x10) && u.ReadData() == '3' && u.GetOverruns() == 2, "8251: 3 bytes not read: OE = 1, last byte '3' kept, 2 lost (p. 7-8)");
    u.WriteControl(0x15);  // ER + TxEN + RxE
    Check(!(u.ReadStatus() & 0x10), "8251: command ER resets OE");
    u.SetHostPacing(true);
    // 6. RxE = 0: RxRDY held reset, characters lost
    u.WriteControl(01);
    u.HostPush((const uint8_t*)"Z", 1);
    Clocks(u, 200);
    Check(!(u.ReadStatus() & 0x02) && !u.GetRxRdyPin() && u.HostQueued() == 0, "8251: RxE = 0: RxRDY 0, the character on the line is lost (p. 7-5)");
    // 7. 7 data bits, x16, 1 stop: unused bit reads 0; character time 16*(1+7+1)
    u.WriteControl(0100);
    u.WriteControl(0x4A);
    u.WriteControl(05);
    Check(u.GetCharClocks() == 144, "8251: mode 7N1 x16 -> 144 periods");
    u.HostPush((const uint8_t*)"\xC1", 1);
    Clocks(u, 144);
    Check(u.ReadData() == 0x41, "8251: 7-bit character: the unused high bit reads 0 (p. 7-7)");
    // 8. x64, 1.5 stop bits, parity: 64*(1+8+1) + 96
    u.WriteControl(0100);
    u.WriteControl(0x9F);  // S = 10 (1.5), PEN = 1, 8 bits, x64
    Check(u.GetCharClocks() == 64 * 10 + 96, "8251: mode 8E1.5 x64 -> 736 periods");
    // 9. sync mode accepted (2 SYNC chars), not emulated: nothing transmitted
    u.WriteControl(0100);
    u.WriteControl(0x0C);  // sync, 8 bits, double SYNC
    u.WriteControl(0x16);
    u.WriteControl(0x16);
    u.WriteControl(05);
    g_out.clear();
    u.WriteData('S');
    Clocks(u, 1000);
    Check(!u.IsAsyncReady() && u.GetCommand() == 05 && g_out.empty(), "8251: sync mode: mode + 2 SYNC + command accepted; no transmission (not emulated)");
    u.WriteControl(0100);
    Check(!u.IsAsyncReady() && u.GetCharClocks() == 0, "8251: command bit 6 (IR): internal reset, next control write = mode");
}

// --- КР580ВИ53 ---
static int RunOut(PIT8253& p, int ch, int n, std::vector<int>* trace = nullptr)
{
    int highs = 0;
    for (int i = 0; i < n; i++) { p.Tick(); bool o = p.GetOutput((uint8_t)ch); highs += o; if (trace) trace->push_back(o); }
    return highs;
}
// lengths of runs of equal levels after the first edge
static std::vector<int> Runs(const std::vector<int>& t)
{
    std::vector<int> r; size_t i = 1;
    while (i < t.size() && t[i] == t[0]) i++;
    while (i < t.size()) { size_t j = i; while (j < t.size() && t[j] == t[i]) j++; if (j < t.size()) r.push_back((int)(j - i) * (t[i] ? 1 : -1)); i = j; }
    return r;
}

static void TestPit()
{
    {   // mode 3, count 13 (the baud clock of the BIOS: 161016 <- 126, 161012 <- 13.): 7 high + 6 low, period 13
        PIT8253 p; p.Write(3, 0126); p.Write(1, 13);
        std::vector<int> t; RunOut(p, 1, 200, &t);
        std::vector<int> r = Runs(t);
        bool ok = r.size() > 6;
        for (size_t k = 1; k + 1 < r.size(); k++) ok = ok && (r[k] == 7 || r[k] == -6);
        Check(ok, "ВИ53 mode 3, N = 13 (odd): OUT high (N+1)/2 = 7, low (N-1)/2 = 6 CLK (8254 p. 13)");
    }
    {   // mode 3, even 10: 5/5
        PIT8253 p; p.Write(3, 0066); p.Write(0, 10); p.Write(0, 0);
        std::vector<int> t; RunOut(p, 0, 100, &t);
        std::vector<int> r = Runs(t); bool ok = r.size() > 4;
        for (size_t k = 1; k + 1 < r.size(); k++) ok = ok && (r[k] == 5 || r[k] == -5);
        Check(ok, "ВИ53 mode 3, N = 10: 5 high / 5 low");
    }
    {   // mode 3, count 0 = 65536
        PIT8253 p; p.Write(3, 0066); p.Write(0, 0); p.Write(0, 0);
        std::vector<int> t; RunOut(p, 0, 3 * 65536, &t);
        std::vector<int> r = Runs(t);
        Check(r.size() >= 3 && (r[1] == 32768 || r[1] == -32768) && (r[2] == 32768 || r[2] == -32768), "ВИ53 mode 3, count 0 = 65536: half-periods 32768 (8254 Fig. 22)");
    }
    {   // mode 2, N = 5: OUT low for one CLK every 5
        PIT8253 p; p.Write(3, 0064); p.Write(0, 5); p.Write(0, 0);
        std::vector<int> t; RunOut(p, 0, 60, &t);
        std::vector<int> r = Runs(t); bool ok = r.size() > 6;
        for (size_t k = 1; k + 1 < r.size(); k++) ok = ok && (r[k] == 4 || r[k] == -1);
        Check(ok, "ВИ53 mode 2, N = 5: period 5, OUT low 1 CLK (8254 p. 10)");
    }
    {   // mode 2 count 0 (= 65536), BIOS vhlt timer: control 264 on D16 ch2, counter frozen until the count is written
        PIT8253 p; p.Write(3, 0264); p.Write(2, 0); p.Write(2, 0);
        RunOut(p, 2, 1001);  // load + 1000 decrements
        p.Write(3, 0264);    // control word again: counting stops, CE kept (P16HLT.MAC vhlt reads it)
        uint8_t lo = p.Read(2), hi = p.Read(2);
        uint16_t v = (uint16_t)(lo | (hi << 8));
        RunOut(p, 2, 50);
        uint8_t lo2 = p.Read(2), hi2 = p.Read(2);
        Check(v == (uint16_t)(65536 - 1000) && (uint16_t)(lo2 | (hi2 << 8)) == v,
              "ВИ53 mode 2, count 0: after 1000 CLK CE = 65536-1000; a new control word stops counting until a count is written (8254 p. 17)");
    }
    {   // mode 0: OUT high N+1 CLK after the count; GATE=0 pauses
        PIT8253 p; p.Write(3, 0020); p.Write(0, 10);
        std::vector<int> t; RunOut(p, 0, 20, &t);
        int first = -1; for (int i = 0; i < 20; i++) if (t[i]) { first = i + 1; break; }
        Check(first == 11, "ВИ53 mode 0, N = 10: OUT goes high on the 11th CLK (N+1, 8254 p. 10)");
    }
    {   // mode 1: one-shot N after a GATE rising edge, retriggerable
        PIT8253 p; p.Write(3, 0022); p.Write(0, 4);
        p.SetGate(0, false); RunOut(p, 0, 3); p.SetGate(0, true);
        std::vector<int> t; RunOut(p, 0, 10, &t);
        int lows = 0; for (int x : t) lows += !x;
        Check(lows == 4 && !t[0] && t[9], "ВИ53 mode 1, N = 4: OUT low 4 CLK after a trigger (8254 p. 10)");
    }
    {   // mode 3: GATE low forces OUT high immediately, rising edge reloads
        PIT8253 p; p.Write(3, 0026); p.Write(0, 8);
        RunOut(p, 0, 6);  // now low
        bool wasLow = !p.GetOutput(0);
        p.SetGate(0, false);
        bool high = p.GetOutput(0);
        RunOut(p, 0, 20);
        bool stillHigh = p.GetOutput(0);
        p.SetGate(0, true);
        std::vector<int> t; RunOut(p, 0, 9, &t);
        Check(wasLow && high && stillHigh && t[0] && t[3] && !t[4], "ВИ53 mode 3: GATE low -> OUT high at once, counting stops; GATE rising -> reload (Fig. 21)");
    }
    {   // mode 4: strobe one CLK, N+1 after the count
        PIT8253 p; p.Write(3, 0030); p.Write(0, 3);
        std::vector<int> t; RunOut(p, 0, 10, &t);
        Check(t[0] && t[2] && !t[3] && t[4] && t[9], "ВИ53 mode 4, N = 3: OUT low for one CLK, the 4th (8254 p. 15)");
    }
    {   // mode 5: strobe after trigger
        PIT8253 p; p.Write(3, 0032); p.Write(0, 2);
        p.SetGate(0, false); RunOut(p, 0, 5);
        std::vector<int> t0; RunOut(p, 0, 5, &t0);
        p.SetGate(0, true);
        std::vector<int> t; RunOut(p, 0, 6, &t);
        Check(t0[0] && t0[4] && t[0] && t[1] && !t[2] && t[3], "ВИ53 mode 5, N = 2: no strobe without a trigger; OUT low one CLK, N+1 after it (8254 p. 16)");
    }
    {   // latch command + LSB/MSB read
        PIT8253 p; p.Write(3, 0064); p.Write(0, 0x34); p.Write(0, 0x12);
        RunOut(p, 0, 3);  // load + 2
        p.Write(3, 0000); // latch counter 0
        RunOut(p, 0, 5);
        uint8_t lo = p.Read(0); RunOut(p, 0, 1); uint8_t hi = p.Read(0);
        uint8_t lo2 = p.Read(0), hi2 = p.Read(0);
        Check(lo == 0x32 && hi == 0x12 && lo2 == (uint8_t)(0x1234 - 2 - 6) && hi2 == 0x12, "ВИ53 Counter Latch Command: OL holds the count until read, then follows CE (8254 p. 7-8)");
    }
    {   // BCD mode 2, count 0 = 10000
        PIT8253 p; p.Write(3, 0065); p.Write(0, 0); p.Write(0, 0);
        std::vector<int> t; RunOut(p, 0, 30001, &t);
        std::vector<int> r = Runs(t);
        Check(r.size() >= 2 && r[1] == 9999, "ВИ53 BCD, mode 2, count 0 = 10^4: period 10000");
    }
    {   // RW = 3, mode 0: the first byte stops counting and sets OUT low
        PIT8253 p; p.Write(3, 0060); p.Write(0, 3); p.Write(0, 0);
        RunOut(p, 0, 10);
        bool hi = p.GetOutput(0);
        p.Write(0, 5);
        bool lowAtOnce = !p.GetOutput(0);
        RunOut(p, 0, 10);
        bool stillLow = !p.GetOutput(0);
        p.Write(0, 0);
        std::vector<int> t; RunOut(p, 0, 7, &t);
        Check(hi && lowAtOnce && stillLow && !t[4] && t[5], "ВИ53 mode 0: first byte of a 2-byte count disables counting, OUT low at once (8254 p. 10)");
    }
}

static void TestPitState()
{
    for (int mode = 0; mode < 6; ++mode)
    {
        PIT8253 a;
        a.Write(3, (uint8_t)(0x30 | (mode << 1)));
        a.Write(0, 7); a.Write(0, 0);
        a.SetGate(0, false); a.Tick(); a.SetGate(0, true);
        for (int i = 0; i < 5; ++i) a.Tick();
        a.Write(3, 0); // Keep a partially read latch across the snapshot.
        a.Read(0);
        uint8_t saved[30], restored[30];
        a.SaveState(saved);
        PIT8253 b; b.LoadState(saved); b.SaveState(restored);
        bool same = memcmp(saved, restored, 30) == 0;
        for (int i = 0; i < 100; ++i)
        {
            a.Tick(); b.Tick();
            same = same && a.GetOutput(0) == b.GetOutput(0) && a.Read(0) == b.Read(0);
        }
        Check(same, "ВИ53: сохранение/загрузка сохраняет фазу, защелку и дальнейшие 100 тактов");
    }
    uint8_t legacy[30] = {};
    legacy[0] = 0x34; legacy[1] = 2; legacy[2] = 3; legacy[4] = 7; legacy[8] = 0x33;
    PIT8253 p; p.LoadState(legacy);
    uint8_t converted[30]; p.SaveState(converted);
    Check(converted[1] == 7 && converted[3] == 3 && converted[9] == 0xa3 && p.GetOutput(0),
          "ВИ53: импорт 10-байтного состояния upstream v1.2");
}

int main()
{
    TestUsart();
    TestPit();
    TestPitState();
    printf("UNIT pass=%d fail=%d\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
