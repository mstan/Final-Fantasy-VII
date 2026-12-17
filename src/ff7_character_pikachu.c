/* Pikachu character feature (package ff7.pikachu). His battle model is not on
 * the FFVII disc: it is converted from the player's own Super Smash Bros. 64
 * ROM and supplied as a verified resource of Mode-2 sectors, which the runtime
 * appends after the mounted disc so the original battle loader reads it with
 * native CD timing. Nothing ROM-derived is shipped. */
#include "ff7_party_game.h"
#include "mod_plugins.h"

enum { MODE2_SECTOR = 2336, USER_DATA = 2048, PORTRAIT_SECTORS = 2 };

/* Rule set: Red XIII's stock row and growth (a quick, light fighter);
 * weapon class 10 has no owned weapons, so his starting weapon stays fixed. */
static const FF7PartyProfile s_pikachu = {
    FF7_PARTY_PIKACHU, 10, 4, 10, 0, 0, 4,
    "battle-model", "portrait", FF7_PARTY_MOTION_UNCHANGED,
    NULL, 0, 0, FF7_PARTY_SOURCE_RESOURCE,
    FF7_PARTY_SOURCE_RESOURCE, 0, "Pikachu",
    /* His fixed Mythril Clip (shared with Red XIII) is drawn as his own. */
    "Pokeball", 0
};

/* The portrait resource is the 2848-byte native-layout TIM packed as two Mode-2
 * sectors: the host copy feeds the PHS/main-menu VRAM uploads, the appended
 * extent feeds the original result and save-preview CD reads. */
static int mount_portrait(void) {
    const uint8_t* bytes = NULL;
    uint64_t size = 0;
    uint8_t tim[FF7_PARTY_PORTRAIT_BYTES];
    uint32_t lba = 0;
    if (!psx_mod_current_resource_bytes("portrait", &bytes, &size) ||
        size != (uint64_t)PORTRAIT_SECTORS * MODE2_SECTOR) return 0;
    for (unsigned s = 0, n = 0; s < PORTRAIT_SECTORS; ++s) {
        /* 8-byte subheader, 2048 user bytes, 280-byte EDC/ECC tail. */
        const uint8_t* user = bytes + (size_t)s * MODE2_SECTOR + 8;
        for (unsigned i = 0; i < USER_DATA && n < sizeof tim; ++i) tim[n++] = user[i];
    }
    return psx_mod_append_disc_extent("portrait", 0, PORTRAIT_SECTORS, &lba) &&
        ff7_party_game_set_portrait(FF7_PARTY_PIKACHU, tim, sizeof tim, lba);
}

static void pikachu_activate(void) {
    const uint8_t* bytes = NULL;
    uint64_t size = 0;
    uint32_t lba = 0;
    if (!psx_mod_current_resource_bytes("battle-model", &bytes, &size) ||
        !size || size % MODE2_SECTOR || size / MODE2_SECTOR > 0x50000u / USER_DATA ||
        !psx_mod_append_disc_extent("battle-model", 0, (uint32_t)(size / MODE2_SECTOR), &lba) ||
        !mount_portrait() ||
        !ff7_party_game_set_battle_extent(FF7_PARTY_PIKACHU, lba,
                                          (uint32_t)(size / MODE2_SECTOR) * USER_DATA) ||
        !ff7_party_game_enable_profile(FF7_PARTY_PIKACHU)) {
        psx_mod_counter_add("ff7.character.pikachu.reject", 1);
        return;
    }
    psx_mod_counter_add("ff7.character.pikachu.enable", 1);
}

PSX_MOD_CONSTRUCTOR(register_ff7_character_pikachu) {
    (void)ff7_party_game_register_profile(&s_pikachu);
    (void)psx_mod_register_activation_plugin("ff7.character.pikachu", pikachu_activate);
}
