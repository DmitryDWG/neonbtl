// Проверки переноса классической платы: сброс без IDE, окно БК и снимок состояния. LGPL v3.
#include "stdafx.h"
#include "Emubase.h"
#include <vector>

uint64_t g_HlTicks = 0;
bool HlTickHook(CProcessor*) { return false; }
void HlIoHook(CMotherboard*, int, uint16_t, uint16_t, bool) {}
void TraceInstruction(const CProcessor*, const CMotherboard*, uint16_t) {}
void DebugLogFormat(LPCTSTR, ...) {}
void DebugLog(LPCTSTR) {}
void DebugPrint(LPCTSTR) {}
void DebugPrintFormat(LPCTSTR, ...) {}
const TCHAR* REGISTER_NAME[] = { "R0", "R1", "R2", "R3", "R4", "R5", "SP", "PC" };
void PrintBinaryValue(TCHAR* out, WORD value)
{
    for (int i = 0; i < 16; ++i) out[15 - i] = (value & (1 << i)) ? '1' : '0';
    out[16] = 0;
}

static int failures = 0;
static void Check(bool value, const char* name)
{
    printf("%s %s\n", value ? "PASS" : "FAIL", name);
    if (!value) ++failures;
}

int main()
{
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    CProcessor::Init();
    {
        CMotherboard board;
        board.Reset(); // A disconnected IDE drive must never be dereferenced.
        uint32_t offset = 0;
        board.SetConfiguration((uint16_t)NeonConfSetRam(0, 4096));
        Check(board.TranslateAddress(0177716, false, false, &offset) == ADDRTYPE_DENY,
              "classic USER 177716 denied without BK window");
        board.SetConfiguration((uint16_t)NeonConfSetRam(NEON_COPT_BKWIN, 4096));
        Check(board.TranslateAddress(0177716, false, false, &offset) == ADDRTYPE_EMUL &&
              offset == 2u * 1024u * 1024u + 07716, "BK register maps to bank 1");
        board.SetRAMWord(07716, 012345);
        board.SetWord(0177716, false, 065432);
        Check(board.GetRAMWord(offset) == 065432 && board.GetRAMWord(07716) == 012345,
              "BK word write preserves the original low register area");
        board.SetByte(0177717, false, 0123);
        Check(board.GetByte(0177717, false) == 0123, "BK odd byte access");
        Check(board.TranslateAddress(0177716, true, false, &offset) == ADDRTYPE_RAM && offset == 07716,
              "HALT translation unchanged by BK option");
        board.SetRAMWord(040000, 012345);
        std::vector<uint8_t> state(20480 + NEON_RAM_MAX_BYTES);
        board.SaveToImage(state.data());
        CMotherboard restored;
        restored.LoadFromImage(state.data());
        Check(restored.IsBkWindow() && restored.GetRAMWord(040000) == 012345 &&
              restored.GetByte(0177717, false) == 0123, "snapshot restores RAM and BK configuration");
        restored.Reset();
    }
    CProcessor::Done();
    printf("BOARD failures=%d\n", failures);
    return failures ? 1 : 0;
}
