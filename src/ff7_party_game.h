#ifndef FF7_PARTY_GAME_H
#define FF7_PARTY_GAME_H

#include "ff7_party.h"

enum { FF7_PARTY_GUEST_FIRST = 11, FF7_PARTY_GUEST_EMPTY = 255,
       FF7_PARTY_MOTION_UNCHANGED = 0, FF7_PARTY_MOTION_SEPHIROTH = 1,
       FF7_PARTY_SOURCE_DISC = 0, FF7_PARTY_SOURCE_RESOURCE = 1,
       FF7_PARTY_PORTRAIT_BYTES = 2848, FF7_PARTY_NAME_CHARS = 11,
       FF7_PARTY_WEAPON_NAME_CHARS = 23 };

/* Immutable asset/rule descriptors, registered before activation. Canonical
 * identities are persistent; guest proxies are session-local storage handles.
 * presentation/compatibility/growth select a stock rule set, never a record.
 * Distinct added members may share a rule set while owning different assets,
 * stats, equipment, materia and progress. Future asset/animation/limit adapters
 * extend this descriptor rather than borrowing a native character's storage.
 * Descriptors and strings must have static lifetime. */
typedef struct FF7PartyProfile {
    uint16_t identity;
    uint8_t presentation;
    uint8_t kernel_template_row;
    uint8_t weapon_compatibility;
    uint8_t armor_compatibility;
    uint8_t accessory_compatibility;
    uint8_t growth_identity;
    const char* battle_model; /* Disc path, or resource id (battle_source). */
    const char* portrait;
    uint8_t motion_policy; /* Asset-format adapter; independent of identity. */
    const char* field_source; /* Optional original DAT/BSX stem, e.g. FIELD/NIVL. */
    uint8_t field_model_index; /* Asset index only; never a script entity ID. */
    uint8_t limit_policy; /* Independent move/progression policy; zero unchanged. */
    /* FF7_PARTY_SOURCE_RESOURCE: battle_model names a verified resource of the
     * character's own feature, mounted with ff7_party_game_set_battle_extent. */
    uint8_t battle_source;
    /* portrait names a disc TIM, or (FF7_PARTY_SOURCE_RESOURCE) a verified
     * resource of the character's own feature supplied with
     * ff7_party_game_set_portrait. Either way it is a 2848-byte native-layout
     * TIM: 8bpp, 256x1 CLUT at 20, 24x48-halfword image at 544. */
    uint8_t portrait_source;
    uint32_t portrait_crc; /* CRC-32 of a disc TIM; zero = resource (pinned by sha256). */
    /* Printable ASCII, at most FF7_PARTY_NAME_CHARS. Stored FF7-encoded in the
     * template-derived record of a FRESH member only; saved records keep theirs.
     * NULL keeps the KERNEL template's name. */
    const char* name;
    /* Printable ASCII, at most FF7_PARTY_WEAPON_NAME_CHARS. The name every menu
     * draws for THIS member's equipped weapon (Equip, Status, Materia, PHS
     * panels), whatever item is equipped; the shared KERNEL item and its name
     * everywhere else (inventory, shops, other members) stay stock. Display
     * only: never written to a record or save. NULL draws the stock name. */
    const char* weapon_name;
    uint8_t initial_level_offset; /* Zero retains the fresh kernel template. */
} FF7PartyProfile;

/* Profiles form a static catalog, registered from constructors. A character
 * is available only in sessions where its own feature activated: its trusted
 * activation callback calls ff7_party_game_enable_profile (and, for resource
 * models, ff7_party_game_set_battle_extent). Activation order is irrelevant;
 * the engine fixes the session's set on its first profile query. */
int ff7_party_game_register_profile(const FF7PartyProfile* profile);
int ff7_party_game_enable_profile(uint16_t identity);
/* Stable catalog slot (0..15) of a registered profile for this process, and the
 * enabled profile in a slot. Host caches keyed by roster position go stale when
 * a restored save orders members differently; key them by slot instead. */
int ff7_party_game_profile_slot(const FF7PartyProfile* profile);
const FF7PartyProfile* ff7_party_game_profile_at(unsigned slot);
int ff7_party_game_set_battle_extent(uint16_t identity, uint32_t lba, uint32_t bytes);
/* Resource portrait of an enabled-by-this-session profile: the exact TIM bytes
 * (copied) and the Mode-2 extent (appended after the disc) the original result
 * and save screens read. Call from the character's activation callback only. */
int ff7_party_game_set_portrait(uint16_t identity, const uint8_t* tim, uint32_t bytes,
                                uint32_t lba);
/* Validated native-layout TIM of an enabled profile (disc: read + CRC; resource:
 * the copy given to set_portrait) and its CD extent (lba, exact TIM bytes). */
int ff7_party_game_portrait_tim(const FF7PartyProfile* profile, uint8_t out[FF7_PARTY_PORTRAIT_BYTES]);
int ff7_party_game_portrait_extent(const FF7PartyProfile* profile, uint32_t* lba, uint32_t* bytes);
/* Native CD extent of an enabled profile's battle model (bytes rounded to whole
 * sectors by the caller). Disc paths resolve against the mounted disc. */
int ff7_party_game_battle_extent(const FF7PartyProfile* profile,
                                 uint32_t* lba, uint32_t* bytes);
const FF7PartyProfile* ff7_party_game_profile(uint8_t guest);
int ff7_party_game_ready(void);
unsigned ff7_party_game_extra_count(void);
uint8_t ff7_party_game_extra_guest(unsigned index);
uint16_t ff7_party_game_identity(uint8_t guest);
uint8_t ff7_party_game_guest_id(uint16_t identity);
uint32_t ff7_party_game_record(uint8_t guest);
uint8_t ff7_party_game_presentation(uint8_t guest);
int ff7_party_game_is_extra(uint8_t guest);
int ff7_party_game_select(unsigned slot, uint16_t identity);
/* Read all three bytes after a native PHS swap; do not serialize its two
 * intermediate stores as independent party selections. */
void ff7_party_game_observe_active(void);

/* Emulation-thread save lifecycle API. Guest enhancement RAM is the authority;
 * ordinary guest writes to extra records are included in snapshots/rewind.
 * Load validates everything before publishing records or live party bytes.
 * fallback contains only native guest IDs/255 for a standard-save projection.
 * Unknown profile IDs are refused, retaining the previous state. */
FF7PartyResult ff7_party_game_snapshot(FF7PartyState* out);
FF7PartyResult ff7_party_game_load(const FF7PartyState* state,
                                 const uint8_t fallback[3]);
int ff7_party_game_fallback(uint8_t out[3]);
/* Restore a saved roster, adding a fresh record for each character enabled
 * this session that the save does not contain. */
FF7PartyResult ff7_party_game_restore(const FF7PartyState* saved,
                                    const uint8_t fallback[3]);
/* Fresh templates for a new game or an ordinary native save. This resets
 * added progress explicitly rather than retaining a previous session's data. */
int ff7_party_game_initialize(const uint8_t fallback[3]);

/* Shared menu/battle instruction adapters. Alias scratch contains the proxy,
 * not a forged native index; final 132-byte stride hooks replace its offset.
 * Native alias entries and records remain unchanged. */
uint32_t ff7_party_game_alias_word(uint8_t guest);
uint32_t ff7_party_game_record_offset(uint8_t guest);

#endif
