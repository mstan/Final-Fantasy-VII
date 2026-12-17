/* Sephiroth character feature (package ff7.sephiroth). The shared
 * expanded-party engine (ff7.party-gameplay) supplies every adapter; this
 * plugin only publishes his profile for the session. */
#include "ff7_party_game.h"
#include "ff7_party_limit.h"
#include "mod_plugins.h"

static const FF7PartyProfile s_sephiroth = {
    FF7_PARTY_SEPHIROTH, 10, 7, 10, 0, 0, 0,
    "ENEMY6/SEFIROS.LZS", "MENU/PCEFI.TIM", FF7_PARTY_MOTION_SEPHIROTH,
    "FIELD/NIVL", 3, FF7_LIMIT_SEPHIROTH, FF7_PARTY_SOURCE_DISC,
    FF7_PARTY_SOURCE_DISC, 0x6800bc48u, NULL /* keeps the template name */,
    NULL, /* stock weapon names */
    3 /* Fresh records start three levels above Cloud. */
};

static void sephiroth_activate(void) {
    psx_mod_counter_add(ff7_party_game_enable_profile(FF7_PARTY_SEPHIROTH) ?
                        "ff7.character.sephiroth.enable" : "ff7.character.sephiroth.reject", 1);
}

PSX_MOD_CONSTRUCTOR(register_ff7_character_sephiroth) {
    (void)ff7_party_game_register_profile(&s_sephiroth);
    (void)psx_mod_register_activation_plugin("ff7.character.sephiroth", sephiroth_activate);
}
