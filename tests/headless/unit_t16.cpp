// Модульная проверка модели карты ARGON (emubase/CardT16.cpp, emubase/Ym2149.cpp): регистры окна 161500–161577 по спецификации
// docs/ai/research/t16-card-regs.md, YM2149 (частота тона, шум, огибающая, маски регистров), «виртуальный модем» (AT-команды, +++,
// NO CARRIER) с поддельной сетью. Собирается и запускается из tests/emu_ng/t16.sh (cl, x64). Вывод: PASS/FAIL, итог «UNIT pass= fail=».
#include "stdafx.h"
#include "CardT16.h"
#include <cmath>
#include <string>
#include <vector>
#include <algorithm>
#include <cstring>

static int g_pass = 0, g_fail = 0;
static void Check(bool ok, const char* what) { printf("%s  %s\n", ok ? "PASS" : "FAIL", what); if (ok) g_pass++; else g_fail++; }
void DebugLogFormat(LPCTSTR, ...) {}
void DebugLog(LPCTSTR) {}
void DebugPrint(LPCTSTR) {}
void DebugPrintFormat(LPCTSTR, ...) {}

class FakeNet : public ICardT16Net
{
public:
    std::string host; int port = 0; bool closed = false; bool allow = true;
    bool Connect(const std::string& h, int p) override { host = h; port = p; return allow; }
    void Close() override { closed = true; }
};

static std::string Drain(CCardT16& c)
{
    std::string s;
    while (c.Read(0161510) & CCardT16::NS_RXRDY) s.push_back((char)c.Read(0161512));
    return s;
}
// передача как MOVB на Н1806ВМ2: чтение-модификация-запись (чтение NET_TXD без побочного действия, затем запись)
static void Type(CCardT16& c, const char* t) { for (; *t; t++) { c.Read(0161516); c.Write(0161516, (uint8_t)*t); } }

// частота основного тона по переходам через среднее (YM, канал A)
static double ToneFreq(CYm2149& ym, double seconds, double rate)
{
    int n = (int)(seconds * rate), cross = 0; float prev = 0, l, r; double mean = 0;
    std::vector<float> v(n);
    for (int i = 0; i < n; i++) { ym.Render(1.0 / rate, &l, &r); v[i] = l; mean += l; }
    mean /= n;
    for (int i = 1; i < n; i++) if (v[i - 1] < mean && v[i] >= mean) cross++;
    (void)prev; (void)r;
    return cross / seconds;
}

int main()
{
    // --- регистры окна
    CCardT16 c;
    Check(c.Read(0161520) == 0131 && c.Read(0161522) == 3 && c.Read(0161524) == 037, "ARGON: ID 161520 = 131 ('Y'), VER 161522 = 3, CAPS 161524 = 37 (YM, сеть, порт БК, канал v3, XRXW v3.1)");
    // v2 (T17 2в): порт БК 161514 — протокол AY БК: слово — номер регистра (~w) & 17, байт — данные ~b; чтение — входной порт (0)
    c.Write(0161514, (uint8_t)~7, false);
    c.Write(0161514, (uint8_t)~052, true);
    Check(c.Read(0161500) == 7 && c.Read(0161556) == 052 && c.Read(0161514) == 0,
          "ARGON v2: порт БК 161514 — запись слова ~7 -> YM_ADDR = 7, запись байта ~52 -> YM R7 = 52; чтение — 0 (джойстика нет)");
    c.Write(0161504, 1);
    c.Write(0161526, 0125);
    Check(c.Read(0161526) == 0125, "ARGON: SCRATCH 161526 — запись/чтение");
    c.Write(0161500, 7); c.Write(0161502, 070);
    Check(c.Read(0161500) == 7 && c.Read(0161502) == 070 && c.Read(0161556) == 070, "ARGON: YM_ADDR/YM_DATA = прямой регистр 161540+2·7 (зеркало)");
    c.Write(0161542, 0377);
    Check((c.Read(0161542) & 0377) == 017, "ARGON: YM R1 (грубый тон A) — 4 бита, лишние читаются 0 (D15-D8 — R2, ADR-0180)");
    c.Write(0161504, 1);
    Check(c.Read(0161556) == 0 && c.Read(0161500) == 0, "ARGON: YM_CTRL бит 0 — сброс YM (регистры 0)");
    // --- YM: частоты
    CYm2149 ym; ym.SetClock(1750000.0); ym.SetStereo(CYm2149::STEREO_MONO);
    ym.Write(0, 254); ym.Write(1, 0); ym.Write(7, 076); ym.Write(8, 15);
    double f = ToneFreq(ym, 1.0, 250000.0), fe = 1750000.0 / (16 * 254);
    char buf[200]; sprintf(buf, "YM: тон A, TP = 254, такт 1,75 МГц: %.2f Гц (расчёт clock/(16·TP) = %.2f)", f, fe);
    Check(fabs(f - fe) < 1.0, buf);
    ym.SetClock(1773400.0); f = ToneFreq(ym, 1.0, 250000.0); fe = 1773400.0 / (16 * 254);
    sprintf(buf, "YM: такт 1,7734 МГц (параметр): %.2f Гц (расчёт %.2f)", f, fe);
    Check(fabs(f - fe) < 1.0, buf);
    // громкость: уровень 15 против 7 (1,5 дБ на шаг 32-уровневого ЦАП: 4 бита -> 2n+1)
    float l, r; double a15 = 0, a7 = 0;
    for (int i = 0; i < 50000; i++) { ym.Render(4e-6, &l, &r); a15 = std::max(a15, (double)l); }
    ym.Write(8, 7); for (int i = 0; i < 50000; i++) { ym.Render(4e-6, &l, &r); a7 = std::max(a7, (double)l); }
    sprintf(buf, "YM: амплитуда при громкости 7 / 15 = %.3f (ожидается 10^(-16·1,5/20) = %.3f)", a7 / a15, pow(10.0, -16 * 1.5 / 20));
    Check(fabs(a7 / a15 - pow(10.0, -16 * 1.5 / 20)) < 0.01, buf);
    // огибающая: форма 10 (\/\/), EP = 100: период 2·32·8·100/clock
    ym.SetClock(1750000.0); ym.Write(8, 0x10); ym.Write(7, 077); ym.Write(11, 100); ym.Write(12, 0); ym.Write(13, 10);
    f = ToneFreq(ym, 1.0, 250000.0); fe = 1750000.0 / (2 * 32 * 8 * 100.0);
    sprintf(buf, "YM: огибающая форма 10 (треугольник), EP = 100: %.2f Гц (расчёт clock/(512·EP) = %.2f)", f, fe);
    Check(fabs(f - fe) < 1.0, buf);
    ym.Write(13, 0);  // \___ : один спад и 0
    for (int i = 0; i < 100000; i++) ym.Render(4e-6, &l, &r);
    Check(l == 0.0f, "YM: огибающая форма 0 — после спада уровень 0 (держится)");
    ym.Write(13, 13);  // /‾‾‾
    for (int i = 0; i < 100000; i++) ym.Render(4e-6, &l, &r);
    Check(fabs(l - 1.0f / 3) < 1e-4, "YM: огибающая форма 13 — после подъёма максимум (держится; моно = (A+B+C)/3)");
    // шум: канал A только шум (R7 = 067), NP = 1 — сигнал не постоянный и не периодический тон
    ym.Write(8, 15); ym.Write(7, 067); ym.Write(6, 1);
    int changes = 0; float pl = -1;
    for (int i = 0; i < 25000; i++) { ym.Render(4e-6, &l, &r); if (l != pl) changes++; pl = l; }
    Check(changes > 1000, "YM: шум (R7 = 067, NP = 1) — сигнал меняется");
    // стерео ACB: A слева, B справа, C в центре
    ym.Reset(); ym.SetStereo(CYm2149::STEREO_ACB); ym.Write(7, 077 & ~2); ym.Write(9, 15); ym.Write(2, 100);
    double sl = 0, sr = 0; for (int i = 0; i < 25000; i++) { ym.Render(4e-6, &l, &r); sl += l; sr += r; }
    Check(sr > 0 && sl == 0, "YM: стерео ACB — канал B только справа");
    // --- модем
    FakeNet net; CCardT16 m; m.SetNet(&net);
    Check((m.Read(0161510) & (CCardT16::NS_CMD | CCardT16::NS_TXRDY | CCardT16::NS_DCD)) == (CCardT16::NS_CMD | CCardT16::NS_TXRDY),
          "модем: после включения — командный режим, TXRDY, нет DCD");
    Type(m, "AT\r");
    std::string o = Drain(m);
    Check(o == "AT\r\r\nOK\r\n", "модем: AT -> эхо + OK");
    Type(m, "ATE0\r"); Drain(m); Type(m, "ATI\r"); o = Drain(m);
    Check(o.find("NEON-NG ARGON") != std::string::npos && o.find("OK") != std::string::npos && o.find("ATI") == std::string::npos, "модем: ATE0 (без эха), ATI");
    Type(m, "ATDT127.0.0.1:2323\r");
    Check(net.host == "127.0.0.1" && net.port == 2323 && Drain(m).empty(), "модем: ATDT 127.0.0.1:2323 -> Connect(127.0.0.1, 2323), ответ ждёт соединения");
    m.NetConnected(true);
    Check(Drain(m) == "\r\nCONNECT\r\n" && (m.Read(0161510) & CCardT16::NS_DCD) && !(m.Read(0161510) & CCardT16::NS_CMD), "модем: CONNECT, DCD = 1, режим данных");
    Type(m, "hello"); uint8_t tb[64]; size_t n = m.NetTakeTx(tb, 64);
    Check(n == 5 && memcmp(tb, "hello", 5) == 0, "модем: в режиме данных байты уходят в сеть");
    m.NetReceive((const uint8_t*)"abc", 3);
    Check(m.Read(0161530) == 3 && Drain(m) == "abc", "модем: байты из сети — в приёмник (RXCNT 161530, NET_RXD 161512)");
    m.NetReceive((const uint8_t*)"xy", 2);
    m.Read(0161512); m.Write(0161512, 0);  // MOVB в NET_RXD (чтение-модификация-запись) — чтение снимает байт, запись игнорируется
    Check(Drain(m) == "y" && m.NetTakeTx(tb, 64) == 0, "модем: запись в NET_RXD не передаётся (регистры приёма и передачи раздельные)");
    // +++ с паузами 1 с
    for (int i = 0; i < 60; i++) m.Frame20ms();
    Type(m, "+++");
    for (int i = 0; i < 60; i++) m.Frame20ms();
    Check(Drain(m) == "\r\nOK\r\n" && (m.Read(0161510) & CCardT16::NS_CMD) && m.IsOnline(), "модем: пауза 1 с, «+++», пауза 1 с -> OK, командный режим, соединение держится");
    m.NetTakeTx(tb, 64);
    Type(m, "ATO\r");
    Check(Drain(m) == "\r\nCONNECT\r\n", "модем: ATO -> обратно в режим данных");
    m.NetClosed();
    Check(Drain(m) == "\r\nNO CARRIER\r\n" && !(m.Read(0161510) & CCardT16::NS_DCD), "модем: удалённая сторона закрыла -> NO CARRIER, DCD = 0");
    net.allow = false; Type(m, "ATDT10.0.0.1:23\r");
    Check(Drain(m) == "\r\nNO CARRIER\r\n", "модем: отказ хоста (адрес не разрешён) -> NO CARRIER");
    Type(m, "ATX9Q\r"); Check(Drain(m) == "\r\nOK\r\n", "модем: X/Q и т. п. принимаются (OK)");
    Type(m, "ATY\r"); Check(Drain(m) == "\r\nERROR\r\n", "модем: неизвестная команда -> ERROR");
    // прерывание INT7
    m.Write(0161506, CCardT16::NC_RXIE);   // v2: NET_CTRL 161506
    Check(!m.GetIrq(), "INT7: RXIE, приёмник пуст — нет запроса");
    Type(m, "AT\r");
    Check(m.GetIrq() && (m.Read(0161510) & CCardT16::NS_IRQ), "INT7: RXIE и RXRDY — запрос (NS_IRQ)");
    Drain(m);
    Check(!m.GetIrq(), "INT7: приёмник прочитан — запрос снят");
    m.Write(0161506, CCardT16::NC_TXIE);
    Check(m.GetIrq(), "INT7: TXIE и TXRDY — запрос");
    printf("UNIT pass=%d fail=%d\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
