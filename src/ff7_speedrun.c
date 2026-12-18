/* NTSC-U field encounter counters. The step index advances by two,
 * wrapping through zero. Fraction is the upper three bits. */
#include "mod_plugins.h"
#include "speedrun.h"

void speedrun_sample(SpeedrunSample *out) {
    if (!psx_mod_game_started()) return;
    unsigned mode = psx_mod_read_half(0x8009C560u);
    out->title = mode == 0 && psx_mod_read_word(0x801D1C2Cu) == 0x27BDFFA8u;
    out->field = mode == 1;
    if (!out->field) return;
    out->field_id = psx_mod_read_half(0x8009A05Cu);
    out->step_id = psx_mod_read_byte(0x8009C540u);
    out->fraction = psx_mod_read_byte(0x8009C6D8u) >> 5;
}
