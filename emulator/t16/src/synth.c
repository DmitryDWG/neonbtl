/* synth.c -- карта ARGON: синтезатор General MIDI на TinySoundFont и банк SF2, см. synth.h. */
#include "synth.h"
#include <string.h>
#include "t16mem.h"
#include "../third_party/tsf/tsf.h"         /* только объявления; реализация -- tsf_all.c */

static tsf* g_bank;
static synth_bank_info_t g_info;

static uint32_t rd32(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }

static void bank_name(const uint8_t* d, uint32_t size, char* out, unsigned max)   /* RIFF sfbk / LIST INFO / INAM */
{
    uint32_t o = 12;
    out[0] = 0;
    while (o + 8 <= size) {
        uint32_t n = rd32(d + o + 4);
        if (!memcmp(d + o, "LIST", 4) && o + 12 <= size && !memcmp(d + o + 8, "INFO", 4)) {
            uint32_t q = o + 12, e = o + 8 + n;
            if (e > size) e = size;
            while (q + 8 <= e) {
                uint32_t m = rd32(d + q + 4);
                if (!memcmp(d + q, "INAM", 4)) {
                    unsigned i;
                    for (i = 0; i + 1 < max && i < m && q + 8 + i < e && d[q + 8 + i]; i++) out[i] = (char)d[q + 8 + i];
                    out[i] = 0;
                    return;
                }
                q += 8 + m + (m & 1);
            }
            return;
        }
        o += 8 + n + (n & 1);
    }
}

uint32_t synth_crc32(const void* p, uint32_t n)
{
    static uint32_t tab[256];
    const uint8_t* d = (const uint8_t*)p;
    uint32_t c = 0xFFFFFFFFu;
    if (!tab[1]) {
        uint32_t i, k, v;
        for (i = 0; i < 256; i++) {
            for (v = i, k = 0; k < 8; k++) v = (v >> 1) ^ (0xEDB88320u & (0u - (v & 1u)));
            tab[i] = v;
        }
    }
    while (n--) c = tab[(c ^ *d++) & 0xFFu] ^ (c >> 8);
    return ~c;
}

int synth_bank_image(const uint8_t* img, uint32_t max, const uint8_t** sf2, uint32_t* size)
{
    uint32_t n;
    if (max < BANK_HDR + 12 || memcmp(img, "T16BANK1", 8))
        return 0;
    n = rd32(img + 8);
    if (n < 12 || n > max - BANK_HDR || synth_crc32(img + BANK_HDR, n) != rd32(img + 12))
        return 0;
    *sf2 = img + BANK_HDR;
    *size = n;
    return 1;
}

int synth_bank_load(const void* sf2, uint32_t size, int source)
{
    int s;
    if (g_bank) { tsf_close(g_bank); g_bank = 0; }
    memset(&g_info, 0, sizeof(g_info));
    if (!sf2 || size < 12 || memcmp(sf2, "RIFF", 4) || memcmp((const uint8_t*)sf2 + 8, "sfbk", 4))
        return 0;
    s = t16mem_big(1);                      /* пресеты и зоны -- в большую область (PSRAM): нужны только при нажатии ноты */
    g_bank = tsf_load_memory(sf2, (int)size);
    t16mem_big(s);
    if (!g_bank)
        return 0;
    g_info.source = (uint8_t)source;
    g_info.presets = (uint16_t)tsf_get_presetcount(g_bank);
    g_info.size = size;
    bank_name((const uint8_t*)sf2, size, g_info.name, sizeof(g_info.name));
    return 1;
}

const synth_bank_info_t* synth_bank_info(void) { return &g_info; }

void synth_gm_reset(void* s, int hard)
{
    tsf* f = (tsf*)s;
    int ch;
    if (hard) tsf_neon_kill_all(f);
    tsf_reset(f);                           /* голоса -- быстрое отпускание, каналы -- заново */
    for (ch = 0; ch < 16; ch++)
        tsf_channel_set_presetnumber(f, ch, 0, ch == 9);
}

void* synth_new(void)
{
    tsf* f;
    if (!g_bank)
        return 0;
    f = tsf_copy(g_bank);
    if (!f)
        return 0;
    tsf_set_output(f, TSF_STEREO_INTERLEAVED, SYNTH_RATE, 0.0f);
    if (!tsf_set_max_voices(f, SYNTH_VOICES)) { tsf_close(f); return 0; }
    synth_gm_reset(f, 1);
    return f;
}

void synth_free(void* s) { if (s) tsf_close((tsf*)s); }

void synth_event(void* s, uint8_t status, uint8_t d1, uint8_t d2)
{
    tsf* f = (tsf*)s;
    int ch = status & 15;
    switch (status & 0xF0) {
    case 0x80: tsf_channel_note_off(f, ch, d1); break;
    case 0x90:
        if (d2) tsf_channel_note_on(f, ch, d1, d2 / 127.0f);
        else tsf_channel_note_off(f, ch, d1);
        break;
    case 0xB0: tsf_channel_midi_control(f, ch, d1, d2); break;
    case 0xC0: tsf_channel_set_presetnumber(f, ch, d1, ch == 9); break;
    case 0xE0: tsf_channel_set_pitchwheel(f, ch, d1 | (d2 << 7)); break;
    default: break;                         /* давление клавиш и канала -- не поддержаны TSF */
    }
}

void synth_render(void* s, int16_t* lr, int frames) { tsf_render_short((tsf*)s, lr, frames, 0); }
int synth_voices(void* s) { return tsf_active_voice_count((tsf*)s); }
void synth_volume(void* s, unsigned vol) { tsf_set_volume((tsf*)s, vol / 100.0f); }
void synth_channel_off(void* s, int ch) { tsf_channel_sounds_off_all((tsf*)s, ch); }
