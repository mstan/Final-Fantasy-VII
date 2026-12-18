/* NTSC-U field encounter counters. The step index advances by two,
 * wrapping through zero. Fraction is the upper three bits. */
#include "mod_plugins.h"
#include "speedrun.h"
#include "gpu.h"
#include <string.h>

void speedrun_sample(SpeedrunSample *out) {
    if (!psx_mod_game_started()) return;
    unsigned mode = psx_mod_read_half(0x8009C560u);
    /* SAVEMENU dispatch 801D3B70/801D4518. State 7 draws New Game and
     * Continue. The input loop accepts the choice only after fade-in (1). */
    out->title = mode == 0 && psx_mod_read_word(0x801D1C2Cu) == 0x27BDFFA8u &&
        psx_mod_read_word(0x801E2CF8u) == 7 && psx_mod_read_word(0x801E3D54u) == 1;
    out->field = mode == 1;
    if (!out->field) return;
    out->field_id = psx_mod_read_half(0x8009A05Cu);
    out->step_id = psx_mod_read_byte(0x8009C540u);
    out->fraction = psx_mod_read_byte(0x8009C6D8u) >> 5;
}

/* Read the same 12px glyphs, white CLUT and proportional advances as the
 * US menu's 80026C5C. Compose on the host so the label never changes game
 * draw lists, VRAM, timing or replay state. No font data is distributed. */
enum { BADGE_W = 136, BADGE_H = 24 };
static uint32_t lettering[BADGE_W * BADGE_H];

static int menu_line(const char *text, int row, uint32_t metrics, const uint16_t *vram) {
    int x = BADGE_W - 1, ink = 0;
    for (const char *c = text; *c; ++c) {
        unsigned m = psx_mod_read_byte(metrics + (unsigned char)*c - 32u);
        x -= (m >> 5) + (m & 31);
    }
    if (x < 0) return 0;
    for (; *text; ++text) {
        unsigned glyph = (unsigned char)*text - 32u;
        unsigned m = psx_mod_read_byte(metrics + glyph);
        x += m >> 5;
        for (int j = 0; j < 12; ++j) {
            unsigned v = 256 + 12 * (glyph / 21) + j;
            for (int i = 0; i < 12 && x + i < BADGE_W; ++i) {
                unsigned u = 12 * (glyph % 21) + i;
                unsigned index = (vram[v*1024 + 896 + u/4] >> (4 * (u%4))) & 15;
                unsigned color = vram[503*1024 + 256 + index];
                if (!color) continue;
                unsigned r = color & 31, g = (color >> 5) & 31, b = (color >> 10) & 31;
                lettering[(row+j)*BADGE_W+x+i] = 0xff000000u |
                    ((r*255/31)<<16) | ((g*255/31)<<8) | (b*255/31);
                ink++;
            }
        }
        x += m & 31;
    }
    return ink;
}

SpeedrunBadge speedrun_title_badge(void) {
    const uint16_t *vram = gpu_get_vram();
    uint32_t metrics = psx_mod_read_word(0x800707C0u);
    if (!vram || metrics < 0x80000000u || metrics > 0x801fff00u) return (SpeedrunBadge){0};
    memset(lettering, 0, sizeof lettering);
    if (!menu_line("v" PSX_RUN_VERSION, 0, metrics, vram) ||
        !menu_line("psxrecomp", 12, metrics, vram)) return (SpeedrunBadge){0};
    return (SpeedrunBadge){lettering, BADGE_W, BADGE_H};
}
