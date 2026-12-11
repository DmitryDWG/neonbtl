# libxmp 4.6.3 в проекте Неон NG (служба PLAY карты T16)

- **Источник:** https://github.com/libxmp/libxmp/releases/download/libxmp-4.6.3/libxmp-4.6.3.tar.gz.
  - SHA-256 архива: `b189a2ff3f3eef0008512e0fb27c2cdc27480bc1066b82590a84d02548fab96d`.
  - Скачан 2026-10-28.
- **Лицензия:** MIT, текст — `LICENSE` (из README дистрибутива). Copyright (C) 1996-2025 Claudio Matsuoka and Hipolito Carraro Jr.
- **Состав:** только файлы облегчённой сборки (libxmp-lite: MOD, S3M, XM, IT) и загрузчик STM.
  - `src/*.c`, `src/loaders/*.c` — список из `src/lite/lite-*.c` дистрибутива, плюс `loaders/stm_load.c`;
  - все заголовки `src/*.h`, `src/loaders/*.h`;
  - `include/xmp.h`.
- **Сборка** — одним файлом `neon-sw/t16-card/src/xmp_all.c`:
  - `LIBXMP_CORE_PLAYER`, `LIBXMP_STATIC`, `LIBXMP_NO_PROWIZARD`, `LIBXMP_NO_DEPACKERS`;
  - одноимённые `static` переименованы макросами: `CAN_READ` в `memio.c`, `fx`/`xlat_fx` в `s3m_load.c` и `stm_load.c`.
  - Тот же файл собирают прошивка (CMake), эмулятор (`emubase/CardT16Xmp.c`) и стенд (`tests/t16card/hostbuild.py`).
  - Куча libxmp — `t16mem_malloc/calloc/realloc/free` (макросы в `xmp_all.c`, ADR-0175): модуль — в PSRAM, буферы — в SRAM.
    Нужны `t16mem.c` и `psheap.c`. Исходники libxmp для этого не правились.

## Правки (помечены `NEON-NG T16` в тексте)
1. **`src/format.h`, `src/format.c`** — загрузчик STM включён и в облегчённую сборку: `NUM_FORMATS` 4 → 5.
2. **`src/loaders/stm_load.c`** — в облегчённой сборке нет ветки внешних файлов сэмплов (`STM_TYPE_SONG`); модуль STM с
   сэмплами внутри читается как обычно.
3. **`src/loaders/common.c`:**
   - `libxmp_test_name()` собирается и в облегчённой сборке — она нужна проверке STM;
   - `#include "xmp.h"` → `"../xmp.h"`.
4. **`src/xmp.h`** — копия `include/xmp.h` рядом с исходниками: так сборка обходится без путей включения.
5. **Маркеры синхронизации службы PLAY** (ADR-0215, t16-channel §19.3): `E8x` в MOD/XM и `S2x` в S3M/IT загрузчики заменяют
   немым эффектом `FX_T16_MARK` (0xD0, `src/effects.h`; параметр — x). Проигрыватель его не исполняет (раньше: `E8x` — панорама,
   `S2x` в S3M — подстройка, в IT — выбрасывался), служба PLAY находит его в паттерне и выдаёт событие `MARK`.
   - `src/loaders/common.c` (`libxmp_decode_protracker_event` — MOD), `src/loaders/xm_load.c`, `src/loaders/s3m_load.c`,
     `src/loaders/it_load.c`.

Для Argon 0.3 микшер при запросе PLAY/WATCH суммирует голоса по исходному каналу, снимает стереопик до общего ограничения и сохраняет общую смесь. Поля контекста находятся в src/common.h, цикл микшера — в src/mixer.c. Публичный xmp_frame_info сохраняет прежний размер. [ADR-0219](../../../../docs/ai/decisions/0219-argon-play-channel-peaks.md).

Проверки — `tests/t16card/test_play.py`: звук службы побайтно равен отрисовке libxmp напрямую для MOD, STM, S3M, XM, IT;
модули с маркерами (`mkmark.py`) звучат побайтно так же, как без них.
