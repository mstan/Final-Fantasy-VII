/* SCUS-94163 SAVEMENU. Keep the game's packet builder, CRC, menu state
 * machine, overwrite prompts and result handling. Only this overlay's file
 * calls can receive the private handles below. They carry the file identity
 * in guest registers, so a snapshot needs no host-side open-file state. */
#include "cpu_state.h"
#include "ff7_party_projection.h"
#include "memcard.h"
#include "mod_plugins.h"
#include <string.h>

#define CARDS "ff7.instant-cards"
#define COUNT(event) psx_mod_counter_add(CARDS "." event, 1)
enum {
    FILE_BUFFER = 0x801E6F38u, FILE_NAMES = 0x801E2C78u,
    SAVE_CARD = 0x801E37A7u, LOAD_CARD = 0x801E3D8Bu,
    PREVIEWS = 0x801E3864u, PREVIEW_SIZE = 84,
    CARD_FLAGS = 0x801E8F38u, LOAD_ROW = 0x801E3F20u, SAVE_ROW = 0x801E36ACu,
    HANDLE = 0x46460000u
};

static int save_menu(void) {
    /* Recognize both read paths and the entire open/erase/create/reopen
     * sequence before taking ownership of any of its file operations. */
    return psx_mod_game_started() &&
        psx_mod_read_word(0x801D1C2Cu) == 0x27BDFFA8u &&
        psx_mod_read_word(0x801D1DC8u) == 0x0C010AC8u &&
        psx_mod_read_word(0x801D1DFCu) == 0x0C010ACCu &&
        psx_mod_read_word(0x801D1F40u) == 0x27BDFF98u &&
        psx_mod_read_word(0x801D1FC4u) == 0x0C010AC8u &&
        psx_mod_read_word(0x801D1FF8u) == 0x0C010ACCu &&
        psx_mod_read_word(0x801D28A4u) == 0x0C010AE4u &&
        psx_mod_read_word(0x801D2914u) == 0x0C010AC8u &&
        psx_mod_read_word(0x801D294Cu) == 0x0C010AC8u &&
        psx_mod_read_word(0x801D2984u) == 0x0C010AC8u &&
        psx_mod_read_word(0x801D29C0u) == 0x0C010AD0u &&
        psx_mod_read_word(0x801D36C4u) == 0x0C074750u;
}

static void file_name(unsigned row, uint8_t name[20]) {
    memcpy(name, "BASCUS-94163FF7-S01", 20);
    name[17] = (uint8_t)('0' + (row + 1) / 10);
    name[18] = (uint8_t)('0' + (row + 1) % 10);
}

static int match_name(uint32_t addr, const uint8_t name[20]) {
    for (unsigned i = 0; i < 20; ++i)
        if (psx_mod_read_byte(addr + i) != name[i]) return 0;
    return 1;
}

/* The two menus share the same polling and directory functions. Keep BIOS
 * formatting and error handling for absent, unformatted or unusual cards. */
static int menu_operation(CPUState *cpu, uint32_t address) {
    if (!save_menu()) return 0;
    const uint32_t ra = cpu->gpr[31];
    if (address == 0x801D3668u) {
        if (ra != 0x801D07ACu && ra != 0x801D3B0Cu) return 0;
        for (int i = 0; i < 2; ++i)
            if (memcard_is_present(i) && !memcard_block_files_supported(i)) return 0;
        for (int i = 0; i < 2; ++i) {
            uint32_t flags = CARD_FLAGS + 3 * i;
            psx_mod_write_byte(flags, memcard_is_present(i) ? 1 : 0);
            psx_mod_write_byte(flags + 1, 0);
            psx_mod_write_byte(flags + 2, 0);
        }
        cpu->gpr[2] = 0;
        return 1;
    }

    if (ra != 0x801D13CCu && ra != 0x801D47FCu) return 0;
    int card = (int)cpu->gpr[4];
    if (!memcard_block_files_supported(card)) return 0;
    uint32_t mask = 0;
    uint8_t preview[15][FF7_NATIVE_SAVE_HEADER + PREVIEW_SIZE];
    /* Extended parties have a separate preview binding per row. Leave
     * their original preview loop intact, using the fast reads below. */
    const int batch = !memcard_extension_codec_active();
    for (unsigned i = 0; i < 15; ++i) {
        uint8_t name[20];
        file_name(i, name);
        if (!match_name(psx_mod_read_word(FILE_NAMES + 4*i), name)) return 0;
        int found = memcard_read_block_file(card, name, preview[i], batch ? sizeof preview[i] : 0);
        if (found < 0) return 0;
        if (found) mask |= 1u << i;
    }
    if (batch) {
        for (unsigned i = 0; i < 14; ++i)
            if (mask & (1u << i))
                for (unsigned j = 0; j < PREVIEW_SIZE; ++j)
                    psx_mod_write_byte(PREVIEWS + i * PREVIEW_SIZE + j,
                                       preview[i][FF7_NATIVE_SAVE_HEADER + j]);
        /* The normal final iteration finishes the list and plays its cue. */
        psx_mod_write_word(ra == 0x801D13CCu ? SAVE_ROW : LOAD_ROW, 14);
    }
    cpu->gpr[2] = mask;
    COUNT("lists");
    return 1;
}

static int open_file(CPUState *cpu) {
    uint32_t path = cpu->gpr[4];
    uint32_t ra = cpu->gpr[31];
    if (ra != 0x801D1DD0u && ra != 0x801D1FCCu && ra != 0x801D291Cu &&
        ra != 0x801D2954u && ra != 0x801D298Cu) return 0;
    if (psx_mod_read_byte(path) != 'b' || psx_mod_read_byte(path+1) != 'u' ||
        psx_mod_read_byte(path+3) != '0' || psx_mod_read_byte(path+4) != ':') return 0;
    int card = psx_mod_read_byte(path+2) - '0';
    if (!memcard_block_files_supported(card)) return 0;
    unsigned row = 10u * (psx_mod_read_byte(path+22) - '0') +
                   psx_mod_read_byte(path+23) - '0' - 1;
    if (row >= 15) return 0;
    uint8_t name[20];
    file_name(row, name);
    if (!match_name(path+5, name)) return 0;
    int exists = memcard_read_block_file(card, name, NULL, 0);
    if (exists < 0) return 0;
    /* Replacement is staged until write. Create and reopen identify the
     * target without deleting an existing file or exposing an empty one. */
    cpu->gpr[2] = (!exists && cpu->gpr[5] == 1) ? UINT32_MAX :
                  HANDLE | (uint32_t)card << 4 | row;
    return 1;
}

static int card_file(CPUState *cpu, uint32_t address) {
    const uint32_t ra = cpu->gpr[31];
    if (ra < 0x801D1DC0u || ra > 0x801D2A10u || !save_menu() ||
        psx_mod_read_word(ra-8) != (0x0C000000u | ((address >> 2) & 0x03FFFFFFu)))
        return 0;
    if (address == 0x80042B20u) return open_file(cpu);
    const int erase = address == 0x80042B90u;
    const uint32_t fd = cpu->gpr[erase ? 16 : 4];
    if ((fd & ~31u) != HANDLE || (fd & 15) >= 15) return 0;
    if (erase && ra != 0x801D28ACu) return 0;
    if (erase || address == 0x80042B50u) {
        /* SAVEMENU keeps the old handle in s0 across erase and close. */
        cpu->gpr[2] = erase ? 1 : 0;
        return 1;
    }
    const int card = (fd >> 4) & 1;
    uint8_t name[20], packet[MEMCARD_BLOCK_BYTES];
    file_name(fd & 15, name);
    const uint32_t count = cpu->gpr[6];
    cpu->gpr[2] = UINT32_MAX;
    if (address == 0x80042B30u) {
        if (cpu->gpr[5] == FILE_BUFFER &&
            ((ra == 0x801D1E04u && count == 640) ||
             (ra == 0x801D2000u && count == sizeof packet)) &&
            memcard_read_block_file(card, name, packet, count) == 1) {
            for (unsigned i = 0; i < count; ++i) psx_mod_write_byte(FILE_BUFFER+i, packet[i]);
            cpu->gpr[2] = count;
            COUNT("reads");
        } else if (ra == 0x801D2000u) {
            /* The original full-file retry loop increments s1 toward zero. */
            cpu->gpr[17] = UINT32_MAX;
        }
        return 1;
    }
    if (ra != 0x801D29C8u || count != sizeof packet || cpu->gpr[5] != FILE_BUFFER) return 1;
    for (unsigned i = 0; i < count; ++i) packet[i] = psx_mod_read_byte(FILE_BUFFER+i);
    if (packet[0] == 'S' && packet[1] == 'C' && packet[3] == 1 &&
        ff7_native_save_valid(packet+FF7_NATIVE_SAVE_HEADER, FF7_NATIVE_SAVE_BYTES) &&
        memcard_store_block_file(card, name, packet) == 0) {
        cpu->gpr[2] = count;
        COUNT("saves");
    } else {
        cpu->gpr[17] = 1; /* Take the normal error branch without 30 retries. */
        COUNT("failed_saves");
    }
    return 1;
}

static void shorten_wait(CPUState *cpu, uint32_t address) {
    if (!save_menu()) return;
    const uint32_t slot = address < 0x801D2000u ? SAVE_CARD : LOAD_CARD;
    if (memcard_block_files_supported(psx_mod_read_byte(slot))) cpu->gpr[2] = 0;
}

PSX_MOD_CONSTRUCTOR(register_ff7_cards) {
    static const uint32_t files[] = {0x80042B20u,0x80042B30u,0x80042B40u,0x80042B50u,0x80042B90u};
    static const uint32_t waits[] = {0x801D1194u,0x801D1480u,0x801D16FCu,
                                     0x801D4638u,0x801D4788u,0x801D48B4u};
    for (unsigned i = 0; i < sizeof files/sizeof files[0]; ++i)
        (void)psx_mod_register_function_filter_plugin(CARDS, files[i], card_file);
    for (unsigned i = 0; i < sizeof waits/sizeof waits[0]; ++i)
        (void)psx_mod_register_instruction_plugin(CARDS, waits[i],
            i < 3 ? 0xAC2236A4u : 0xAC223F18u, shorten_wait);
    (void)psx_mod_register_function_filter_plugin(CARDS, 0x801D3668u, menu_operation);
    (void)psx_mod_register_function_filter_plugin(CARDS, 0x801D1C2Cu, menu_operation);
}
