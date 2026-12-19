/* ff7_mods.c — game-owned trusted mod plugins for Final Fantasy VII.
 *
 * Widescreen is MOD-OWNED on PSX: the runtime hardcodes ws_offered = false and
 * resets view expansion after every config source, so neither
 * game.toml nor a stale settings.toml can engage it. The only thing that can
 * is a trusted activation callback, which runs after the launcher's final
 * mod-plan commit and before renderer/window initialization — exactly the
 * window in which a display aspect can still be chosen.
 *
 * See psxrecomp/docs/MOD_PACKAGES.md ("Trusted static plugins") and
 * runtime/include/mod_plugins.h.
 */

#include "mod_plugins.h"
#include "cpu_state.h"

/* Generated from symbols.toml by tools/sync_symbols.py. Quote-include by
 * relative path on purpose: runtime.cmake deliberately keeps the repo root
 * off -I so a case-insensitive filesystem cannot resolve #include <version>
 * to the VERSION pin file. */
#include "../psx_symbols.h"

#include <stdio.h>
#include <string.h>

/* Must match mods/preloaded/packages/ff7.enhancements/<version>/manifest.toml.
 * psx_mod_option_value() resolves by id because registration is by plugin id
 * alone and the callback carries no package/feature context. */
#define FF7_MOD_PACKAGE "ff7.enhancements"
#define FF7_MOD_WIDESCREEN_FEATURE "widescreen"

/* FIELD.BIN shares its load address with other overlays. Only its tile
 * builder and packet producer own this view. The DAT's camera limits can
 * differ from the edges of the painted tiles. Read the effective map in
 * RAM so a replacement map can supply its own extent. */
static struct {
    uint32_t tiles;
    int left, right;
    int active, shutter;
} field_view;

static int field_overlay(void) {
    return psx_mod_game_started() &&
           psx_mod_read_word(0x800A364Cu) == 0x27BDFFA8u &&
           psx_mod_read_word(0x800A3764u) == 0x2482FEB0u &&
           psx_mod_read_word(0x800A3858u) == 0x2482FEB0u &&
           psx_mod_read_word(0x800A5634u) == 0xA4221A48u;
}

static int field_pointer(uint32_t p) {
    return !(p & 3u) && p >= 0x80114FE4u && p <= 0x801FFFF0u;
}

static void field_measure(uint32_t tiles) {
    int left = 32767, right = -32768;
    field_view.tiles = tiles;
    field_view.left = field_view.right = 0;
    if (!field_pointer(tiles)) return;
    /* Four offsets bound two streams of 16x16 sprites, separated by
     * draw-mode words. A row list precedes the first sprite. */
    uint32_t offsets[4];
    for (int i = 0; i < 4; ++i) {
        uint32_t off = psx_mod_read_word(tiles + 4u * i);
        if ((off & 1u) || off < 16 || off > 0x80200000u - tiles ||
            (i && off < offsets[i-1])) return;
        offsets[i] = off;
    }
    for (int layer = 0; layer < 2; ++layer) {
        unsigned stride = layer ? 14 : 8;
        uint32_t begin = offsets[2 * layer], end = offsets[2 * layer + 1];
        if ((end - begin) % stride) return;
        for (uint32_t off = begin; off < end; off += stride) {
            int x = (int16_t)psx_mod_read_half(tiles + off);
            if (x < left) left = x;
            if (x + 16 > right) right = x + 16;
        }
    }
    if (right > left) {
        field_view.left = left;
        field_view.right = right;
    }
}

static void field_reset(void) {
    field_view.tiles = 0;
    field_view.active = 0;
    if (field_view.shutter) psx_mod_set_widescreen_shutter(65536);
    field_view.shutter = 0;
    psx_mod_set_widescreen_view_reveal(0, 0, 0);
}

static void field_leave(void) {
    /* The swirl starts in FIELD and continues while BATTLE replaces
     * it. The effect samples only the old 320-column framebuffer. Close
     * the side shutters across that handoff, before any camera motion. */
    int field = field_overlay();
    int battle = psx_mod_game_started() && psx_mod_read_half(0x8009C560u) == 2;
    int ready = battle && psx_mod_read_word(0x800D2538u) == 0x3C02800Fu &&
                psx_mod_read_word(0x800D253Cu) == 0x8C4201DCu &&
                psx_mod_read_word(0x800B3954u) == 0xA0226F64u;
    int swirl = (field && psx_mod_read_byte(0x8009ABF5u) == 2) ||
                (battle && (ready ? psx_mod_read_byte(0x80166F64u) == 0 :
                                     field_view.shutter || field));
    if (field_view.active && (!field || swirl)) {
        field_view.active = 0;
        field_view.tiles = 0;
        psx_mod_set_widescreen_view_reveal(0, 0, 0);
    }
    if (swirl != field_view.shutter) {
        psx_mod_set_widescreen_shutter(swirl ? 0 : 65536);
        field_view.shutter = swirl;
    }
}

static void field_submit(struct CPUState *cpu, uint32_t pc) {
    (void)cpu;
    if (!field_overlay()) return;
    if ((pc & 0x1FFFFFFFu) == 0xA3020u) {
        /* A new field can reuse the previous DAT's exact addresses. */
        field_view.tiles = 0;
        return;
    }
    uint32_t slot = psx_mod_read_word(0x8009D848u);
    uint32_t tiles = field_pointer(slot) ? psx_mod_read_word(slot) : 0;
    if (!tiles || tiles != field_view.tiles) field_measure(tiles);
    /* The tile loop compares X to the exclusive right edge, including
     * camera shake. Preserve the guest camera and its 320-pixel viewport. */
    int end = (int16_t)psx_mod_read_half(0x80071A48u);
    int left = end - 320 - field_view.left;
    int right = field_view.right - end;
    if (field_view.right <= field_view.left) left = right = 0;
    psx_mod_set_widescreen_view_reveal(1, left, right);
    field_view.active = 1;
}

/* Scrolling layers keep their own cyclic X coordinate. Do not let the
 * 320-wide wrap move a visible edge tile to the far side of a large map.
 * Short periods need the same tile twice, so retain the original phase
 * and tag only the packets FIELD actually links into its ordering table. */
static void field_parallax(struct CPUState *cpu, uint32_t pc) {
    if (!field_view.active || !field_overlay()) return;
    const int margin = psx_mod_widescreen_view_x_margin();
    if (margin <= 0) return;
    const unsigned site = pc & 0x1FFFFFFFu;
    const int layer4 = site >= 0xA3EA8u;
    uint32_t hdr = psx_mod_read_word(0x800716C4u);
    if (!field_pointer(hdr) || hdr > 0x801FFFE0u) return;
    int width = psx_mod_read_half(hdr + (layer4 ? 0x1Cu : 0x18u));
    if (width < 352 || width > 4096) return;
    if (site == 0xA3B30u || site == 0xA3EA8u) {
        int x = (int16_t)cpu->gpr[4];
        int end = (int16_t)cpu->gpr[3];
        if (width >= 352 + 2 * margin && x > end - 352 - margin && x < end + margin &&
            (x <= end - 352 || x >= end) &&
            psx_mod_read_word(pc + 0x14u) == 0x1440000Fu) {
            /* v1 is the temporary end for the two comparisons only.
             * The in-window branch immediately replaces it with an index. */
            cpu->gpr[3] = (uint32_t)(x + 160);
        }
    } else if (width < 352 + 2 * margin) {
        uint32_t packet = cpu->gpr[layer4 ? 4 : 5];
        if ((packet & 0x1FFFFFFFu) <= 0x1FFFECu &&
            psx_mod_read_word(packet + 16u) == 0x00200020u)
            psx_mod_tag_widescreen_repeat_rect(packet, width);
    }
}

/* BATTLE.X rejects a face when every projected X is negative or every X
 * is at least 320. Its two triangle/quad pairs test a temporary copy of
 * the first X in v0 before consulting the other vertices. For a face that
 * only the wider view can see, pass that first test with an in-range
 * temporary. The original SXY words, winding, depth and Y tests survive. */
static void battle_x_test(struct CPUState *cpu, uint32_t address) {
    unsigned count;
    switch (address & 0x1FFFFFFFu) {
    case 0xD32B8u: case 0xD8308u: count = 3; break;
    case 0xD3358u: case 0xD83A8u: count = 4; break;
    default: return;
    }
    int min = (int16_t)cpu->gpr[8], max = min;
    if (min >= 0 && min < 320) return;
    for (unsigned i = 1; i < count; ++i) {
        int x = (int16_t)cpu->gpr[8+i];
        if (x < min) min = x;
        if (x > max) max = x;
    }
    if (max >= 0 && min < 320) return;
    const int margin = psx_mod_widescreen_view_x_margin();
    if (margin <= 0 || max < -margin || min >= 320 + margin) return;

    /* Guard the two comparison chains and the branch to the Y test.
     * These addresses are reused by other overlays. */
    if (psx_mod_read_word(address - 4u) != 0x00081400u ||
        psx_mod_read_word(address + 4u) != 0x3C030140u ||
        psx_mod_read_word(address + 8u) != 0x0043102Au ||
        psx_mod_read_word(address + 12u) != (count == 3 ? 0x14400010u : 0x14400015u) ||
        psx_mod_read_word(address + (count == 3 ? 0x50u : 0x64u)) !=
            (count == 3 ? 0x0500000Au : 0x0500000Cu)) return;
    cpu->gpr[2] = 0;
}

static void ff7_enable_widescreen(void) {
    field_reset();
    char mode[32];
    /* A 0 return means the plan is not committed or the ids did not resolve.
     * Treat that as "use the manifest default" rather than reading an empty
     * string as a selection. */
    if (!psx_mod_option_value(FF7_MOD_PACKAGE, FF7_MOD_WIDESCREEN_FEATURE,
                              "mode", mode, (uint32_t)sizeof(mode))) {
        mode[0] = '\0';
    }

    char edges[24];
    psx_mod_set_widescreen_edge_stretch(
        psx_mod_option_value(FF7_MOD_PACKAGE, FF7_MOD_WIDESCREEN_FEATURE,
                             "edges", edges, (uint32_t)sizeof(edges)) &&
        strcmp(edges, "stretch") == 0);

    /* Select the fixed aspect FIRST in both modes. It is what shapes the
     * initial game window, and adaptive only takes over once that window
     * exists and the player resizes it — so skipping this step would open
     * adaptive at the base ratio and snap wide on the first resize. Note the ordering
     * also matters internally: psx_mod_set_fixed_display_aspect() clears the
     * adaptive flag, so it cannot come second. */
    (void)psx_mod_set_fixed_display_aspect(16, 9);

    if (!mode[0] || strcmp(mode, "adaptive") == 0) {
        /* 16:9 is the opening size only. The field bounds provide the
         * available reveal and the renderer limits the surface to fit. */
        (void)psx_mod_set_adaptive_display_aspect(0, 0);
    }
}

/* ---------------------------------------------------------------------------
 * Hook trace — the instrument that turns a "contextual" name into a confirmed
 * one.
 *
 * symbols.toml carries ~580 function names imported from the ff7-decomp symbol
 * map. Per recomp-ai-rules/LICENSING.md §5 those are tagged status =
 * "contextual": evidence-backed, but UNVERIFIED BY US, and a contextual name
 * must never be cited as evidence. This feature is how you discharge that —
 * enable it, do the thing the name claims to describe, and see whether the call
 * actually fires.
 *
 * It is READ-ONLY. It calls no psx_mod_write_*, changes no guest state, and
 * alters no timing beyond the host-side printf. Nothing here breaks
 * faithfulness, so it needs no ENHANCEMENTS.md policy decision.
 *
 * The hook set is not written out here. It is generated into psx_symbols.h from
 * every symbols.toml entry with hook = true, so adding a hook is a one-line
 * edit to the map — never a hex address typed into C
 * (psxrecomp/docs/SYMBOLS.md: "Do not leave newly identified functions as raw
 * hex in host hooks").
 *
 * The call sites themselves are emitted by the recompiler from game.toml
 * [recompiler] mod_function_entry_funcs, so a change to the hook set only takes
 * effect after generated/ is rebuilt. `tools/sync_symbols.py --check-hooks`
 * fails when those two drift apart.
 * ------------------------------------------------------------------------- */

#define FF7_MOD_HOOKTRACE_FEATURE "hook-trace"

/* Per-function cap. A hook on a per-frame function would otherwise drown the
 * console and change the very timing you are trying to observe. */
enum { FF7_TRACE_LIMIT = 8 };

static int s_trace_active;

static struct {
    uint32_t address;
    const char* name;
    unsigned long count;
} s_trace_hooks[] = {
#define FF7_TRACE_ROW(name, addr) { (addr), #name, 0UL },
    PSX_FN_HOOK_LIST(FF7_TRACE_ROW)
#undef FF7_TRACE_ROW
};

enum { FF7_TRACE_HOOK_COUNT =
           (int)(sizeof(s_trace_hooks) / sizeof(s_trace_hooks[0])) };

/* If these disagree, psx_symbols.h was regenerated without rebuilding this
 * translation unit, and the table below no longer describes the emitted hooks. */
typedef char ff7_trace_hook_count_matches_header[
    (FF7_TRACE_HOOK_COUNT == PSX_FN_HOOK_COUNT) ? 1 : -1];

static void ff7_hook_trace_activate(void) {
    s_trace_active = 1;
    printf("[ff7.hook-trace] armed; %d hook(s), first %d entr%s each:\n",
           FF7_TRACE_HOOK_COUNT, (int)FF7_TRACE_LIMIT,
           FF7_TRACE_LIMIT == 1 ? "y" : "ies");
    for (int i = 0; i < FF7_TRACE_HOOK_COUNT; ++i) {
        printf("[ff7.hook-trace]   0x%08X  %s\n",
               s_trace_hooks[i].address, s_trace_hooks[i].name);
    }
    fflush(stdout);
}

static void ff7_hook_trace_entry(struct CPUState* cpu, uint32_t address) {
    (void)cpu;
    if (!s_trace_active) return;

    for (int i = 0; i < FF7_TRACE_HOOK_COUNT; ++i) {
        if (s_trace_hooks[i].address != address) continue;
        const unsigned long n = ++s_trace_hooks[i].count;
        if (n <= (unsigned long)FF7_TRACE_LIMIT) {
            printf("[ff7.hook-trace] %s (0x%08X) entry #%lu\n",
                   s_trace_hooks[i].name, address, n);
            if (n == (unsigned long)FF7_TRACE_LIMIT) {
                printf("[ff7.hook-trace] %s reached the cap; "
                       "further entries suppressed\n", s_trace_hooks[i].name);
            }
            fflush(stdout);
        }
        return;
    }

    /* No row for an address the recompiler emitted a hook at. That is a real
     * inconsistency between game.toml's list and this build's psx_symbols.h,
     * not a benign case — trap loudly rather than dropping it silently. */
    printf("[ff7.hook-trace] UNKNOWN HOOK ADDRESS 0x%08X — game.toml "
           "mod_function_entry_funcs and symbols.toml hook=true disagree; "
           "run tools/sync_symbols.py --check-hooks\n", address);
    fflush(stdout);
}

static void active_picture(void) {
    (void)psx_mod_set_vertical_trim(8);
}

/* FIELD.BIN's fast page path supplies this pair to the common message
 * and question walker. Leave control codes and window state to the game. */
static void instant_text(struct CPUState *cpu, uint32_t address) {
    (void)address;
    if (!field_overlay() || psx_mod_read_word(0x800D5D4Cu) != 0x34050100u ||
        psx_mod_read_word(0x800D5D54u) != 0x34150001u) return;
    cpu->gpr[5] = 256;
    cpu->gpr[21] = 1;
}

PSX_MOD_CONSTRUCTOR(register_ff7_mods) {
    (void)psx_mod_register_activation_plugin("ff7.active-picture", active_picture);
    (void)psx_mod_register_instruction_plugin("ff7.instant-text", 0x800D5E5Cu,
                                              0x97AB0010u, instant_text);
    (void)psx_mod_register_activation_plugin("ff7.widescreen",
                                             ff7_enable_widescreen);
    (void)psx_mod_register_instruction_plugin("ff7.widescreen", 0x800A3020u,
                                               0x3C02800Au, field_submit);
    (void)psx_mod_register_instruction_plugin("ff7.widescreen", 0x800A364Cu,
                                               0x27BDFFA8u, field_submit);
    (void)psx_mod_register_instruction_plugin("ff7.widescreen", 0x800A3B30u,
                                               0x2462FEA0u, field_parallax);
    (void)psx_mod_register_instruction_plugin("ff7.widescreen", 0x800A3C70u,
                                               0x95220000u, field_parallax);
    (void)psx_mod_register_instruction_plugin("ff7.widescreen", 0x800A3EA8u,
                                               0x2462FEA0u, field_parallax);
    (void)psx_mod_register_instruction_plugin("ff7.widescreen", 0x800A4008u,
                                               0x95420000u, field_parallax);
    (void)psx_mod_register_vblank_plugin("ff7.widescreen", field_leave);
    (void)psx_mod_register_instruction_plugin("ff7.widescreen", 0x800D32B8u,
                                               0x0440000Cu, battle_x_test);
    (void)psx_mod_register_instruction_plugin("ff7.widescreen", 0x800D3358u,
                                               0x0440000Fu, battle_x_test);
    (void)psx_mod_register_instruction_plugin("ff7.widescreen", 0x800D8308u,
                                               0x0440000Cu, battle_x_test);
    (void)psx_mod_register_instruction_plugin("ff7.widescreen", 0x800D83A8u,
                                               0x0440000Fu, battle_x_test);
    (void)psx_mod_register_savestate_plugin("ff7.widescreen", field_reset);

    (void)psx_mod_register_activation_plugin("ff7.hook-trace",
                                             ff7_hook_trace_activate);
    /* One callback serves every hook; it dispatches on the address the runtime
     * passes back. Registration is per (id, address). */
    for (int i = 0; i < FF7_TRACE_HOOK_COUNT; ++i) {
        (void)psx_mod_register_function_entry_plugin(
            "ff7.hook-trace", s_trace_hooks[i].address, ff7_hook_trace_entry);
    }
}
