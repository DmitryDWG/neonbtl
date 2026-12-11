# Переносимый код Argon

Здесь находятся только зависимости эмулятора из `neon-sw/t16-card/` проекта «Неон NG» на 2026-12-11: канал и службы, микшер, синтезатор, встроенный банк и необходимые файлы libxmp/TinySoundFont/TinyMidiLoader. `SOURCES.tsv` содержит относительные исходные пути и SHA-256 копий.

`CardT16Chan.cpp`, `CardT16Xmp.c`, `CardT16Tsf.c` собирают эти файлы непосредственно в эмулятор. Обращения к оборудованию реализованы хостовой частью `CardT16.cpp`/`CardT16Net.cpp`; прошивка RP2350 и Pico SDK здесь не собираются.

Код служб проекта включён как часть производной работы NeonBTL под LGPL v3. Лицензии внешних библиотек сохранены в `third_party/libxmp/LICENSE` и `third_party/tsf/LICENSE`. Описание локальных изменений libxmp — `third_party/libxmp/README-NEON.md`.
