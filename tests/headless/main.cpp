// Безголовый стенд классического NeonBTL: клавиатура, дампы, звук, Argon и MP4.
// Производный от стенда проекта «Неон NG», LGPL v3; устройств NG здесь нет.

#include "stdafx.h"
#include "Emubase.h"
#include <string>
#include <vector>
#include <map>
#include <algorithm>
#include <cstdarg>
#include <cstring>
#include <cctype>
#include <ctime>

#include "keytable.inc"
#include "KeyboardRus.h"   // раскладка РУС (как в GUI ScreenView.cpp)
#include "SerialTcp.h"
#include "CardT16Net.h"
#include "VideoRecorder.h"

// ---------------------------------------------------------------------------------------------
// Снимок экрана: отрисовщик GUI (Emulator.cpp форка), извлечённый build.sh в screen_render.inc

CMotherboard* g_pBoard = nullptr;
typedef void (CALLBACK* SCREEN_LINE_CALLBACK)(uint32_t* pImageBits, const uint32_t* pLineBits, int line);
#include "screen_render.inc"

static void CALLBACK ShotLine(uint32_t* pImageBits, const uint32_t* pLineBits, int line)
{
    memcpy(pImageBits + (size_t)line * NEON_SCREEN_WIDTH, pLineBits, NEON_SCREEN_WIDTH * sizeof(uint32_t));
}

// BMP 24 бит, 832 x 600 (каждая из 300 строк повторена дважды, как режим 832x600 GUI)
static bool SaveScreenshot(const char* path)
{
    std::vector<uint32_t> img((size_t)NEON_SCREEN_WIDTH * NEON_SCREEN_HEIGHT, 0);
    Emulator_PrepareScreenLines(img.data(), ShotLine);
    const int W = NEON_SCREEN_WIDTH, H = NEON_SCREEN_HEIGHT * 2;
    const int rowBytes = W * 3;
    FILE* f = fopen(path, "wb");
    if (!f) return false;
    uint8_t hdr[54] = { 'B', 'M' };
    uint32_t fsize = 54 + rowBytes * H;
    auto put32 = [&](int o, uint32_t v) { hdr[o] = (uint8_t)v; hdr[o + 1] = (uint8_t)(v >> 8); hdr[o + 2] = (uint8_t)(v >> 16); hdr[o + 3] = (uint8_t)(v >> 24); };
    put32(2, fsize); put32(10, 54); put32(14, 40); put32(18, W); put32(22, H);
    hdr[26] = 1; hdr[28] = 24; put32(34, rowBytes * H);
    fwrite(hdr, 1, 54, f);
    std::vector<uint8_t> row(rowBytes);
    for (int y = H - 1; y >= 0; y--)
    {
        const uint32_t* src = img.data() + (size_t)(y / 2) * W;
        for (int x = 0; x < W; x++)
        {
            // Пиксель отрисовщика -- слово 32-разрядного DIB GUI (ScreenView.cpp: BI_RGB, 32 бит; Qt-версия: QImage::Format_RGB32):
            // 0x00RRGGBB, младший байт = синий. Color16Convert пишет его макросом RGB(синий, зелёный, красный) -- первым
            // аргументом идут разряды B4 B3 B2 B1 B0 (CD09 CD08 CD02 CD01 CD00, ТО-ПВ «Цвет точки и палитра»), т.е. это НЕ
            // COLORREF 0x00BBGGRR. Строка BMP 24 бит -- байты B, G, R. (Исправлено 2026-10-12: раньше R и B были переставлены.)
            uint32_t c = src[x];
            row[x * 3 + 0] = (uint8_t)c; row[x * 3 + 1] = (uint8_t)(c >> 8); row[x * 3 + 2] = (uint8_t)(c >> 16);
        }
        fwrite(row.data(), 1, rowBytes, f);
    }
    fclose(f);
    return true;
}
struct ShotReq { uint64_t tick; std::string file; bool done; };
static std::vector<ShotReq> g_shots;

// ---------------------------------------------------------------------------------------------
// Реализации того, что в GUI-версии живёт в Common.cpp / Emulator.cpp (ядру нужно при линковке)

const TCHAR* REGISTER_NAME[] = { _T("R0"), _T("R1"), _T("R2"), _T("R3"), _T("R4"), _T("R5"), _T("SP"), _T("PC") };  // как в Common.cpp

void PrintOctalValue(TCHAR* buffer, WORD value)  // как в Common.cpp
{
    for (int p = 0; p < 6; p++) { buffer[5 - p] = _T('0') + (TCHAR)(value & 7); value >>= 3; }
    buffer[6] = 0;
}
void PrintBinaryValue(TCHAR* buffer, WORD value)  // как в Common.cpp: 16 цифр
{
    for (int b = 0; b < 16; b++) { buffer[15 - b] = (value & 1) ? _T('1') : _T('0'); value >>= 1; }
    buffer[16] = 0;
}
void AlertWarning(LPCTSTR msg) { fprintf(stderr, "WARNING: %s\n", msg); }

// ---------------------------------------------------------------------------------------------
// Глобальное состояние стенда

uint64_t g_HlTicks = 0;

static CMotherboard* g_board = nullptr;
static FILE* g_out = stdout;          // журнал обращений к портам
static FILE* g_coreLog = nullptr;     // DebugLog ядра (FDC/CPU/ПЛМ-трассы)
static uint64_t g_limit = 0;          // останов по тактам
static bool g_stop = false;
static std::string g_reason;
static uint64_t g_nextEvent = ~0ULL;

static const uint64_t TICKS_PER_MS = 8000;

static uint64_t g_traceLimit = 200000, g_traceCount = 0;
static bool g_traced[32768];          // по слову (addr>>1)
static bool g_traceAny = false;
static bool g_traceOnlyIo = false;

struct PortStat { uint64_t r = 0, w = 0, first = ~0ULL, last = 0; uint16_t lastVal = 0; uint8_t kinds = 0; };
static PortStat g_stat[4096];         // 0160000..0177776, по слову

// условия останова
struct UntilIo { uint16_t addr; int rw; uint32_t count; uint32_t seen; bool user_only; };  // rw: 1=r 2=w 3=any
static std::vector<UntilIo> g_untilIo;
static bool g_untilBoot = false;
static bool g_bootFound = false;
static uint64_t g_bootTick = 0;
static uint32_t g_bootPhys = 0;

// --pc-count: тики ЦП, когда PC текущей команды (USER) в [lo, hi] -- доля времени в цикле против прерываний/процессов ВПО
static bool g_pcCnt = false; static uint16_t g_pcLo = 0, g_pcHi = 0; static uint64_t g_pcTicks = 0;

// ring последних PC
static int g_ringN = 0;
struct RingEnt { uint64_t tick; uint16_t pc; bool halt; };
static std::vector<RingEnt> g_ring;
static size_t g_ringPos = 0;
static uint16_t g_ringLast = 0xffff; static bool g_ringLastH = false; static bool g_ringFirst = true;

// окно трассы ядра (DebugLog) в тактах
static bool g_logCpu = false, g_logFdc = false;
static uint64_t g_logFrom = 0, g_logTo = ~0ULL;
static bool g_logActive = false;

// клавиатура
struct KeyEv { uint64_t tick; uint8_t m[8]; };
static std::vector<KeyEv> g_keyEv;
static size_t g_keyIdx = 0;
// мышь (скрипт --keys: mouse/mbtn/click) -- CMotherboard::MouseMove, как ScreenView_UpdateMouse в GUI
struct MouseEv { uint64_t tick; short dx, dy; bool l, r; };
static std::vector<MouseEv> g_mouseEv;
static size_t g_mouseIdx = 0;

// образ дискеты FD0 в памяти (для сверки загрузочного блока)
static std::vector<uint8_t> g_fd0img;

// последовательный порт: модель КР580ВВ51А в ядре (emubase/Usart8251.cpp); байт приходит сюда в конце своего кадра на TxD.
// Выход: --serial-out FILE, --serial-tcp PORT (клиент на 127.0.0.1), --until-serial TEXT; вход: --serial-in SCRIPT, TCP-клиент.
static FILE* g_serialOut = nullptr;
static uint64_t g_serialBytes = 0, g_serialInBytes = 0;
static CSerialTcpServer g_serialTcp;
static bool g_serialTcpOn = false;
static std::string g_serialTail;               // хвост вывода для --until-serial
static std::string g_untilSerial;              // строка останова
static uint32_t g_untilSerialN = 1, g_untilSerialSeen = 0;
static void SerialInCheckBarrier();
static std::string g_serialAll;
static void CALLBACK SerialOutCb(uint8_t byte)
{
    g_serialBytes++;
    g_serialAll.push_back((char)byte);
    SerialInCheckBarrier();
    if (g_serialOut) fputc(byte, g_serialOut);
    if (g_serialTcpOn) g_serialTcp.Send(byte);
    if (!g_untilSerial.empty() && !g_stop)
    {
        g_serialTail.push_back((char)byte);
        if (g_serialTail.size() >= g_untilSerial.size() &&
            g_serialTail.compare(g_serialTail.size() - g_untilSerial.size(), g_untilSerial.size(), g_untilSerial) == 0)
        {
            g_serialTail.clear();
            if (++g_untilSerialSeen >= g_untilSerialN) { g_stop = true; g_reason = "until-serial: text received"; }
        }
        if (g_serialTail.size() > 4096) g_serialTail.erase(0, 2048);
    }
}
// --serial-in: байты от «терминала» в заданные моменты
//   '<ms> TEXT' -- в момент ms от старта; 'wait TEXT' -- ждать TEXT в выводе порта; '+<ms> TEXT' -- через ms после последнего wait
struct SerialInEv { uint64_t tick; std::string data; bool barrier; bool rel; uint64_t relMs; };
static std::vector<SerialInEv> g_serialIn;

// ARGON: карта в слоте (YM2149F + «виртуальный модем»), сокеты хоста
static CCardT16Net g_cardNet;
static bool g_t16 = false;
// --inject-on ADDR:N VA FILE: при N-м обращении USER к эмулируемому регистру ADDR (текущая карта памяти — того процесса, что
// обратился) записать FILE с виртуального адреса VA и поставить JMP @#VA на следующую команду (для тестов БК в окне BKEMUL)
struct InjectReq { uint16_t addr; uint32_t n, seen; uint16_t va; std::vector<uint8_t> data; bool done; };
static std::vector<InjectReq> g_inject;
// --floppy-at MS N IMG: вставить (заменить) дискету в дисковод N в момент MS модели (копия в work/, как --floppyN)
struct FloppyAt { uint64_t ms; int drive; std::string path; bool done; };
static std::vector<FloppyAt> g_floppyAt;
static size_t g_serialInIdx = 0;
// g_serialAll -- весь вывод порта (для 'wait'), просматривается с позиции g_serialWaitFrom
static size_t g_serialWaitFrom = 0;
static const uint64_t NO_TICK = ~0ULL;
// текущий элемент — 'wait' и в выводе (после предыдущего события) появился его текст: назначить время следующим '+ms'
static void SerialInCheckBarrier()
{
    if (g_serialInIdx >= g_serialIn.size() || !g_serialIn[g_serialInIdx].barrier) return;
    const std::string& w = g_serialIn[g_serialInIdx].data;
    if (g_serialAll.find(w, g_serialWaitFrom) == std::string::npos) return;
    g_serialInIdx++;
    g_serialWaitFrom = g_serialAll.size();
    for (size_t k = g_serialInIdx; k < g_serialIn.size() && !g_serialIn[k].barrier; k++)
        if (g_serialIn[k].rel) g_serialIn[k].tick = g_HlTicks + g_serialIn[k].relMs * TICKS_PER_MS;
    if (g_serialInIdx < g_serialIn.size() && !g_serialIn[g_serialInIdx].barrier && g_serialIn[g_serialInIdx].tick < g_nextEvent)
        g_nextEvent = g_serialIn[g_serialInIdx].tick;
}

// --record: видео + звук в MP4 (H.264 + AAC, Media Foundation; VideoRecorder.cpp форка) по эмулируемому времени, 50 к/с
static CVideoRecorder g_rec;
// кадр для записи: тот же отрисовщик и та же раскладка, что режим 832x600 GUI (PrepareScreenLine832x600: снизу вверх, строка дважды)
static void CALLBACK RecLine(uint32_t* pImageBits, const uint32_t* pLineBits, int line)
{
    uint32_t* p = pImageBits + (size_t)(NEON_SCREEN_HEIGHT - 1 - line) * NEON_SCREEN_WIDTH * 2;  // 300 lines -> 600 rows
    memcpy(p, pLineBits, NEON_SCREEN_WIDTH * sizeof(uint32_t));
    memcpy(p + NEON_SCREEN_WIDTH, pLineBits, NEON_SCREEN_WIDTH * sizeof(uint32_t));
}
static void RecCapture()
{
    if (!g_rec.WantFrame()) return;
    uint32_t* bits = g_rec.AcquireFrame();
    if (bits == nullptr) return;
    Emulator_PrepareScreenLines(bits, RecLine);
    g_rec.SubmitFrame();
}

// --wav: звук (CSoundBoard, 48 кГц, 16 бит, стерео)
static FILE* g_wav = nullptr;
static uint64_t g_wavFrames = 0;
static bool g_covox = false;           // --covox: + байт порта принтера 161032 (как Emulator_SoundGenCallback GUI)
static uint64_t g_covoxActive = 0;     // отсчётов, где байт Covox != 128
static void CALLBACK WavCb(unsigned short L, unsigned short R)
{
    if (g_covox)  // same formula as the GUI (Emulator.cpp): Covox byte centred at 128, << 7, added to both channels
    {
        int data = g_board->GetPrinterOutPort() & 0xff;
        if (data != 128) g_covoxActive++;
        // DC block 5 Hz (coupling capacitor of the amplifier input): the idle port byte (0 after reset) gives no offset
        static bool primed = false; static float x1 = 0.0f, y1 = 0.0f;
        float x = (float)((data - 128) << 7);
        if (!primed) { x1 = x; primed = true; }
        y1 = 0.99935f * (y1 + x - x1); x1 = x;
        int c = (int)y1;
        int l = (short)L + c, r = (short)R + c;
        L = (unsigned short)(short)(l > 32767 ? 32767 : l < -32768 ? -32768 : l);
        R = (unsigned short)(short)(r > 32767 ? 32767 : r < -32768 ? -32768 : r);
    }
    if (g_wav)
    {
        uint8_t b[4] = { (uint8_t)L, (uint8_t)(L >> 8), (uint8_t)R, (uint8_t)(R >> 8) };
        fwrite(b, 1, 4, g_wav);
        g_wavFrames++;
    }
    g_rec.AddAudio(L, R);  // --record: the same samples as the WAV (after the Covox mix)
}
static void WavHeader(FILE* f, uint64_t frames)
{
    uint32_t data = (uint32_t)(frames * 4), rate = SOUNDSAMPLERATE;
    uint8_t h[44] = { 'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ', 16, 0, 0, 0, 1, 0, 2, 0 };
    auto put32 = [&](int o, uint32_t v) { h[o] = (uint8_t)v; h[o + 1] = (uint8_t)(v >> 8); h[o + 2] = (uint8_t)(v >> 16); h[o + 3] = (uint8_t)(v >> 24); };
    put32(4, 36 + data); put32(24, rate); put32(28, rate * 4);
    h[32] = 4; h[34] = 16;
    memcpy(h + 36, "data", 4); put32(40, data);
    fseek(f, 0, SEEK_SET);
    fwrite(h, 1, 44, f);
}

// "\r \n \t \\ \xHH \ooo" -> байты
static std::string Unescape(const std::string& s)
{
    std::string r;
    for (size_t i = 0; i < s.size(); i++)
    {
        char c = s[i];
        if (c != '\\' || i + 1 >= s.size()) { r.push_back(c); continue; }
        char n = s[++i];
        if (n == 'r') r.push_back('\r');
        else if (n == 'n') r.push_back('\n');
        else if (n == 't') r.push_back('\t');
        else if (n == 'e') r.push_back('\x1b');
        else if (n == 's') r.push_back(' ');
        else if (n == 'x' && i + 2 < s.size() + 1)
        {
            unsigned v = 0; int k = 0;
            while (k < 2 && i + 1 < s.size() && isxdigit((unsigned char)s[i + 1])) { char d = s[++i]; v = v * 16 + (isdigit((unsigned char)d) ? d - '0' : (toupper((unsigned char)d) - 'A' + 10)); k++; }
            r.push_back((char)v);
        }
        else if (n >= '0' && n <= '7')
        {
            unsigned v = (unsigned)(n - '0'); int k = 1;
            while (k < 3 && i + 1 < s.size() && s[i + 1] >= '0' && s[i + 1] <= '7') { v = v * 8 + (unsigned)(s[++i] - '0'); k++; }
            r.push_back((char)v);
        }
        else r.push_back(n);
    }
    return r;
}

// ---------------------------------------------------------------------------------------------
// DebugLog ядра (вызывается из Board/Floppy/Hard/Processor)

void DebugPrint(LPCTSTR) {}
void DebugPrintFormat(LPCTSTR, ...) {}
void DebugLogClear() {}
void DebugLogCloseFile() {}
void DebugLog(LPCTSTR message)
{
    if (g_coreLog == nullptr || g_HlTicks < g_logFrom || g_HlTicks >= g_logTo) return;
    fprintf(g_coreLog, "%llu\t%s", (unsigned long long)g_HlTicks, message);
}
void DebugLogFormat(LPCTSTR fmt, ...)
{
    if (g_coreLog == nullptr || g_HlTicks < g_logFrom || g_HlTicks >= g_logTo) return;
    char buf[1024];
    va_list ap; va_start(ap, fmt);
    _vsnprintf(buf, sizeof(buf) - 1, fmt, ap);
    va_end(ap);
    buf[sizeof(buf) - 1] = 0;
    fprintf(g_coreLog, "%llu\t%s", (unsigned long long)g_HlTicks, buf);
}

// ---------------------------------------------------------------------------------------------
// Утилиты

static void die(const char* fmt, ...)
{
    va_list ap; va_start(ap, fmt);
    fprintf(stderr, "emuhl: ");
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
    va_end(ap);
    exit(1);
}

// "0x1F" = hex; "256." = десятичное; иначе восьмеричное
static bool ParseNum(const char* s, uint32_t* out)
{
    if (!s || !*s) return false;
    char* end = nullptr;
    unsigned long v;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) v = strtoul(s + 2, &end, 16);
    else
    {
        size_t n = strlen(s);
        if (s[n - 1] == '.') { std::string t(s, n - 1); v = strtoul(t.c_str(), &end, 10); if (*end) return false; *out = (uint32_t)v; return !t.empty(); }
        v = strtoul(s, &end, 8);
    }
    if (*end) return false;
    *out = (uint32_t)v;
    return true;
}
static uint32_t NumArg(const char* s, const char* what)
{
    uint32_t v;
    if (!ParseNum(s, &v)) die("bad number for %s: '%s' (octal; 0x.. hex; 123. decimal)", what, s);
    return v;
}
static uint64_t DecArg(const char* s, const char* what)
{
    char* end = nullptr;
    unsigned long long v = strtoull(s, &end, 10);
    if (!*s || *end) die("bad decimal for %s: '%s'", what, s);
    return v;
}

static const char* PortName(uint16_t a, bool emul)
{
    static char buf[16];
    if (emul) return a == 0177130 ? "HFBUF" : "(EMUL)";
    switch (a & ~1)
    {
    case 0161000: return "PICCSR";  case 0161002: return "PICMR";
    case 0161010: return "SNDC0R";  case 0161012: return "SNDC1R"; case 0161014: return "SNDC2R"; case 0161016: return "SNDCSR";
    case 0161020: return "SNLC0R";  case 0161022: return "SNLC1R"; case 0161024: return "SNLC2R"; case 0161026: return "SNLCSR";
    case 0161030: return "PPIA";    case 0161032: return "PPIB";    case 0161034: return "PPIC";    case 0161036: return "PPIP";
    case 0161040: return "HD.BUFF"; case 0161042: return "HD.ERR";  case 0161044: return "HD.SCNT"; case 0161046: return "HD.SNUM";
    case 0161050: return "HD.CNLO"; case 0161052: return "HD.CNHI"; case 0161054: return "HD.SDH";  case 0161056: return "HD.CSR";
    case 0161060: return "DLBUF";   case 0161062: return "DLCSR";   case 0161064: return "KBDCSR";  case 0161066: return "KBDBUF";
    case 0161070: return "FD.CSR";  case 0161072: return "FD.BUF";  case 0161076: return "FD.CNT";
    case 0161074: return "ROMBANK";
    case 0161114: return "IDE.ALTST"; case 0161116: return "IDE.DRVA";
    case 0161120: return "IDE.DATA"; case 0161122: return "IDE.ERR"; case 0161124: return "IDE.SCNT"; case 0161126: return "IDE.SNUM";
    case 0161130: return "IDE.CYLO"; case 0161132: return "IDE.CYHI"; case 0161134: return "IDE.HEAD"; case 0161136: return "IDE.STAT";
    }
    if (a >= 0161200 && a <= 0161216) { sprintf(buf, "HR%d", (a >> 1) & 7); return buf; }
    if (a >= 0161220 && a <= 0161236) { sprintf(buf, "UR%d", (a >> 1) & 7); return buf; }
    if (a >= 0161400 && a < 0161500) return "RTC";
    return "";
}

// "161040-161076,161120,io,fd,ide,hfbuf,emul"
static void ParseTraceSpec(const std::string& spec)
{
    size_t pos = 0;
    while (pos <= spec.size())
    {
        size_t comma = spec.find(',', pos);
        if (comma == std::string::npos) comma = spec.size();
        std::string tok = spec.substr(pos, comma - pos);
        pos = comma + 1;
        if (tok.empty()) continue;
        uint32_t lo, hi;
        if (tok == "io") { lo = 0160000; hi = 0173776; }
        else if (tok == "fdc" || tok == "fd") { lo = 0161040; hi = 0161076; }
        else if (tok == "ide") { lo = 0161100; hi = 0161136; }
        else if (tok == "mmu") { lo = 0161200; hi = 0161276; }
        else if (tok == "rtc") { lo = 0161400; hi = 0161476; }
        else if (tok == "hfbuf") { lo = hi = 0177130; }
        else if (tok == "emul") { lo = 0174000; hi = 0177676; }
        else if (tok == "all") { lo = 0160000; hi = 0177776; }
        else
        {
            size_t dash = tok.find('-');
            if (dash == std::string::npos) lo = hi = NumArg(tok.c_str(), "--trace-io");
            else { lo = NumArg(tok.substr(0, dash).c_str(), "--trace-io"); hi = NumArg(tok.substr(dash + 1).c_str(), "--trace-io"); }
        }
        if (lo > hi || hi > 0177777) die("bad --trace-io range '%s'", tok.c_str());
        for (uint32_t a = lo & ~1u; a <= hi; a += 2) { g_traced[a >> 1] = true; if (a >= 0177776) break; }
        g_traceAny = true;
    }
}

// ---------------------------------------------------------------------------------------------
// Хуки ядра

static const char* ModeCh(bool halt) { return halt ? "H" : "U"; }

void HlIoHook(CMotherboard* b, int kind, uint16_t addr, uint16_t val, bool isByte)
{
    CProcessor* cpu = b->GetCPU();
    bool halt = cpu->IsHaltMode();
    bool emul = kind >= 2;
    bool write = (kind & 1) != 0;
    uint16_t wa = addr & ~1;

    if (wa >= 0160000)
    {
        PortStat& s = g_stat[(wa - 0160000) >> 1];
        if (write) s.w++; else s.r++;
        if (s.first == ~0ULL) s.first = g_HlTicks;
        s.last = g_HlTicks; s.lastVal = val; s.kinds |= emul ? 2 : 1;
    }

    if (g_traceAny && g_traced[wa >> 1] && g_traceCount < g_traceLimit)
    {
        g_traceCount++;
        const char* nm = PortName(addr, emul);
        if (isByte)
            fprintf(g_out, "%llu\t%.3f\t%s %06o\t%s%s\t%06o\t%s\t= %03o B\n", (unsigned long long)g_HlTicks, g_HlTicks / (double)TICKS_PER_MS,
                    ModeCh(halt), cpu->GetInstructionPC(), emul ? (write ? "EW" : "ER") : (write ? "W" : "R"), "", addr, nm, val & 0377);
        else
            fprintf(g_out, "%llu\t%.3f\t%s %06o\t%s%s\t%06o\t%s\t= %06o\n", (unsigned long long)g_HlTicks, g_HlTicks / (double)TICKS_PER_MS,
                    ModeCh(halt), cpu->GetInstructionPC(), emul ? (write ? "EW" : "ER") : (write ? "W" : "R"), "", addr, nm, val);
        if (g_traceCount == g_traceLimit)
            fprintf(g_out, "# trace limit (%llu lines) reached, further I/O not logged\n", (unsigned long long)g_traceLimit);
    }

    for (auto& q : g_inject)
    {
        if (q.done || !emul || halt || wa != q.addr || ++q.seen < q.n) continue;
        q.done = true;
        uint32_t base = b->GetRAMFullAddress(q.va, false);
        uint32_t pcPhys = b->GetRAMFullAddress(cpu->GetPC(), false);
        if (base == 0xffffffff || pcPhys == 0xffffffff) { printf("# inject: no RAM at U%06o or PC\n", q.va); continue; }
        for (size_t k = 0; k < q.data.size(); k++) b->SetRAMByte(b->GetRAMFullAddress((uint16_t)(q.va + k), false), q.data[k]);
        b->SetRAMWord(pcPhys, 0000137);  // JMP @#VA
        b->SetRAMWord(b->GetRAMFullAddress((uint16_t)(cpu->GetPC() + 2), false), q.va);
        printf("# inject: %u bytes at U%06o (phys %o), JMP at U%06o, tick %llu (%.1f ms)\n", (unsigned)q.data.size(), q.va, base,
               cpu->GetPC(), (unsigned long long)g_HlTicks, g_HlTicks / (double)TICKS_PER_MS);
    }
    for (auto& u : g_untilIo)
    {
        if (u.addr != wa) continue;
        if (!(u.rw & (write ? 2 : 1))) continue;
        if (u.user_only && halt) continue;
        if (++u.seen >= u.count && !g_stop)
        {
            g_stop = true;
            char buf[96];
            sprintf(buf, "until-io %06o %s hit #%u", u.addr, write ? "write" : "read", u.seen);
            g_reason = buf;
        }
    }
}

static void ApplyLogWindow(uint64_t t)
{
    bool want = (t >= g_logFrom && t < g_logTo);
    if (want == g_logActive) return;
    g_logActive = want;
    uint32_t flags = 0;
    if (want) { if (g_logCpu) flags |= TRACE_CPU; if (g_logFdc) flags |= TRACE_FLOPPY; }
    g_board->SetTrace(flags);
    if (g_coreLog == nullptr) { /* нет файла -- трасса не нужна */ }
}

// проверка "загрузочный блок прочитан в ОЗУ и ему передано управление" -- см. README
// Эталон для сверки: --boot-ref FILE[:OFFSET] (по умолчанию блок 0 образа --floppy0); если эталона нет -- принимается первый кандидат.
static std::vector<uint8_t> g_bootRef;     // 512 байт эталона (пусто -- без сверки)
static uint32_t g_bootCandidates = 0, g_bootMismatches = 0;
static uint64_t g_bootLastCand = 0;
static uint32_t g_bootFirstMismatchPhys = 0;
static void CheckBootBlock(CProcessor* cpu)
{
    // Признак: USER-режим, PC==0 (ROMBOOT создаёт процесс "Operating system": PC=0, SP=010000, а блок из HFBUF читается в его страницу 0),
    // слово по физ. адресу VA 0 ненулевое, и 512 байт совпадают с эталоном.
    if (cpu->IsHaltMode() || cpu->GetPC() != 0) return;
    if (g_bootCandidates && g_HlTicks - g_bootLastCand < 4000) return;  // не пересверять на каждом тике одной инструкции
    uint32_t phys = g_board->GetRAMFullAddress(0, false);
    if (phys == 0xffffffff) return;
    if (g_board->GetRAMWordView(phys) == 0) return;
    g_bootCandidates++; g_bootLastCand = g_HlTicks;
    if (!g_bootRef.empty())
    {
        for (int i = 0; i < 512; i++)
            if (g_board->GetRAMByteView(phys + i) != g_bootRef[i])
            { if (!g_bootMismatches++) g_bootFirstMismatchPhys = phys; return; }
    }
    g_bootFound = true; g_bootTick = g_HlTicks; g_bootPhys = phys;
    g_stop = true; g_reason = "until-boot-block: control passed to the loaded block at user PC=0";
}

bool HlTickHook(CProcessor* cpu)
{
    uint64_t t = g_HlTicks;
    if (t >= g_nextEvent)
    {
        while (g_keyIdx < g_keyEv.size() && g_keyEv[g_keyIdx].tick <= t)
            g_board->UpdateKeyboardMatrix(g_keyEv[g_keyIdx++].m);
        while (g_mouseIdx < g_mouseEv.size() && g_mouseEv[g_mouseIdx].tick <= t)
        {
            const MouseEv& m = g_mouseEv[g_mouseIdx++];
            g_board->MouseMove(m.dx, m.dy, m.l, m.r);
        }
        while (g_serialInIdx < g_serialIn.size() && !g_serialIn[g_serialInIdx].barrier && g_serialIn[g_serialInIdx].tick <= t)
        {
            const std::string& d = g_serialIn[g_serialInIdx++].data;
            g_board->SerialHostPush((const uint8_t*)d.data(), d.size());
            g_serialInBytes += d.size();
            g_serialWaitFrom = g_serialAll.size();
        }
        SerialInCheckBarrier();
        ApplyLogWindow(t);
        uint64_t nx = ~0ULL;
        if (g_keyIdx < g_keyEv.size()) nx = g_keyEv[g_keyIdx].tick;
        if (g_mouseIdx < g_mouseEv.size() && g_mouseEv[g_mouseIdx].tick < nx) nx = g_mouseEv[g_mouseIdx].tick;
        if (g_serialInIdx < g_serialIn.size() && !g_serialIn[g_serialInIdx].barrier && g_serialIn[g_serialInIdx].tick < nx) nx = g_serialIn[g_serialInIdx].tick;
        if (g_logFrom > t && g_logFrom < nx) nx = g_logFrom;
        if (g_logTo > t && g_logTo < nx) nx = g_logTo;
        g_nextEvent = nx;
    }
    for (auto& s : g_shots)
        if (!s.done && s.tick && t >= s.tick)
        {
            s.done = true;
            if (SaveScreenshot(s.file.c_str())) printf("# screenshot %s at tick %llu (%.1f ms)\n", s.file.c_str(), (unsigned long long)t, t / (double)TICKS_PER_MS);
        }
    if (t >= g_limit) { if (!g_stop) { g_stop = true; g_reason = "tick limit"; } return true; }
    if (g_pcCnt)
    {
        uint16_t ipc = cpu->GetInstructionPC();
        if (!cpu->IsHaltMode() && ipc >= g_pcLo && ipc <= g_pcHi) g_pcTicks++;
    }
    if (g_ringN)
    {
        uint16_t ipc = cpu->GetInstructionPC(); bool h = cpu->IsHaltMode();
        if (g_ringFirst || ipc != g_ringLast || h != g_ringLastH)
        {
            g_ringFirst = false; g_ringLast = ipc; g_ringLastH = h;
            g_ring[g_ringPos] = { t, ipc, h };
            g_ringPos = (g_ringPos + 1) % g_ring.size();
        }
    }
    if (g_untilBoot && !g_stop) CheckBootBlock(cpu);
    return g_stop;
}

// ---------------------------------------------------------------------------------------------
// Скрипт клавиатуры
//   Строки:   <мс> down KEY | <мс> up KEY | <мс> tap KEY [удержание_мс] | <мс> type ТЕКСТ | <мс> raw o0 o1 .. o7 | <мс> release
//   KEY: ENTER ESC TAB BACK SPACE F1..F12 LSHIFT RSHIFT LCTRL RCTRL CAPS(=ФИКС) A..Z 0..9 или vk:0xNN или key:RC (row,mask octal, напр. key:5/20)
//   '#' -- комментарий. Время -- десятичные миллисекунды от старта.

static bool KeyToVscan(const std::string& name, uint16_t* out, int* outVk = nullptr)
{
    if (outVk) *outVk = -1;
    std::string n = name;
    for (auto& c : n) c = (char)toupper((unsigned char)c);
    int vk = -1;
    if (n == "ENTER" || n == "RETURN") vk = 0x0D;
    else if (n == "ESC") vk = 0x1B;
    else if (n == "TAB") vk = 0x09;
    else if (n == "BACK" || n == "BACKSPACE") vk = 0x08;
    else if (n == "SPACE") vk = 0x20;
    else if (n == "LSHIFT") vk = 0xA0;
    else if (n == "RSHIFT") vk = 0xA1;
    else if (n == "LCTRL") vk = 0xA2;
    else if (n == "RCTRL") vk = 0xA3;
    else if (n == "CAPS" || n == "FIKS") vk = 0x14;   // Caps Lock = ФИКС (0x401)
    else if (n.size() >= 2 && n[0] == 'F' && isdigit((unsigned char)n[1])) { int f = atoi(n.c_str() + 1); if (f >= 1 && f <= 12) vk = 0x70 + f - 1; }
    else if (n.size() == 1 && (isalnum((unsigned char)n[0]))) vk = n[0];
    else if (n.size() == 1 && strchr(";=,-./", n[0]))
    { switch (n[0]) { case ';': vk = 0xBA; break; case '=': vk = 0xBB; break; case ',': vk = 0xBC; break; case '-': vk = 0xBD; break; case '.': vk = 0xBE; break; case '/': vk = 0xBF; break; } }
    else if (n.compare(0, 3, "VK:") == 0) { uint32_t v; if (!ParseNum(n.c_str() + 3, &v) || v > 255) return false; vk = (int)v; }
    else if (n.compare(0, 4, "KEY:") == 0)
    {
        size_t sl = n.find('/');
        if (sl == std::string::npos) return false;
        uint32_t r, m;
        if (!ParseNum(n.substr(4, sl - 4).c_str(), &r) || !ParseNum(n.c_str() + sl + 1, &m) || r > 7 || m == 0 || m > 0377) return false;
        *out = (uint16_t)((r << 8) | m);
        return true;
    }
    if (vk < 0 || (kVk2Vscan[vk] == 0 && NeonRusVscan(vk, kVk2Vscan) == 0)) return false;
    *out = kVk2Vscan[vk];
    if (outVk) *outVk = vk;   // клавиша ПК: код матрицы выбирается в момент события (РУС/ЛАТ, KeyboardRus.h)
    return true;
}

static void LoadKeyScript(const char* path)
{
    FILE* f = fopen(path, "r");
    if (!f) die("cannot open keys script '%s'", path);
    struct Raw { uint64_t ms; int order; std::string cmd; std::string arg; };
    std::vector<Raw> raws;
    char line[1024];
    int lineno = 0, order = 0;
    while (fgets(line, sizeof(line), f))
    {
        lineno++;
        std::string s = line;
        size_t h = s.find('#'); if (h != std::string::npos) s.erase(h);
        while (!s.empty() && isspace((unsigned char)s.back())) s.pop_back();
        size_t p = 0; while (p < s.size() && isspace((unsigned char)s[p])) p++;
        s = s.substr(p);
        if (s.empty()) continue;
        size_t sp = s.find_first_of(" \t");
        if (sp == std::string::npos) die("%s:%d: bad line", path, lineno);
        std::string tm = s.substr(0, sp);
        s = s.substr(sp); p = 0; while (p < s.size() && isspace((unsigned char)s[p])) p++; s = s.substr(p);
        sp = s.find_first_of(" \t");
        std::string cmd = s.substr(0, sp), arg = sp == std::string::npos ? "" : s.substr(sp + 1);
        p = 0; while (p < arg.size() && (arg[p] == ' ' || arg[p] == '\t')) p++;   // 'type' сохраняет пробелы внутри текста
        arg = arg.substr(p);
        raws.push_back({ DecArg(tm.c_str(), "keys time"), order++, cmd, arg });
    }
    fclose(f);
    // разворачиваем в простые down/up с временем
    struct Act { uint64_t ms; int order; bool down; uint16_t vs; int vk; bool raw; uint8_t m[8]; };
    std::vector<Act> acts; int ord = 0;
    struct MRaw { uint64_t ms; std::string cmd, arg; };
    std::vector<MRaw> mraws;
    auto addKey = [&](uint64_t ms, bool down, uint16_t vs, int vk) { Act a{}; a.ms = ms; a.order = ord++; a.down = down; a.vs = vs; a.vk = vk; acts.push_back(a); };
    for (auto& r : raws)
    {
        if (r.cmd == "down" || r.cmd == "up")
        {
            uint16_t vs; int vk; if (!KeyToVscan(r.arg, &vs, &vk)) die("%s: unknown key '%s'", path, r.arg.c_str());
            addKey(r.ms, r.cmd == "down", vs, vk);
        }
        else if (r.cmd == "tap")
        {
            char kn[64]; unsigned hold = 80;
            if (sscanf(r.arg.c_str(), "%63s %u", kn, &hold) < 1) die("%s: tap needs key", path);
            uint16_t vs; int vk; if (!KeyToVscan(kn, &vs, &vk)) die("%s: unknown key '%s'", path, kn);
            addKey(r.ms, true, vs, vk); addKey(r.ms + hold, false, vs, vk);
        }
        else if (r.cmd == "type")
        {
            uint64_t t = r.ms;
            for (char c : r.arg)
            {
                std::string k = (c == ' ') ? "SPACE" : std::string(1, c);
                uint16_t vs; int vk; if (!KeyToVscan(k, &vs, &vk)) die("%s: cannot type char '%c'", path, c);
                addKey(t, true, vs, vk); addKey(t + 60, false, vs, vk); t += 120;
            }
        }
        else if (r.cmd == "raw")
        {
            Act a{}; a.ms = r.ms; a.order = ord++; a.raw = true;
            unsigned v[8] = {0};
            if (sscanf(r.arg.c_str(), "%o %o %o %o %o %o %o %o", v, v+1, v+2, v+3, v+4, v+5, v+6, v+7) < 8) die("%s: raw needs 8 octal bytes", path);
            for (int i = 0; i < 8; i++) a.m[i] = (uint8_t)v[i];
            acts.push_back(a);
        }
        else if (r.cmd == "release") { Act a{}; a.ms = r.ms; a.order = ord++; a.raw = true; acts.push_back(a); }
        else if (r.cmd == "mouse" || r.cmd == "mbtn" || r.cmd == "click") mraws.push_back({ r.ms, r.cmd, r.arg });
        else die("%s: unknown command '%s'", path, r.cmd.c_str());
    }
    std::stable_sort(acts.begin(), acts.end(), [](const Act& a, const Act& b) { return a.ms != b.ms ? a.ms < b.ms : a.order < b.order; });
    // мышь: mouse DX DY -- шаги по <= 24 точки каждые 40 мс (дельта забирается ВПО при опросе, перезапись до опроса её теряет);
    // mbtn L|R|LR|- -- состояние кнопок; click [L|R] -- нажать на 150 мс. Время событий одной команды идёт от её метки.
    {
        bool bl = false, br = false;
        std::stable_sort(mraws.begin(), mraws.end(), [](const MRaw& a, const MRaw& b) { return a.ms < b.ms; });
        for (auto& r : mraws)
        {
            uint64_t t = r.ms;
            if (r.cmd == "mouse")
            {
                int dx = 0, dy = 0;
                if (sscanf(r.arg.c_str(), "%d %d", &dx, &dy) < 2) die("%s: mouse needs DX DY", path);
                while (dx || dy)
                {
                    int sx = dx > 24 ? 24 : dx < -24 ? -24 : dx, sy = dy > 24 ? 24 : dy < -24 ? -24 : dy;
                    g_mouseEv.push_back({ t * TICKS_PER_MS, (short)sx, (short)sy, bl, br });
                    dx -= sx; dy -= sy; t += 40;
                }
            }
            else if (r.cmd == "mbtn")
            {
                bl = r.arg.find('L') != std::string::npos || r.arg.find('l') != std::string::npos;
                br = r.arg.find('R') != std::string::npos || r.arg.find('r') != std::string::npos;
                g_mouseEv.push_back({ t * TICKS_PER_MS, 0, 0, bl, br });
            }
            else
            {
                bool right = r.arg.find('R') != std::string::npos || r.arg.find('r') != std::string::npos;
                g_mouseEv.push_back({ t * TICKS_PER_MS, 0, 0, !right || bl, right || br });
                g_mouseEv.push_back({ (t + 150) * TICKS_PER_MS, 0, 0, bl, br });
            }
        }
        // кнопки «отпущены» с первого такта (в ядре биты кнопок PA5/PA6 до первого MouseMove = 0, т.е. обе нажаты)
        if (!g_mouseEv.empty()) g_mouseEv.push_back({ 1, 0, 0, false, false });
        std::stable_sort(g_mouseEv.begin(), g_mouseEv.end(), [](const MouseEv& a, const MouseEv& b) { return a.tick < b.tick; });
    }
    // РУС/ЛАТ -- как ВПО: АЛФ (правый Shift) при нажатом НР (левый Shift) переключает; в РУС клавиши ПК -- по месту ЙЦУКЕН
    uint8_t cur[8] = {0};
    bool rus = false;
    uint16_t held[256] = {0};                       // код матрицы, которым нажата клавиша ПК (отпускаем тот же)
    for (auto& a : acts)
    {
        uint8_t prev[8]; memcpy(prev, cur, 8);
        uint16_t vs = a.vs;
        if (!a.raw && a.vk >= 0)
        {
            if (a.down) { vs = rus ? NeonRusVscan(a.vk, kVk2Vscan) : kVk2Vscan[a.vk]; held[a.vk] = vs; }
            else { vs = held[a.vk] ? held[a.vk] : vs; held[a.vk] = 0; }
        }
        if (a.raw) memcpy(cur, a.m, 8);
        else if (a.down) cur[(vs >> 8) & 7] |= (uint8_t)(vs & 0xff);
        else cur[(vs >> 8) & 7] &= (uint8_t)~(vs & 0xff);
        if (NeonRusToggle(prev, cur)) rus = !rus;
        KeyEv e; e.tick = a.ms * TICKS_PER_MS; memcpy(e.m, cur, 8);
        g_keyEv.push_back(e);
    }
}

// ---------------------------------------------------------------------------------------------
// Дампы

struct DumpReq { bool virt; bool halt; uint32_t addr; uint32_t len; std::string file; };

static void DoDump(const DumpReq& d)
{
    std::vector<uint8_t> buf(d.len);
    for (uint32_t i = 0; i < d.len; i++)
    {
        if (!d.virt) buf[i] = g_board->GetRAMByteView(d.addr + i);
        else
        {
            int at; uint16_t a = (uint16_t)(d.addr + i);
            uint16_t w = g_board->GetWordView(a & ~1, d.halt, false, &at);
            buf[i] = (a & 1) ? (uint8_t)(w >> 8) : (uint8_t)w;
        }
    }
    if (d.file == "-")
    {
        for (uint32_t i = 0; i < d.len; i += 16)
        {
            printf("%s%08o:", d.virt ? (d.halt ? "H" : "U") : "P", d.addr + i);
            for (uint32_t j = 0; j < 16 && i + j < d.len; j += 2)
            {
                uint16_t w = buf[i + j] | ((i + j + 1 < d.len ? buf[i + j + 1] : 0) << 8);
                printf(" %06o", w);
            }
            printf("\n");
        }
    }
    else
    {
        FILE* f = fopen(d.file.c_str(), "wb");
        if (!f) { fprintf(stderr, "emuhl: cannot write %s\n", d.file.c_str()); return; }
        fwrite(buf.data(), 1, buf.size(), f);
        fclose(f);
        printf("# dumped %s %o len %o (%u bytes) -> %s\n", d.virt ? (d.halt ? "H-virt" : "U-virt") : "phys", d.addr, d.len, d.len, d.file.c_str());
    }
}

static void PrintRegs()
{
    CProcessor* cpu = g_board->GetCPU();
    uint16_t psw = cpu->GetPSW();
    printf("REGS PC=%06o PSW=%06o mode=%s flags=%c%c%c%c%s%s halt_pin=%d\n", cpu->GetPC(), psw, cpu->IsHaltMode() ? "HALT" : "USER",
           (psw & PSW_N) ? 'N' : '-', (psw & PSW_Z) ? 'Z' : '-', (psw & PSW_V) ? 'V' : '-', (psw & PSW_C) ? 'C' : '-',
           (psw & PSW_T) ? " T" : "", (psw & PSW_P) ? " P" : "", cpu->GetHALTPin() ? 1 : 0);
    printf("REGS R0=%06o R1=%06o R2=%06o R3=%06o R4=%06o R5=%06o SP=%06o PC=%06o\n",
           cpu->GetReg(0), cpu->GetReg(1), cpu->GetReg(2), cpu->GetReg(3), cpu->GetReg(4), cpu->GetReg(5), cpu->GetReg(6), cpu->GetReg(7));
    printf("REGS CPC=%06o CPSW=%06o instrPC=%06o stopped=%d\n", cpu->GetCPC(), cpu->GetCPSW(), cpu->GetInstructionPC(), cpu->IsStopped() ? 1 : 0);
    printf("REGS HR0-7:");
    for (int i = 0; i < 8; i++) printf(" %06o", g_board->GetPortView((uint16_t)(0161200 + 2 * i)));
    printf("\nREGS UR0-7:");
    for (int i = 0; i < 8; i++) printf(" %06o", g_board->GetPortView((uint16_t)(0161220 + 2 * i)));
    printf("\nREGS PICRR=%03o PICMR=%03o PPIB=%03o PPIC=%03o FD.CSR(state)=%03o\n",
           g_board->GetPortView(0161000), g_board->GetPortView(0161002), g_board->GetPortView(0161032), g_board->GetPortView(0161034), g_board->GetPortView(0161070));
}

static void PrintStats()
{
    printf("IOSTAT addr(name) reads writes first_tick last_tick last_value\n");
    for (int i = 0; i < 4096; i++)
    {
        const PortStat& s = g_stat[i];
        if (s.r == 0 && s.w == 0) continue;
        uint16_t a = (uint16_t)(0160000 + 2 * i);
        bool emul = (s.kinds & 2) != 0;
        printf("IOSTAT %06o %-9s%s r=%llu w=%llu first=%llu last=%llu val=%06o\n", a, PortName(a, emul), emul ? "(emul)" : "",
               (unsigned long long)s.r, (unsigned long long)s.w, (unsigned long long)s.first, (unsigned long long)s.last, s.lastVal);
    }
}

// ---------------------------------------------------------------------------------------------

static std::string g_workDir;
static std::string g_workDirOpt;
static std::vector<std::string> g_workFiles;

static std::string ExeDir()
{
    char p[MAX_PATH]; GetModuleFileNameA(NULL, p, MAX_PATH);
    std::string s = p; size_t k = s.find_last_of("\\/"); return s.substr(0, k);
}

static std::string Attach(const std::string& path, const char* tag, bool rw, bool keep)
{
    DWORD attr = GetFileAttributesA(path.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES) die("image not found: %s", path.c_str());
    if (rw) { fprintf(stderr, "emuhl: WARNING: --rw: %s attached directly, writes modify the file\n", path.c_str()); return path; }
    if (g_workDir.empty()) { g_workDir = g_workDirOpt.empty() ? ExeDir() + "\\work" : g_workDirOpt; CreateDirectoryA(g_workDir.c_str(), NULL); }
    size_t k = path.find_last_of("\\/");
    std::string base = k == std::string::npos ? path : path.substr(k + 1);
    char pid[32]; sprintf(pid, "%lu", GetCurrentProcessId());
    std::string dst = g_workDir + "\\" + tag + "-" + pid + "-" + base;
    if (!CopyFileA(path.c_str(), dst.c_str(), FALSE)) die("cannot copy %s to %s", path.c_str(), dst.c_str());
    SetFileAttributesA(dst.c_str(), FILE_ATTRIBUTE_NORMAL);
    g_workFiles.push_back(dst);
    (void)keep;
    return dst;
}

static void Usage()
{
    puts(
"emuhl -- headless console test bench on the classic NeonBTL core (Soyuz-Neon PK11/16)\n"
"usage: emuhl --rom <file> [options]\n"
"  --bkwin                          RDC BK register window (bank 1 required)\n"
"  --rom F                           ROM image: 16384 bytes (HALT window)\n"
"  --t16-ntp T                       ARGON card: time answered to AT+NTP (UTC), seconds since 1970 or YYYY-MM-DDTHH:MM:SS (default: host clock)\n"
"  --screenshot F                    write the screen (BMP 832x600) at the end of the run\n"
"  --screenshot-at MS F              write the screen at MS virtual milliseconds (decimal); repeatable\n"
"  --floppy0 <img> --floppy1 <img>   raw floppy images (copied to work/ unless --rw)\n"
"  --floppy-at MS N IMG              insert (replace) a floppy image into drive N (0|1) at MS virtual milliseconds; repeatable\n"
"  --hard <img> | --cf <img>         IDE/CF image (flat LBA, 512-byte sectors; window 161120-161136)\n"
"  --rw                              attach images directly (writes change the original files!)\n"
"  --keep-work                       keep the work copies of images (prints their paths)\n"
"  --work-dir DIR                    directory for work copies of images (default: <exe dir>/work)\n"
"  --cycles N | --ms N               run limit: CPU ticks (8 MHz, decimal) | virtual milliseconds (default --ms 3000)\n"
"  --ram KB                          RAM size 512|1024|2048|4096 (default 512)   --conf OCT  raw NeonConfiguration\n"
"  --timer50                         INT5 from 50 Hz frame sync instead of 64 Hz RTC\n"
"  --cpu-timing board|neonbtl        CPU instruction timings: calibrated on the live Neon (default, ADR-0187) | as NeonBTL\n"
"  --ide-float                       no --hard/--cf: the IDE window 161120-161136 reads 177777 (BSY set; board without the IDE mod)\n"
"  --trace-io SPEC                   log port accesses; SPEC = list of octal addr or lo-hi, or io|fdc|ide|hfbuf|emul|all (comma-separated)\n"
"  --trace-file F                    write the I/O log to F instead of stdout\n"
"  --trace-limit N                   max logged I/O lines (default 200000)\n"
"  --log-core F                      write the core debug log (FDC/CPU trace, IDE commands, PIC...) to F\n"
"  --log-cpu / --log-fdc             enable CPU instruction trace / floppy-controller trace in the core log\n"
"  --log-window T0 T1                core-log window in ticks (decimal); default whole run\n"
"  --dump-mem PHYS LEN FILE          dump physical RAM (octal addr/len; FILE '-' = hex to stdout); repeatable\n"
"  --dump-va H|U ADDR LEN FILE       dump through the HALT/USER memory map (ROM visible in H only); repeatable\n"
"  --dump-regs                       print CPU/MMU/PIC state at the end\n"
"  --break-pc ADDR[:H|:U]            stop before the instruction at ADDR is executed (default both modes); repeatable\n"
"  --until-io ADDR[:r|:w][:N][:u]    stop at the N-th read/write of port/EMUL address ADDR (:u = USER mode only)\n"
"  --until-boot-block                stop when ROMBOOT has loaded the boot block and control passed to it (see README)\n"
"  --boot-ref FILE[:OFFSET]          reference 512 bytes for --until-boot-block (default: block 0 of --floppy0; OFFSET = bytes, decimal)\n"
"  --keys SCRIPT                     keyboard script (see README)\n"
"  --pc-count LO HI                 count CPU ticks with USER instruction PC in [LO,HI] (octal); printed as PCCOUNT\n"
"  --pc-ring N                       keep the last N distinct instruction PCs and print them at the end\n"
"  --serial-out FILE                 write bytes transmitted by the serial port (KR580VV51A 161060/161062) to FILE\n"
"  --serial-in SCRIPT                bytes to the serial port receiver: lines '<ms> TEXT' (escapes \\r \\n \\t \\e \\s \\xHH \\ooo \\\\)\n"
"                                    or '<ms> @FILE' (the file's bytes); 'wait TEXT' = wait for TEXT in the serial output, then\n"
"                                    '+<ms> TEXT' = ms after it; queued on the host side, delivered at the line rate\n"
"  --serial-tcp PORT                 TCP console on 127.0.0.1:PORT (one client; raw, minimal Telnet)\n"
"  --serial-tcp-wait SEC             with --serial-tcp: wait up to SEC wall seconds for a client before starting\n"
"  --serial-strict                   host sends at the line rate even if the program has not read the previous byte (overrun)\n"
"  --until-serial TEXT [--until-serial-n N]  stop when the serial output contains TEXT (escapes as above) N times (default 1)\n"
"  --wav FILE                        record the sound output (48 kHz, 16 bit, stereo WAV)\n"
"  --record FILE.mp4                 record video + sound to MP4 (H.264 + AAC, Media Foundation): 832x600, exactly 50 fps of\n"
"                                    emulated time, the same samples as --wav; frame n = the screen at n*20 ms of the recording\n"
"  --record-from MS --record-to MS   record only this window of virtual milliseconds (rounded up to 20 ms frames)\n"
"  --record-kbps N --record-akbps N  H.264 bitrate (default 5000) / AAC bitrate 96|128|160|192 (default 192), kbit/s\n"
"  --record-hw                       allow a hardware H.264 encoder (default: the software MFT)\n"
"  --t16                             ARGON slot card: YM2149F + virtual modem, window 161500-161577, INT7 (docs/ai/research/t16-card-regs.md)\n"
"  --t16-clock HZ                    YM clock (default 1750000)   --t16-stereo mono|abc|acb (default acb)\n"
"  --t16-net-any                     allow ATDT to any address (default: 127.0.0.1/localhost only)\n"
"  --t16-bank FILE                   GM bank of the card synthesizer: SF2 or a bank image (tools/mkbank.py); default -- built-in\n"
"  --ym-only                         with --wav: only the ARGON YM (timers D24 and Covox muted)\n"
"  --inject-on ADDR[:N] VA FILE      at the N-th USER access to emulated register ADDR: copy FILE to USER VA, JMP @#VA at the next PC\n"
"  --covox                           with --wav: add the Covox DAC (printer port byte 161032, centre 128) as the GUI menu Covox does\n"
"  --sound-mode mono|stereo       sound output: original speaker (KT972A, default) | RDC stereo mod\n"
"  --no-stats                        omit the IOSTAT table\n"
"exit code: 0 ok; 1 usage/IO error; 2 a requested stop condition (--break-pc/--until-*) was not reached.\n"
"numbers: octal by default; 0x.. hex; 123. decimal. Time: 1 tick = 125 ns, 1 ms = 8000 ticks.");
}

int main(int argc, char** argv)
{
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    std::string rom, fd[2], hard, traceSpec, traceFile, coreLog, keysFile, bootRef, serialFile;
    std::string serialInFile, wavFile, recFile;
    uint64_t recFromMs = 0, recToMs = ~0ULL; bool recHw = false; unsigned recKbps = 5000, recAkbps = 192;
    long long t16Ntp = -1;
    double t16Clock = 1750000.0; int t16Stereo = CYm2149::STEREO_ACB; bool t16Any = false, ymOnly = false; int serialTcpPort = 0, serialTcpWait = 0, soundMode = NEON_SOUND_MONO_SPEAKER; bool serialStrict = false;
    std::string t16Bank;
    bool rw = false, keep = false, dumpRegs = false, stats = true, timer50 = false, ideFloat = false;
    bool bkwin = false; std::string shotEnd;
    uint64_t cycles = 0, ms = 0;
    uint32_t ramKb = 512, conf = 0; bool haveConf = false, ramGiven = false;
    std::vector<DumpReq> dumps;
    std::vector<uint32_t> bps;
    bool haveBreak = false, haveUntil = false;

    for (int i = 1; i < argc; i++)
    {
        std::string a = argv[i];
        auto need = [&](int n) { if (i + n >= argc) die("%s needs %d argument(s)", a.c_str(), n); };
        if (a == "--help" || a == "-h" || a == "/?") { Usage(); return 0; }
        else if (a == "--rom") { need(1); rom = argv[++i]; }
        else if (a == "--floppy0") { need(1); fd[0] = argv[++i]; }
        else if (a == "--floppy-at")
        {
            need(3); FloppyAt q{}; q.ms = DecArg(argv[++i], "--floppy-at MS"); q.drive = (int)DecArg(argv[++i], "--floppy-at N");
            if (q.drive < 0 || q.drive > 1) die("--floppy-at: drive 0|1");
            q.path = argv[++i]; g_floppyAt.push_back(q);
        }
        else if (a == "--floppy1") { need(1); fd[1] = argv[++i]; }
        else if (a == "--hard" || a == "--cf") { need(1); hard = argv[++i]; }
        else if (a == "--bkwin") bkwin = true;
        else if (a == "--screenshot") { need(1); shotEnd = argv[++i]; }
        else if (a == "--screenshot-at") { need(2); ShotReq s; s.tick = DecArg(argv[i + 1], "--screenshot-at") * TICKS_PER_MS; s.file = argv[i + 2]; s.done = false; if (!s.tick) s.tick = 1; g_shots.push_back(s); i += 2; }
        else if (a == "--rw") rw = true;
        else if (a == "--keep-work") keep = true;
        else if (a == "--work-dir") { need(1); g_workDirOpt = argv[++i]; }
        else if (a == "--cycles") { need(1); cycles = DecArg(argv[++i], "--cycles"); }
        else if (a == "--ms") { need(1); ms = DecArg(argv[++i], "--ms"); }
        else if (a == "--ram") { need(1); ramKb = (uint32_t)DecArg(argv[++i], "--ram"); ramGiven = true; if (ramKb != 512 && ramKb != 1024 && ramKb != 2048 && ramKb != 4096) die("--ram: 512|1024|2048|4096"); }
        else if (a == "--conf") { need(1); conf = NumArg(argv[++i], "--conf"); haveConf = true; }
        else if (a == "--timer50") timer50 = true;
        else if (a == "--cpu-timing")  // ADR-0187: board (default, calibrated on the live Neon) | neonbtl (tick-exact NeonBTL)
        {
            need(1); std::string v = argv[++i];
            if (v == "neonbtl") CProcessor::SetTimingNeonBtl(true);
            else if (v == "board") CProcessor::SetTimingNeonBtl(false);
            else die("--cpu-timing: board | neonbtl");
        }
        else if (a == "--ide-float") ideFloat = true;
        else if (a == "--trace-io") { need(1); traceSpec += (traceSpec.empty() ? "" : ","); traceSpec += argv[++i]; }
        else if (a == "--trace-file") { need(1); traceFile = argv[++i]; }
        else if (a == "--trace-limit") { need(1); g_traceLimit = DecArg(argv[++i], "--trace-limit"); }
        else if (a == "--log-core") { need(1); coreLog = argv[++i]; }
        else if (a == "--log-cpu") g_logCpu = true;
        else if (a == "--log-fdc") g_logFdc = true;
        else if (a == "--log-window") { need(2); g_logFrom = DecArg(argv[++i], "--log-window"); g_logTo = DecArg(argv[++i], "--log-window"); }
        else if (a == "--dump-mem") { need(3); DumpReq d{}; d.virt = false; d.addr = NumArg(argv[++i], "--dump-mem"); d.len = NumArg(argv[++i], "--dump-mem"); d.file = argv[++i]; dumps.push_back(d); }
        else if (a == "--dump-va") { need(4); DumpReq d{}; d.virt = true; d.halt = (argv[++i][0] == 'H' || argv[i][0] == 'h'); d.addr = NumArg(argv[++i], "--dump-va"); d.len = NumArg(argv[++i], "--dump-va"); d.file = argv[++i]; dumps.push_back(d); }
        else if (a == "--dump-regs") dumpRegs = true;
        else if (a == "--break-pc")
        {
            need(1); std::string s = argv[++i]; int mode = 0;  // 0 both, 1 H, 2 U
            size_t c = s.find(':'); if (c != std::string::npos) { char m = (char)toupper((unsigned char)s[c + 1]); mode = m == 'H' ? 1 : m == 'U' ? 2 : 0; s.erase(c); }
            uint32_t v = NumArg(s.c_str(), "--break-pc"); if (v > 0177777) die("--break-pc range");
            if (mode != 2) bps.push_back(v | BREAKPOINT_HALT);
            if (mode != 1) bps.push_back(v);
            haveBreak = true;
        }
        else if (a == "--until-io")
        {
            need(1); std::string s = argv[++i]; UntilIo u{}; u.rw = 3; u.count = 1; u.user_only = false;
            std::vector<std::string> parts; size_t p = 0;
            while (true) { size_t c = s.find(':', p); parts.push_back(s.substr(p, c == std::string::npos ? c : c - p)); if (c == std::string::npos) break; p = c + 1; }
            u.addr = (uint16_t)(NumArg(parts[0].c_str(), "--until-io") & ~1u);
            for (size_t k = 1; k < parts.size(); k++)
            {
                if (parts[k] == "r") u.rw = 1; else if (parts[k] == "w") u.rw = 2; else if (parts[k] == "u") u.user_only = true;
                else u.count = (uint32_t)DecArg(parts[k].c_str(), "--until-io count");
            }
            g_untilIo.push_back(u); haveUntil = true;
        }
        else if (a == "--until-boot-block") { g_untilBoot = true; haveUntil = true; }
        else if (a == "--boot-ref") { need(1); bootRef = argv[++i]; }
        else if (a == "--keys") { need(1); keysFile = argv[++i]; }
        else if (a == "--pc-count") { need(2); uint32_t lo = NumArg(argv[++i], "--pc-count"), hi = NumArg(argv[++i], "--pc-count"); if (lo > hi || hi > 0177777) die("--pc-count range"); g_pcCnt = true; g_pcLo = (uint16_t)lo; g_pcHi = (uint16_t)hi; }
        else if (a == "--pc-ring") { need(1); g_ringN = (int)DecArg(argv[++i], "--pc-ring"); }
        else if (a == "--serial-out") { need(1); serialFile = argv[++i]; }
        else if (a == "--serial-in") { need(1); serialInFile = argv[++i]; }
        else if (a == "--serial-tcp") { need(1); serialTcpPort = (int)DecArg(argv[++i], "--serial-tcp"); if (serialTcpPort < 1 || serialTcpPort > 65535) die("--serial-tcp: port 1..65535"); }
        else if (a == "--serial-tcp-wait") { need(1); serialTcpWait = (int)DecArg(argv[++i], "--serial-tcp-wait"); }
        else if (a == "--serial-strict") serialStrict = true;
        else if (a == "--until-serial") { need(1); g_untilSerial = Unescape(argv[++i]); haveUntil = true; }
        else if (a == "--until-serial-n") { need(1); g_untilSerialN = (uint32_t)DecArg(argv[++i], "--until-serial-n"); }
        else if (a == "--wav") { need(1); wavFile = argv[++i]; }
        else if (a == "--record") { need(1); recFile = argv[++i]; }
        else if (a == "--record-from") { need(1); recFromMs = DecArg(argv[++i], "--record-from"); }
        else if (a == "--record-to") { need(1); recToMs = DecArg(argv[++i], "--record-to"); }
        else if (a == "--record-kbps") { need(1); recKbps = (unsigned)DecArg(argv[++i], "--record-kbps"); }
        else if (a == "--record-akbps") { need(1); recAkbps = (unsigned)DecArg(argv[++i], "--record-akbps"); }
        else if (a == "--record-hw") recHw = true;
        else if (a == "--covox") g_covox = true;
        else if (a == "--t16") g_t16 = true;
        else if (a == "--t16-clock") { need(1); t16Clock = (double)DecArg(argv[++i], "--t16-clock"); g_t16 = true; }
        else if (a == "--t16-stereo")
        {
            need(1); std::string m = argv[++i]; g_t16 = true;
            if (m == "mono") t16Stereo = CYm2149::STEREO_MONO; else if (m == "abc") t16Stereo = CYm2149::STEREO_ABC;
            else if (m == "acb") t16Stereo = CYm2149::STEREO_ACB; else die("--t16-stereo: mono|abc|acb");
        }
        else if (a == "--t16-net-any") { t16Any = true; g_t16 = true; }
        else if (a == "--t16-bank") { need(1); t16Bank = argv[++i]; g_t16 = true; }   // ADR-0176
        else if (a == "--t16-ntp")              // T19: AT+NTP answer (UTC): seconds since 1970 or YYYY-MM-DDTHH:MM:SS
        {
            need(1); const char* s = argv[++i]; g_t16 = true;
            int Y, M, D, h, m, sec;
            if (sscanf(s, "%d-%d-%dT%d:%d:%d", &Y, &M, &D, &h, &m, &sec) == 6)
            { struct tm t = {}; t.tm_year = Y - 1900; t.tm_mon = M - 1; t.tm_mday = D; t.tm_hour = h; t.tm_min = m; t.tm_sec = sec; t16Ntp = (long long)_mkgmtime64(&t); }
            else t16Ntp = (long long)DecArg(s, "--t16-ntp");
        }
        else if (a == "--ym-only") ymOnly = true;
        else if (a == "--inject-on")
        {
            need(3); InjectReq q{}; std::string s1 = argv[++i]; size_t c = s1.find(':');
            q.addr = (uint16_t)(NumArg(s1.substr(0, c).c_str(), "--inject-on") & ~1u);
            q.n = c == std::string::npos ? 1 : (uint32_t)DecArg(s1.c_str() + c + 1, "--inject-on N");
            q.va = (uint16_t)NumArg(argv[++i], "--inject-on VA");
            FILE* f = fopen(argv[++i], "rb"); if (!f) die("cannot open %s", argv[i]);
            int ch; while ((ch = fgetc(f)) != EOF) q.data.push_back((uint8_t)ch);
            fclose(f);
            g_inject.push_back(q);
        }
        else if (a == "--sound-mode")
        {
            need(1); std::string m = argv[++i];
            if (m == "mono") soundMode = NEON_SOUND_MONO_SPEAKER;
            else if (m == "stereo") soundMode = NEON_SOUND_STEREO_RDC;
            else die("--sound-mode: mono|stereo");
        }
        else if (a == "--no-stats") stats = false;
        else die("unknown option '%s' (try --help)", a.c_str());
    }
    if (rom.empty()) { Usage(); return 1; }

    // ROM
    std::vector<uint8_t> romData(16384, 0);
    long romSize = 0;
    {
        FILE* f = fopen(rom.c_str(), "rb");
        if (!f) die("cannot open ROM '%s'", rom.c_str());
        fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
        if (sz != 16384) die("ROM must be 16384 bytes, got %ld: %s", sz, rom.c_str());
        if (fread(romData.data(), 1, (size_t)sz, f) != (size_t)sz) die("ROM read error");
        fclose(f);
        romSize = sz;
    }
    g_limit = cycles ? cycles : (ms ? ms * TICKS_PER_MS : 3000 * TICKS_PER_MS);
    if (cycles && ms) g_limit = std::min(cycles, ms * TICKS_PER_MS);

    if (!traceSpec.empty()) ParseTraceSpec(traceSpec);
    if (!traceFile.empty()) { g_out = fopen(traceFile.c_str(), "w"); if (!g_out) die("cannot write %s", traceFile.c_str()); }
    if (!coreLog.empty()) { g_coreLog = fopen(coreLog.c_str(), "w"); if (!g_coreLog) die("cannot write %s", coreLog.c_str()); }
    if ((g_logCpu || g_logFdc) && !g_coreLog) die("--log-cpu/--log-fdc need --log-core FILE");
    if (g_ringN > 0) g_ring.assign(g_ringN, RingEnt{ 0, 0, false });

    // Плата (последовательность как в Emulator_Init / Emulator_InitConfiguration GUI-версии)
    CProcessor::Init();
    g_board = new CMotherboard();
    g_pBoard = g_board;
    g_board->Reset();
    {
        uint16_t c = haveConf ? (uint16_t)conf : (uint16_t)NeonConfSetRam(0, (int)ramKb);
        if (bkwin) c |= NEON_COPT_BKWIN;
        g_board->SetConfiguration(c);
    }
    ramKb = (uint32_t)NeonConfRamKb(g_board->GetConfiguration());
    if (NeonConfBkWinWithoutBank1(g_board->GetConfiguration()))
    {
        // перемычка BKWIN при ОЗУ 2 МБ: окно БК (ОЗУ 2 МБ + A11..A0, ADR-0163) указывает в отсутствующий банк 1 (чтение 0177777, запись теряется)
        const char* w = "# WARNING: BKWIN with RAM %u KB: the BK window (RAM block at 2 MB, ADR-0163) is in the absent bank 1 -- BKEMUL needs --ram 4096\n";
        printf(w, ramKb);
        fprintf(stderr, w + 2, ramKb);
    }
    g_board->LoadROM(romData.data());
    g_board->SetTimer50or64(timer50);
    g_board->SetIdeFloat(ideFloat);
    g_board->SetSerialOutCallback(SerialOutCb);

    for (int s = 0; s < 2; s++)
    {
        if (fd[s].empty()) continue;
        if (s == 0)
        {
            FILE* f = fopen(fd[0].c_str(), "rb");
            if (f) { fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET); g_fd0img.resize(sz); if (fread(g_fd0img.data(), 1, sz, f) != (size_t)sz) g_fd0img.clear(); fclose(f); }
        }
        std::string p = Attach(fd[s], s ? "fd1" : "fd0", rw, keep);
        if (!g_board->AttachFloppyImage(s, p.c_str())) die("cannot attach floppy image %s", fd[s].c_str());
    }
    if (!hard.empty())
    {
        std::string p = Attach(hard, "hd", rw, keep);
        if (!g_board->AttachHardImage(p.c_str())) die("cannot attach IDE image %s (size must be a multiple of 512)", hard.c_str());
    }
    g_board->Reset();  // как "Reset" в GUI: сброс устройств после подключения образов
    g_HlTicks = 0;

    if (g_untilBoot)
    {
        if (!bootRef.empty())
        {
            std::string fn = bootRef; uint64_t off = 0;
            DWORD at = GetFileAttributesA(fn.c_str());
            size_t c = fn.rfind(':');
            if (at == INVALID_FILE_ATTRIBUTES && c != std::string::npos && c > 1) { off = DecArg(fn.c_str() + c + 1, "--boot-ref offset"); fn.erase(c); }
            FILE* f = fopen(fn.c_str(), "rb"); if (!f) die("cannot open --boot-ref %s", fn.c_str());
            g_bootRef.resize(512); _fseeki64(f, (__int64)off, SEEK_SET);
            if (fread(g_bootRef.data(), 1, 512, f) != 512) die("--boot-ref: cannot read 512 bytes at offset %llu", (unsigned long long)off);
            fclose(f);
        }
        else if (g_fd0img.size() >= 512) g_bootRef.assign(g_fd0img.begin(), g_fd0img.begin() + 512);
    }
    if (!serialFile.empty()) { g_serialOut = fopen(serialFile.c_str(), "wb"); if (!g_serialOut) die("cannot write %s", serialFile.c_str()); }
    if (!keysFile.empty()) LoadKeyScript(keysFile.c_str());
    if (!serialInFile.empty())
    {
        FILE* f = fopen(serialInFile.c_str(), "rb");
        if (!f) die("cannot open --serial-in script '%s'", serialInFile.c_str());
        char line[4096]; int lineno = 0;
        while (fgets(line, sizeof(line), f))
        {
            lineno++;
            std::string s = line;
            while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
            size_t p = 0; while (p < s.size() && isspace((unsigned char)s[p])) p++;
            if (p >= s.size() || s[p] == '#') continue;
            size_t sp = s.find_first_of(" \t", p);
            if (sp == std::string::npos) die("%s:%d: '<ms> TEXT' expected", serialInFile.c_str(), lineno);
            SerialInEv e; e.barrier = e.rel = false; e.relMs = 0; e.tick = NO_TICK;
            std::string tm = s.substr(p, sp - p);
            std::string arg = s.substr(sp + 1);
            if (tm == "wait") { e.barrier = true; e.data = Unescape(arg); g_serialIn.push_back(e); continue; }
            if (tm[0] == '+') { e.rel = true; e.relMs = DecArg(tm.c_str() + 1, "--serial-in +ms"); }
            else
            {
                e.tick = DecArg(tm.c_str(), "--serial-in time") * TICKS_PER_MS;
                for (auto& q : g_serialIn) if (q.barrier) die("%s:%d: absolute time after 'wait' (use +ms)", serialInFile.c_str(), lineno);
            }
            if (!arg.empty() && arg[0] == '@')
            {
                FILE* g = fopen(arg.c_str() + 1, "rb");
                if (!g) die("%s:%d: cannot open %s", serialInFile.c_str(), lineno, arg.c_str() + 1);
                int c; while ((c = fgetc(g)) != EOF) e.data.push_back((char)c);
                fclose(g);
            }
            else e.data = Unescape(arg);
            g_serialIn.push_back(e);
        }
        fclose(f);
        // absolute events before the first 'wait' are sorted by time; the rest keep the file order
        size_t firstB = 0; while (firstB < g_serialIn.size() && !g_serialIn[firstB].barrier && !g_serialIn[firstB].rel) firstB++;
        std::stable_sort(g_serialIn.begin(), g_serialIn.begin() + firstB, [](const SerialInEv& x, const SerialInEv& y) { return x.tick < y.tick; });
    }
    g_board->SetSerialPacing(!serialStrict);
    if (serialTcpPort)
    {
        std::string err;
        if (!g_serialTcp.Start((unsigned short)serialTcpPort, &err)) die("--serial-tcp: %s", err.c_str());
        g_serialTcpOn = true;
        printf("# serial: TCP console on 127.0.0.1:%d\n", serialTcpPort);
        fflush(stdout);
        if (serialTcpWait > 0)
        {
            if (g_serialTcp.WaitForClient(serialTcpWait * 1000)) printf("# serial: client connected\n");
            else printf("# serial: no client within %d s, running without\n", serialTcpWait);
            fflush(stdout);
        }
    }
    if (g_t16)
    {
        g_board->EnableCardT16(true);
        g_board->GetCardT16()->Ym().SetClock(t16Clock);
        g_board->GetCardT16()->Ym().SetStereo(t16Stereo);
        g_cardNet.SetAllowAny(t16Any);
        g_cardNet.SetNtpTime(t16Ntp);
        g_cardNet.Attach(g_board->GetCardT16());
        if (!t16Bank.empty())
        {
            FILE* bf = fopen(t16Bank.c_str(), "rb");
            std::vector<uint8_t> bank;
            if (bf) { int c; while ((c = fgetc(bf)) != EOF) bank.push_back((uint8_t)c); fclose(bf); }
            if (!g_board->GetCardT16()->LoadBank(bank.data(), bank.size())) die("--t16-bank: not an SF2 bank");
        }
        printf("# ARGON card: GM bank \"%s\"\n", g_board->GetCardT16()->BankName());
        printf("# ARGON card: window 161500-161577, YM clock %.0f Hz, stereo %s, network %s\n", t16Clock,
               t16Stereo == CYm2149::STEREO_MONO ? "mono" : t16Stereo == CYm2149::STEREO_ABC ? "ABC" : "ACB",
               t16Any ? "ANY ADDRESS ALLOWED" : "127.0.0.1 only");
    }
    if (ymOnly) g_board->SetSoundTimersMuted(true);
    if (!wavFile.empty())
    {
        g_wav = fopen(wavFile.c_str(), "wb");
        if (!g_wav) die("cannot write %s", wavFile.c_str());
        WavHeader(g_wav, 0);
    }
    if (!wavFile.empty() || !recFile.empty())  // the sound path runs from the start (filters settled before --record-from)
    {
        g_board->SetSoundMode(soundMode);
        g_board->SetSoundGenCallback(WavCb);
    }
    if (!recFile.empty() && recFromMs >= recToMs) die("--record-from must be less than --record-to");
    const uint64_t recFromT = recFromMs * TICKS_PER_MS, recToT = recToMs == ~0ULL ? ~0ULL : recToMs * TICKS_PER_MS;
    bool recDone = recFile.empty();
    double recWall = 0.0;  // wall time of Start/Stop (file creation, encoder flush)
    auto recStart = [&]()
    {
        VideoRecorderOptions o;
        o.width = NEON_SCREEN_WIDTH; o.height = NEON_SCREEN_HEIGHT * 2; o.bottomUp = true;  // 832 x 600, as --screenshot
        o.videoKbps = recKbps; o.audioKbps = recAkbps; o.allowHardware = recHw;
        std::wstring wpath(recFile.begin(), recFile.end());
        { wchar_t wb[MAX_PATH]; if (MultiByteToWideChar(CP_ACP, 0, recFile.c_str(), -1, wb, MAX_PATH) > 0) wpath = wb; }
        std::string err;
        LARGE_INTEGER a0, a1, fq0; QueryPerformanceFrequency(&fq0); QueryPerformanceCounter(&a0);
        if (!g_rec.Start(wpath.c_str(), o, &err)) die("--record %s: %s", recFile.c_str(), err.c_str());
        QueryPerformanceCounter(&a1); recWall += (double)(a1.QuadPart - a0.QuadPart) / (double)fq0.QuadPart;
        printf("# record: %s from %.1f ms, %dx%d 50 fps, %s\n", recFile.c_str(), g_HlTicks / (double)TICKS_PER_MS, o.width, o.height,
               g_rec.GetEncoderInfo().c_str());
        fflush(stdout);
        RecCapture();  // frame 0 = the screen at the start of the recording
    };
    auto recStop = [&]()
    {
        if (!g_rec.IsRecording()) return;
        std::string err;
        LARGE_INTEGER a0, a1, fq0; QueryPerformanceFrequency(&fq0); QueryPerformanceCounter(&a0);
        bool ok = g_rec.Stop(&err);
        QueryPerformanceCounter(&a1); recWall += (double)(a1.QuadPart - a0.QuadPart) / (double)fq0.QuadPart;
        recDone = true;
        printf("RECORD %s: %s frames=%llu (%.3f s) to %.1f ms, encoder waits=%llu (%.2f s), start+finalize %.2f s%s%s\n", recFile.c_str(),
               ok ? "OK" : "FAILED", (unsigned long long)g_rec.GetFrames(), g_rec.GetFrames() / (double)CVideoRecorder::FPS,
               g_HlTicks / (double)TICKS_PER_MS, (unsigned long long)g_rec.GetWaitCount(), g_rec.GetWaitSeconds(), recWall,
               ok ? "" : ": ", ok ? "" : err.c_str());
        if (!ok) fprintf(stderr, "emuhl: --record %s: %s\n", recFile.c_str(), err.c_str());
    };

    // события по времени
    {
        uint64_t nx = ~0ULL;
        if (!g_keyEv.empty()) nx = g_keyEv[0].tick;
        if (!g_mouseEv.empty()) nx = std::min(nx, g_mouseEv[0].tick);
        if (!g_serialIn.empty() && !g_serialIn[0].barrier) nx = std::min(nx, g_serialIn[0].tick);
        if ((g_logCpu || g_logFdc)) { nx = std::min(nx, g_logFrom); }
        g_nextEvent = nx;
        if ((g_logCpu || g_logFdc) && g_logFrom == 0) ApplyLogWindow(0);
    }

    std::vector<uint32_t> bplist = bps;
    bplist.push_back(NOBREAKPOINT);
    g_board->SetCPUBreakpoints(haveBreak ? bplist.data() : nullptr);

    printf("# emuhl: machine=%s%s rom=%s (%ld bytes) ram=%uK limit=%llu ticks (%.1f ms)%s%s\n", "classic", bkwin ? "+BKWIN" : "",
           rom.c_str(), romSize, ramKb, (unsigned long long)g_limit, g_limit / (double)TICKS_PER_MS, timer50 ? " timer=50Hz" : "", CProcessor::IsTimingNeonBtl() ? " cpu-timing=neonbtl" : "");

    LARGE_INTEGER f0, f1, fq; QueryPerformanceFrequency(&fq); QueryPerformanceCounter(&f0);
    bool bpHit = false;
    std::vector<uint8_t> tcpIn;
    for (;;)
    {
        if (g_t16) g_cardNet.Poll();  // ARGON virtual modem: once per frame, as the GUI does
        for (auto& q : g_floppyAt)
        {
            if (q.done || g_HlTicks < q.ms * TICKS_PER_MS) continue;
            q.done = true;
            std::string p = Attach(q.path, q.drive ? "fd1at" : "fd0at", rw, keep);
            g_board->DetachFloppyImage(q.drive);
            if (!g_board->AttachFloppyImage(q.drive, p.c_str())) die("cannot attach floppy image %s", q.path.c_str());
            printf("# floppy-at: FD%d <- %s at %.1f ms\n", q.drive, q.path.c_str(), g_HlTicks / (double)TICKS_PER_MS);
        }
        if (g_serialTcpOn)  // once per 20 ms frame of model time, as the GUI does
        {
            tcpIn.clear();
            g_serialTcp.Poll(tcpIn);
            if (!tcpIn.empty()) { g_board->SerialHostPush(tcpIn.data(), tcpIn.size()); g_serialInBytes += tcpIn.size(); }
        }
        if (!recDone && !g_rec.IsRecording() && g_HlTicks >= recFromT && g_HlTicks < recToT) recStart();
        bool ok = g_board->SystemFrame();
        if (g_rec.IsRecording())  // after every frame (also a partial one): the state at the start of the next 20 ms
        {
            if (g_HlTicks >= recToT) recStop();
            else RecCapture();
        }
        if (ok) { if (g_HlTicks >= g_limit && !g_stop) { g_stop = true; g_reason = "tick limit"; } if (g_stop) break; continue; }
        if (!g_stop)
        {
            bpHit = true; g_stop = true;
            CProcessor* c = g_board->GetCPU(); char b[64];
            sprintf(b, "break-pc %s%06o", c->IsHaltMode() ? "H" : "U", c->GetPC());
            g_reason = b;
        }
        break;
    }
    QueryPerformanceCounter(&f1);
    double wall = (double)(f1.QuadPart - f0.QuadPart) / (double)fq.QuadPart;
    recStop();  // the end of the run (or --record-to beyond it)
    if (!recDone)
        printf("RECORD %s: not started (--record-from %llu ms is beyond the run)\n", recFile.c_str(), (unsigned long long)recFromMs);

    if (g_traceAny && g_out != stdout) fflush(g_out);
    if (g_coreLog) fflush(g_coreLog);

    CProcessor* cpu = g_board->GetCPU();
    printf("RESULT stop=\"%s\" ticks=%llu ms=%.3f pc=%s%06o psw=%06o wall=%.2fs speed=x%.1f\n", g_reason.c_str(), (unsigned long long)g_HlTicks,
           g_HlTicks / (double)TICKS_PER_MS, cpu->IsHaltMode() ? "H" : "U", cpu->GetPC(), cpu->GetPSW(), wall,
           wall > 0 ? (g_HlTicks / (double)TICKS_PER_MS / 1000.0) / wall : 0.0);

    if (g_pcCnt) printf("PCCOUNT lo=%06o hi=%06o ticks_in=%llu ticks_all=%llu\n", g_pcLo, g_pcHi, (unsigned long long)g_pcTicks, (unsigned long long)g_HlTicks);

    int exitcode = 0;
    if (g_untilBoot)
    {
        if (g_bootFound)
        {
            printf("BOOTBLOCK found tick=%llu ms=%.3f user_va0->phys=%o\n", (unsigned long long)g_bootTick, g_bootTick / (double)TICKS_PER_MS, g_bootPhys);
            if (!g_bootRef.empty())
            {
                int diff = 0; for (int i = 0; i < 512; i++) if (g_board->GetRAMByteView(g_bootPhys + i) != g_bootRef[i]) diff++;
                printf("BOOTBLOCK compare with reference block: %s (%d of 512 bytes differ)\n", diff == 0 ? "IDENTICAL" : "DIFFERENT", diff);
            }
            else printf("BOOTBLOCK no reference block given: first USER PC=0 with nonzero page 0 accepted\n");
            printf("BOOTBLOCK candidates seen=%u mismatching=%u\n", g_bootCandidates, g_bootMismatches);
            printf("BOOTBLOCK first words:");
            for (int i = 0; i < 8; i++) printf(" %06o", g_board->GetRAMWordView(g_bootPhys + 2 * i));
            printf("\n");
        }
        else { printf("BOOTBLOCK not found within the limit (USER PC=0 candidates=%u, mismatching=%u)\n", g_bootCandidates, g_bootMismatches); exitcode = 2; }
    }
    if (haveBreak && !bpHit && !(g_untilBoot && g_bootFound)) exitcode = 2;
    if (!g_untilIo.empty()) { bool hit = g_reason.compare(0, 8, "until-io") == 0; if (!hit && !g_bootFound) exitcode = 2; }
    if (!g_untilSerial.empty() && g_reason.compare(0, 12, "until-serial") != 0) exitcode = 2;

    if (dumpRegs) PrintRegs();
    if (g_ringN > 0)
    {
        printf("PCRING (oldest first; tick mode pc):\n");
        for (size_t k = 0; k < g_ring.size(); k++)
        {
            const RingEnt& e = g_ring[(g_ringPos + k) % g_ring.size()];
            if (e.tick == 0 && e.pc == 0 && k < g_ring.size() - 1 && g_ringPos == 0 && g_ringFirst) continue;
            printf("PCRING %llu %s %06o\n", (unsigned long long)e.tick, e.halt ? "H" : "U", e.pc);
        }
    }
    for (auto& d : dumps) DoDump(d);
    if (!shotEnd.empty())
    {
        if (SaveScreenshot(shotEnd.c_str())) printf("# screenshot %s at the end\n", shotEnd.c_str());
        else fprintf(stderr, "emuhl: cannot write %s\n", shotEnd.c_str());
    }
    printf("SERIAL bytes sent to 161060: %llu\n", (unsigned long long)g_serialBytes);  // (name kept for old scripts: = transmitted)
    {
        const CUsart8251& u = g_board->GetUsart();
        printf("SERIAL received from host: %llu (queued %llu) overruns=%u mode=%03o command=%03o status=%03o char_clocks=%d\n",
               (unsigned long long)g_serialInBytes, (unsigned long long)g_board->SerialHostQueued(), u.GetOverruns(),
               u.GetMode(), u.GetCommand(), u.PeekStatus(), u.GetCharClocks());
    }
    if (g_serialTcpOn)
    {
        g_serialTcp.Flush();
        printf("SERIAL tcp: connections=%u telnet=%d\n", g_serialTcp.GetConnectionCount(), g_serialTcp.IsTelnet() ? 1 : 0);
        g_serialTcp.Disconnect();
        g_serialTcp.Stop();
    }
    if (g_t16)
    {
        CCardT16* c = g_board->GetCardT16();
        printf("ARGON YM regs:");
        for (int r = 0; r < 16; r++) printf(" %03o", c->Ym().Read(r));
        printf("\nARGON net: online=%d cmd=%d peer=%s in=%llu out=%llu refused=%s\n", c->IsOnline() ? 1 : 0, c->IsCommandMode() ? 1 : 0,
               g_cardNet.GetPeer().c_str(), (unsigned long long)g_cardNet.GetBytesIn(), (unsigned long long)g_cardNet.GetBytesOut(),
               g_cardNet.GetLastRefused().c_str());
    }
    if (g_wav)
    {
        g_board->SetSoundGenCallback(nullptr);
        WavHeader(g_wav, g_wavFrames);
        fclose(g_wav); g_wav = nullptr;
        printf("WAV %s: %llu frames (%.3f s at %d Hz)%s\n", wavFile.c_str(), (unsigned long long)g_wavFrames, g_wavFrames / (double)SOUNDSAMPLERATE, SOUNDSAMPLERATE,
               g_covox ? " +covox" : "");
        if (g_covox) printf("COVOX samples with printer byte != 128: %llu\n", (unsigned long long)g_covoxActive);
    }
    if (stats) PrintStats();

    delete g_board;  // сбрасывает несохранённые данные дискет
    g_board = nullptr;
    CProcessor::Done();
    if (g_out && g_out != stdout) fclose(g_out);
    if (g_coreLog) fclose(g_coreLog);
    if (g_serialOut) fclose(g_serialOut);
    for (auto& w : g_workFiles)
    {
        if (keep) printf("# work copy kept: %s\n", w.c_str());
        else DeleteFileA(w.c_str());
    }
    (void)haveUntil;
    return exitcode;
}
