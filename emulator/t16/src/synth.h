/* synth.h -- карта ARGON: синтезатор General MIDI (TinySoundFont, MIT, third_party/tsf; ADR-0176) и банк звуков SF2.
 * Один банк на карту: из flash (UF2 владельца, tools/mkbank.py) или встроенный «ARGON mini GM» (bank_min.h, tools/mksf2.py).
 * Сэмплы читаются прямо из образа SF2 (правка TSF_NEON_INPLACE), разбор банка (пресеты, зоны) -- в большой области t16mem.
 * Каждый пользователь (PLAY -- MIDI-файлы, служба MIDI) берёт свою копию синтезатора: synth_new() -- общий банк, свои голоса.
 * Переносимый C: прошивка (ядро 0), эмулятор, стенд. */
#ifndef T16_SYNTH_H
#define T16_SYNTH_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    SYNTH_RATE = 48000,
    SYNTH_VOICES = 32,                      /* наибольшая полифония копии (голоса -- в SRAM) */
    SYNTH_BLOCK = 64,                       /* кадров между событиями (TSF_RENDER_EFFECTSAMPLEBLOCK) */
    BANK_SRC_NONE = 0, BANK_SRC_BUILTIN = 1, BANK_SRC_FLASH = 2, BANK_SRC_FILE = 3
};

typedef struct synth_bank_info {
    uint8_t source;                         /* BANK_SRC_* */
    uint16_t presets;
    uint32_t size;                          /* байт образа SF2 */
    char name[48];                          /* INFO/INAM банка */
} synth_bank_info_t;

/* Банк во flash карты (UF2 владельца, tools/mkbank.py): заголовок BANK_HDR байт -- "T16BANK1", размер SF2 (4), CRC-32 SF2 (4,
 * как zlib), имя (48); сразу за ним -- SF2. Прошивка ищет его по адресу BANK_FLASH_OFFSET от начала flash. */
#define BANK_HDR 256u
#define BANK_FLASH_OFFSET 0x400000u            /* 4 МБ: ниже -- прошивка и t16bench, выше -- до сектора настроек */
int synth_bank_image(const uint8_t* img, uint32_t max, const uint8_t** sf2, uint32_t* size);   /* 1 -- заголовок и CRC верны */
uint32_t synth_crc32(const void* p, uint32_t n);
int synth_bank_load(const void* sf2, uint32_t size, int source);  /* 1 -- банк разобран; прежний закрывается */
const synth_bank_info_t* synth_bank_info(void);
void* synth_new(void);                      /* копия синтезатора (tsf*): 48 кГц стерео, голоса SYNTH_VOICES, GM; 0 -- нет банка */
void synth_free(void* s);
void synth_gm_reset(void* s, int hard);     /* контроллеры, программы 0, канал 10 -- ударные; звуки: hard -- сразу (начало файла,
                                               перемотка, сброс карты), иначе -- быстрое отпускание без щелчка (RESET, SysEx) */
void synth_event(void* s, uint8_t status, uint8_t d1, uint8_t d2);   /* сообщение канала MIDI (8x..Ex) */
void synth_render(void* s, int16_t* lr, int frames);                  /* frames кадров L, R */
int synth_voices(void* s);                  /* звучащих голосов */
void synth_render_peaks(void* s, int16_t* lr, uint8_t* peaks); /* SYNTH_BLOCK; max into peaks[16] */
void synth_volume(void* s, unsigned vol);   /* 0..100 */
void synth_channel_off(void* s, int ch);    /* канал замолчать сразу (MUTE) */

#ifdef __cplusplus
}
#endif
#endif
