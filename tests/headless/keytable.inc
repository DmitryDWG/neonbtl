// keytable.inc -- таблица "код клавиши Windows (VK) -> код матрицы клавиатуры Союз-Неон" (раскладка LAT).
// Источник: reference/emulation/neonbtl/emulator/ScreenView.cpp, массив arrPcscan2VscanLat[256]
// (в исходнике индекс = VK-код; значение = (строка << 8) | маска_бита; строка 0..7, маска 1..0200).
// Скопировано без изменений значений, кроме VK 0x14 (Caps Lock) = 0x401 (ФИКС) — как в ScreenView.cpp форка; NOKEY = 0. Файл подключается из main.cpp.
#define NOKEY 0
static const uint16_t kVk2Vscan[256] =
{
    /*         0      1      2      3      4      5      6      7      8      9      a      b      c      d      e      f  */
    /*0*/    NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, 0x503, 0x180, NOKEY, NOKEY, NOKEY, 0x608, 0x780, NOKEY,
    /*1*/    NOKEY, NOKEY, NOKEY, NOKEY, 0x401, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, 0x080, NOKEY, NOKEY, NOKEY, NOKEY,
    /*2*/    0x408, NOKEY, NOKEY, NOKEY, NOKEY, 0x420, 0x610, 0x508, 0x510, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY,
    /*3*/    0x720, 0x102, 0x104, 0x103, 0x008, 0x110, 0x105, 0x020, 0x006, 0x706, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY,
    /*4*/    NOKEY, 0x303, 0x320, 0x202, 0x206, 0x108, 0x201, 0x205, 0x620, 0x308, 0x101, 0x203, 0x220, 0x403, 0x210, 0x305,
    /*5*/    0x208, 0x301, 0x310, 0x404, 0x410, 0x204, 0x506, 0x304, 0x405, 0x302, 0x606, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY,
    /*6*/    0x580, 0x501, 0x601, 0x701, 0x502, 0x602, 0x702, 0x540, 0x640, 0x740, NOKEY, 0x504, NOKEY, 0x140, 0x680, NOKEY,
    /*7*/    0x002, 0x004, 0x003, 0x010, 0x005, 0x703, 0x603, 0x604, NOKEY, NOKEY, 0x704, 0x240, NOKEY, NOKEY, NOKEY, NOKEY,
    /*8*/    NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY,
    /*9*/    NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY,
    /*a*/    0x440, 0x480, 0x280, 0x380, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY,
    /*b*/    NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, 0x708, 0x705, 0x406, 0x605, 0x505, 0x710,
    /*c*/    0x001, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY,
    /*d*/    NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, 0x120, 0x520, 0x106, 0x306, NOKEY,
    /*e*/    NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY,
    /*f*/    NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY, NOKEY,
};
