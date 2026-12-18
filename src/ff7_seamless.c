/* SCUS-94163 data-request adapter. No drive, XA, FMV or timing overrides. */
#include "ff7_seamless.h"
#include "cpu_state.h"
#include "crc32.h"
#include "mod_plugins.h"
#include "mod_resident.h"
#include "psx_cycles.h"
#include "psx_memory.h"
#include "../psx_symbols.h"
#include <string.h>

#define SEAMLESS "ff7.seamless"
#define OBSERVER "ff7.seamless-observe"
#define COUNT(key, value) psx_mod_counter_add("ff7.seamless." key, (value))

enum {
    RAW = 3, STREAM = 11, FINISH = 17,
    STATE = 0x80071A60u, POSITION = 0x80071A68u, LEFT = 0x80071A6Cu,
    DEST = 0x80071A80u, CALLBACK = 0x80071A84u,
    CURSOR = 0x800698E8u, RETRY = 0x800698ECu, BUFFER = 0x800698F0u,
    TIMEOUT_COUNT = 0x8006E0F4u, CHUNK = 0x8006E0F8u,
    DECODE_SRC = 0x80034CF0u, DECODE_DST = 0x80034CF4u,
    DECODE_BASE = 0x80034CFCu, DECODE_PC = 0x80034D14u,
    STAGING = 0x801B0000u, TEXTURE_END = 0x800F01DCu, TEXTURE_BEGIN = 0x800F4BACu,
    BATTLE_READY = 0x80166F64u,
    INFLATE_END = 0x80015D0Cu,
    BEGIN_READ = 0x80033D7Cu, COMPLETE_READ = 0x8003445Cu,
    RESUME_LZS = 0x800349E4u, AFTER_LZS = 0x800349ECu,
    LZS_END = 0x80034CA4u, STREAM_END = 0x80034F34u,
    SECTOR_SIZE = 2048, CHUNK_SECTORS = 9
};

static uint32_t word(uint32_t address) { return psx_mod_read_word(address); }
static int in_battle(void) {
    return word(0x800D2538u) == 0x3C02800Fu &&
           word(0x800D253Cu) == 0x8C4201DCu &&
           word(0x800D2660u) == 0x0C011000u;
}

static int in_field(void) {
    return word(0x800A13B0u) == 0x0C00CF9Du &&
           word(0x800A16A4u) == 0x0C00CF8Du &&
           word(0x800AA9ACu) == 0x0C00CF9Du;
}

static uint32_t bcd_value(uint32_t byte) {
    const uint32_t tens = byte >> 4, units = byte & 15u;
    return (tens > 9 || units > 9) ? UINT32_MAX : 10 * tens + units;
}

static uint32_t position_lba(void) {
    const uint32_t pos = word(POSITION);
    const uint32_t m = bcd_value(pos & 255u);
    const uint32_t s = bcd_value((pos >> 8) & 255u);
    const uint32_t f = bcd_value((pos >> 16) & 255u);
    if (m >= 100 || s >= 60 || f >= 75) return UINT32_MAX;
    const uint32_t sector = (m * 60 + s) * 75 + f;
    return sector < 150 ? UINT32_MAX : sector - 150;
}

/* Developer observations only. No decision to serve a request may depend on
 * these values. A load-state or an abort may discard the current sample. */
typedef struct {
    uint32_t state, file, lba, dest, bytes, output;
    uint64_t decode_start, decode_cycles;
    int served;
} Sample;

static struct {
    Sample pending, last_staging;
    uint32_t last_lba, last_site, last_state, ready, gateway;
    uint64_t inflate_start, unpack_start;
    int checked;
} obs;

static int observer_active, serving;

static void reset_observer(void) {
    observer_active = 1;
    memset(&obs, 0, sizeof obs);
    obs.last_lba = obs.ready = obs.gateway = UINT32_MAX;
}

/* Bounded, read-only access at the two consumer boundaries. A source can be
 * a KSEG alias; never turn an invalid span into an MMIO read. */
extern uint8_t *memory_get_ram_ptr(void);
static int checksum(uint32_t addr, uint32_t bytes, uint32_t *result) {
    uint32_t offset;
    const uint8_t *ram = memory_get_ram_ptr();
    if (!ram || addr >= 0xC0000000u || !psx_ram_resolve(addr, bytes, &offset))
        return 0;
    *result = crc32_compute(ram + offset, bytes);
    return 1;
}

static void note(const char *op, const Sample *r, uint32_t value) {
    psx_resident_record(op, r->file, r->lba, value, r->served);
}

static void discard_sample(void) {
    if (obs.pending.state) {
        note("ff7.abort", &obs.pending, obs.pending.dest);
        obs.pending = (Sample){0};
    }
}

static void sample_request(CPUState *cpu) {
    if (!psx_mod_game_started()) return;
    if (!obs.checked) {
        obs.checked = 1;
        if (ff7_seamless_code_matches()) COUNT("loader_ok", 1);
        else COUNT("loader_mismatch", 1);
    }
    const uint32_t state = word(STATE);
    /* Run length compression keeps polling loops from evicting the very
     * transition being measured. Each change records the new return PC,
     * request state and COP0 status. */
    if (cpu->gpr[31] != obs.last_site || state != obs.last_state) {
        obs.last_site = cpu->gpr[31];
        obs.last_state = state;
        psx_resident_record("ff7.pump", state, cpu->gpr[31], cpu->cop0[12], 0);
    }
    if (in_battle()) {
        const uint32_t ready = psx_mod_read_byte(BATTLE_READY);
        if (ready != obs.ready) {
            psx_resident_record("ff7.battle", UINT32_MAX, obs.last_lba, ready, 0);
            obs.ready = ready;
        }
    } else {
        obs.ready = UINT32_MAX;
    }

    if (in_field()) {
        const uint32_t gateway = psx_mod_read_half(0x800965E8u);
        if (gateway != obs.gateway) {
            psx_resident_record("ff7.gateway", UINT32_MAX, obs.last_lba, gateway, 0);
            obs.gateway = gateway;
        }
    } else {
        obs.gateway = UINT32_MAX;
    }

    /* SystemCdromAbortLoading enters Pause via 80034074 after clearing
     * the destination and callback. Its later state 16 is not completion
     * of the discarded preload and may still contain partial pixels. */
    if (!state || (state == 19 && cpu->gpr[31] == 0x8003407Cu)) discard_sample();
    if ((state != RAW && state != STREAM) || obs.pending.state) return;
    const uint32_t lba = position_lba(), n = word(LEFT);
    const uint32_t bytes = n <= UINT32_MAX / SECTOR_SIZE ? n * SECTOR_SIZE : 0;
    Sample *r = &obs.pending;
    *r = (Sample){.state = state, .lba = lba, .dest = word(DEST), .bytes = bytes,
                  .file = ff7_seamless_file(lba, bytes)};
    COUNT("requests", 1);
    note(state == RAW ? "ff7.raw" : "ff7.stream", r, bytes);
    note("ff7.dest", r, r->dest);
    if (r->dest == STAGING && in_battle() && word(TEXTURE_END) != TEXTURE_BEGIN)
        note("ff7.pending_textures", r, word(TEXTURE_END));
}

static void observe_pump(CPUState *cpu, uint32_t address) {
    (void)address;
    /* An enabled filter may run before this hook in the resolved plan. */
    if (!serving) sample_request(cpu);
}

/* 0x80034458 has set state zero. At this point the callback has not yet
 * queued its textures or started the next read into the same buffer. */
static void observe_completion(CPUState *cpu) {
    Sample *r = &obs.pending;
    if (!r->state) return;
    const uint32_t bytes = r->state == RAW ? r->bytes : r->output;
    uint32_t crc;
    note("ff7.complete", r, bytes);
    note("ff7.callback", r, cpu->gpr[2]);
    if (checksum(r->dest, bytes, &crc)) note("ff7.output_crc", r, crc);
    else note("ff7.no_output", r, r->dest);
    if (r->state == STREAM)
        note("ff7.decode_cycles", r, (uint32_t)r->decode_cycles);
    if (r->dest == STAGING && in_battle()) obs.last_staging = *r;
    obs.last_lba = r->lba;
    *r = (Sample){0};
}

static void observe_image(CPUState *cpu, uint32_t address) {
    (void)address;
    if (cpu->gpr[31] != 0x800D2668u || !in_battle()) return;
    const uint32_t rect = cpu->gpr[4], src = cpu->gpr[5];
    if (rect >= 0xC0000000u || (rect & 1u) || !psx_ram_resolve(rect, 8, NULL)) return;
    const uint32_t x = psx_mod_read_half(rect), y = psx_mod_read_half(rect + 2);
    const uint32_t w = psx_mod_read_half(rect + 4), h = psx_mod_read_half(rect + 6);
    uint32_t crc;
    /* The same queue also carries permanent CLUTs from 0x800F8CF4 and
     * 0x80158D0C. Do not attribute those to the last actor file. */
    const Sample external = {.file = UINT32_MAX, .lba = UINT32_MAX};
    const Sample *r = &obs.last_staging;
    const uint32_t offset = (src & 0x1FFFFFFFu) - (STAGING & 0x1FFFFFFFu);
    const uint32_t span = r->state == STREAM ? r->output : r->bytes;
    if (!r->state || offset >= span || w * h * 2u > span - offset) r = &external;
    if (!w || !h || w > 1024 || h > 512 ||
        !checksum(src, w * h * 2u, &crc)) {
        note("ff7.skipped_xy", r, x | (y << 16));
        note("ff7.skipped_wh", r, w | (h << 16));
        note("ff7.skipped_src", r, src);
        if (!w || !h) COUNT("empty_texture", 1);
        else COUNT("unmatched_texture", 1);
        return;
    }
    note("ff7.rect_xy", r, x | (y << 16));
    note("ff7.rect_wh", r, w | (h << 16));
    note("ff7.texture_src", r, src);
    note("ff7.texture_crc", r, crc);
}

static void observe_unpack(CPUState *cpu, uint32_t address) {
    (void)cpu;
    if ((address & 0x1FFFFFFFu) == (PSX_FN_OverlayInflateAndClear & 0x1FFFFFFFu))
        obs.inflate_start = psx_get_cycle_count();
    else
        obs.unpack_start = psx_get_cycle_count();
}

static void observe_instruction(CPUState *cpu, uint32_t address) {
    Sample *r = &obs.pending;
    switch (0x80000000u | (address & 0x1FFFFFFFu)) {
    case BEGIN_READ:
        discard_sample();
        break;
    case COMPLETE_READ:
        observe_completion(cpu);
        break;
    case RESUME_LZS:
        r->decode_start = psx_get_cycle_count();
        break;
    case AFTER_LZS:
        if (r->decode_start) r->decode_cycles += psx_get_cycle_count() - r->decode_start;
        r->decode_start = 0;
        break;
    case STREAM_END:
        /* The final resume returns directly without saving the final t1. */
        if (r->state == STREAM && cpu->gpr[9] >= r->dest)
            r->output = cpu->gpr[9] - r->dest;
        break;
    case INFLATE_END:
    case LZS_END: {
        const int inflate = (address & 0x1FFFFFFFu) == (INFLATE_END & 0x1FFFFFFFu);
        uint64_t *start = inflate ? &obs.inflate_start : &obs.unpack_start;
        if (*start)
            psx_resident_record(inflate ? "ff7.inflate_cycles" : "ff7.unpack_cycles",
                UINT32_MAX, obs.last_lba, (uint32_t)(psx_get_cycle_count() - *start), 0);
        *start = 0;
        break;
    }
    }
}

/* Only the opt-in filter below handles requests. Never cache a pending read
 * or a held queue in host state. After restore the guest block is the full
 * description of the work, including the LZS coroutine's resume point. */
/* A native stream re-enters state 11 after each nine-sector chunk.
 * Count requests once, while retaining every decline in the service ring.
 * These flags affect diagnostics only. */
static int counted_request, counted_fallback;
static void reset_counts(void) {
    counted_request = counted_fallback = 0;
}

static void reset_session(void) {
    observer_active = serving = 0;
    reset_counts();
}

static int quick_finish;

/* Sample the original battle spiral in 16 draws. Advance the skipped
 * transforms without extra GPU submissions. The game still runs the last
 * step, switches draw buffers and releases its own completion flag. */
static void battle_swirl(CPUState *cpu, uint32_t address) {
    (void)address;
    const uint32_t tick = cpu->gpr[3];
    if (!quick_finish || tick >= 79 || psx_mod_read_half(0x8009C560u) != 2 ||
        word(0x8019DA9Cu) != tick || word(0x80013D30u) != 0x2863002Fu ||
        word(0x80013DDCu) != 0x2842004Fu) return;
    uint32_t next = tick + (tick % 10 == 0 ? 4 : 6);
    if (next > 79) next = 79;
    uint32_t velocity = word(0x8019DA98u);
    uint32_t scale = 0;
    for (uint32_t i = tick + 1; i < next; ++i) {
        scale += velocity >> 4;
        velocity += 10;
    }
    psx_mod_write_half(0x8019DA10u, (uint16_t)(psx_mod_read_half(0x8019DA10u)
                                              - 3 * (next - tick - 1)));
    psx_mod_write_word(0x8019DA14u, word(0x8019DA14u) + scale);
    psx_mod_write_word(0x8019DA18u, word(0x8019DA18u) + scale);
    psx_mod_write_word(0x8019DA98u, velocity);
    /* The native fade subtracts one before drawing. */
    if (next >= 48) psx_mod_write_word(0x8019DAA4u, 1 + (79 - next) * 4);
    cpu->gpr[3] = next - 1;
}

static void activate_loader(void) {
    char mode[24];
    quick_finish = psx_mod_option_value("ff7.qol.seamless-loading", "seamless",
                                         "swirl", mode, sizeof(mode)) &&
                   strcmp(mode, "quick") == 0;
    serving = 1;
    ff7_seamless_prepare();
}

static int decline(const char *reason, uint32_t file, uint32_t lba, uint32_t bytes) {
    if (!counted_fallback) COUNT("fallbacks", 1);
    else COUNT("fallback_revisits", 1);
    counted_fallback = 1;
    psx_resident_record(reason, file, lba, bytes, 0);
    return 0;
}

static int context_loaded(FF7LoaderContext context) {
    switch (context) {
    case FF7_PROGRAM: return 1;
    /* Field consumers poll to idle. A gateway's raw MIM can also be
     * abandoned by the original abort handler or decoded at 800A13E4. */
    case FF7_FIELD: return in_field();
    /* Includes MAGIC jobs. Those using shared staging obey the same
     * deferred upload rule as the actor chain. */
    case FF7_BATTLE: return in_battle();
    case FF7_WORLD:
        /* TXZ and BOT wait for idle. BSZ and MAP retain guest callbacks.
         * MAP sets its pending word to 8 + pump result at 800A57A8. Both
         * 4 and 17 exceed the cutoff of 10 until 800A5924 stores 9. */
        return word(0x800A0CB4u) == 0x0C00D2D1u &&
               word(0x800A5780u) == 0x0C00CF8Du &&
               word(0x800A8530u) == 0x0C00CF8Du &&
               word(0x800B6A08u) == 0x0C00CF9Du;
    default: return 0;
    }
}

/* A saved stream may legally begin on any of the four yield edges. */
static int valid_decoder(uint32_t dest, uint32_t lba) {
    if (word(CURSOR) != lba || word(DECODE_BASE) != dest) return 0;
    const uint32_t next = word(DECODE_DST);
    switch (word(DECODE_PC)) {
    case 0x80034E00u:
        return next == dest && word(DECODE_SRC) == BUFFER;
    case 0x80034E40u:
    case 0x80034E78u:
    case 0x80034E98u:
    case 0x80034F24u:
        return next >= dest && psx_ram_resolve(dest, next - dest + 1u, NULL);
    default:
        return 0;
    }
}

static uint32_t bcd(uint32_t value) {
    return ((value / 10u) << 4) | (value % 10u);
}

static void advance_position(uint32_t cursor) {
    const uint32_t f = cursor + 150u;
    psx_mod_write_word(POSITION, (word(POSITION) & 0xFF000000u) |
        bcd(f / 4500u) | (bcd(f / 75u % 60u) << 8) | (bcd(f % 75u) << 16));
}

/* The loaded span includes the last sector's padding. Never copy more than
 * the guest's nine-sector buffer. A yield commits the same restart state as
 * 800349FC, so a later miss can always use the original request handler. */
static int deliver_stream(CPUState *cpu, const FF7SeamlessSpan *span,
                          uint32_t dest, uint32_t lba, uint32_t sectors) {
    const int disc = psx_mod_mounted_disc();
    while (sectors) {
        const uint32_t n = sectors < CHUNK_SECTORS ? sectors : CHUNK_SECTORS;
        /* A guest call separates chunks. Never keep a borrowed lazy cache
         * pointer across that call or follow a replacement disc mid-file. */
        FF7SeamlessSpan part;
        if (disc != psx_mod_mounted_disc() ||
            !ff7_seamless_lookup(lba, n * SECTOR_SIZE, &part) || part.file != span->file)
            return decline("ff7.changed", span->file, lba, n * SECTOR_SIZE);
        if (!psx_mod_dma_write_ram(BUFFER, part.data, n * SECTOR_SIZE, (int)lba))
            return decline("ff7.dma", span->file, lba, n * SECTOR_SIZE);
        psx_mod_write_word(TIMEOUT_COUNT, 0);
        psx_mod_write_word(RETRY, 0);
        psx_mod_write_word(CHUNK, n);
        psx_mod_write_word(DECODE_SRC, BUFFER);
        /* Includes the original unsigned wrap on a short final chunk. */
        psx_mod_write_word(LEFT, sectors - CHUNK_SECTORS);
        lba += CHUNK_SECTORS;
        psx_mod_write_word(CURSOR, lba);
        const uint64_t start = psx_get_cycle_count();
        const uint32_t more = psx_mod_call_guest(cpu, 0x80034D5Cu, AFTER_LZS,
                                                  0, 0, 0, 0);
        if (observer_active) obs.pending.decode_cycles += psx_get_cycle_count() - start;
        if (!more) return 1;
        advance_position(lba);
        psx_mod_write_word(STATE, STREAM);
        sectors -= n;
        if (!sectors || !valid_decoder(dest, lba))
            return decline("ff7.resume", span->file, lba, sectors * SECTOR_SIZE);
    }
    return 0;
}

static int serve_pump(CPUState *cpu, uint32_t address) {
    (void)address;
    if (!psx_mod_game_started()) return 0;
    if (observer_active) sample_request(cpu);
    const uint32_t state = word(STATE);
    if (!state || state == 16 || state == FINISH) reset_counts();
    if (state != RAW && state != STREAM) return 0;
    if (!observer_active && !counted_request) COUNT("requests", 1);
    counted_request = 1;
    const uint32_t lba = position_lba(), sectors = word(LEFT), dest = word(DEST);
    const uint32_t bytes = sectors <= UINT32_MAX / SECTOR_SIZE ? sectors * SECTOR_SIZE : 0;
    /* Check at every restart, including the first after activation, a
     * restore or a live code patch. No host-only flag grants permission. */
    if (!ff7_seamless_code_matches()) return decline("ff7.code", UINT32_MAX, lba, bytes);

    /* The original main-thread callers issue a direct JAL with interrupts
     * enabled. Do not run nested GPU or decoder calls in an exception. */
    const uint32_t site = cpu->gpr[31] - 8u;
    if (!(cpu->cop0[12] & 1u) || site >= 0xC0000000u || (site & 3u) ||
        !psx_ram_resolve(site, 4, NULL) || word(site) != 0x0C00D2D1u)
        return decline("ff7.caller", UINT32_MAX, lba, bytes);
    uint32_t offset;
    if (!bytes || lba == UINT32_MAX || dest >= 0xC0000000u ||
        !psx_ram_resolve(dest, state == RAW ? bytes : 1, &offset) ||
        (state == RAW ? (dest & 3u) != 0 : !valid_decoder(dest, lba)))
        return decline("ff7.request", UINT32_MAX, lba, bytes);
    FF7SeamlessSpan span;
    if (!ff7_seamless_lookup(lba, bytes, &span))
        return decline("ff7.native", ff7_seamless_file(lba, bytes), lba, bytes);
    if (!context_loaded(span.context))
        return decline("ff7.context", span.file, lba, bytes);

    /* BATTLE.X keeps pointers into the previous staging buffer. Its queue
     * is flushed between the two per-frame pumps. Do not start native I/O
     * while waiting for this flush, even inside a completion callback. */
    if (offset == (STAGING & 0x1FFFFFFFu) && in_battle()) {
        const uint32_t end = word(TEXTURE_END);
        if (end != TEXTURE_BEGIN) {
            if (end < TEXTURE_BEGIN || (end - TEXTURE_BEGIN) % 20u ||
                !psx_ram_resolve(TEXTURE_BEGIN, end - TEXTURE_BEGIN, NULL))
                return decline("ff7.queue", span.file, lba, bytes);
            COUNT("holds", 1);
            psx_resident_record("ff7.hold", span.file, lba, end, 0);
            cpu->gpr[2] = state;
            return 1;
        }
    }
    /* Draining submitted uploads is separate from flushing that list.
     * The post-flush battle pump precedes the game's own DrawSync. */
    const int disc = psx_mod_mounted_disc();
    const uint32_t callback = word(CALLBACK);
    if (psx_mod_call_guest(cpu, PSX_FN_DrawSync, 0x8000FB00u, 0, 0, 0, 0))
        return decline("ff7.drain", span.file, lba, bytes);
    if (disc != psx_mod_mounted_disc() || state != word(STATE) || dest != word(DEST) ||
        sectors != word(LEFT) || callback != word(CALLBACK) || lba != position_lba() ||
        (state == STREAM && !valid_decoder(dest, lba)))
        return decline("ff7.changed", span.file, lba, bytes);

    if (state == RAW) {
        FF7SeamlessSpan current;
        if (!ff7_seamless_lookup(lba, bytes, &current) || current.file != span.file)
            return decline("ff7.changed", span.file, lba, bytes);
        if (!psx_mod_dma_write_ram(dest, current.data, bytes, (int)lba))
            return decline("ff7.dma", span.file, lba, bytes);
        psx_mod_write_word(TIMEOUT_COUNT, 0);
        psx_mod_write_word(RETRY, 0);
    } else if (!deliver_stream(cpu, &span, dest, lba, sectors)) {
        return 0;
    }
    /* The next two pumps and the completion callback are always guest code. */
    psx_mod_write_word(STATE, FINISH);
    cpu->gpr[2] = FINISH;
    COUNT("served", 1);
    psx_resident_record("ff7.served", span.file, lba, bytes, 1);
    if (observer_active) obs.pending.served = 1;
    return 1;
}

PSX_MOD_CONSTRUCTOR(register_ff7_seamless) {
    (void)psx_mod_register_instruction_plugin(SEAMLESS, 0x80013D2Cu,
                                              0x24620001u, battle_swirl);
    (void)psx_mod_register_session_reset_plugin(SEAMLESS, reset_session);
    (void)psx_mod_register_activation_plugin(SEAMLESS, activate_loader);
    (void)psx_mod_register_savestate_plugin(SEAMLESS, reset_counts);
    (void)psx_mod_register_function_filter_plugin(SEAMLESS, PSX_FN_SystemCdromReadChain, serve_pump);
    (void)psx_mod_register_activation_plugin(OBSERVER, reset_observer);
    (void)psx_mod_register_savestate_plugin(OBSERVER, reset_observer);
    (void)psx_mod_register_function_entry_plugin(OBSERVER, PSX_FN_SystemCdromReadChain, observe_pump);
    (void)psx_mod_register_function_entry_plugin(OBSERVER, PSX_FN_LoadImage, observe_image);
    (void)psx_mod_register_function_entry_plugin(OBSERVER, PSX_FN_SystemLzsDecompress, observe_unpack);
    (void)psx_mod_register_function_entry_plugin(OBSERVER, PSX_FN_OverlayInflateAndClear, observe_unpack);
    static const struct { uint32_t address, expected; } sites[] = {
        {INFLATE_END, 0x03E00008u}, {BEGIN_READ, 0xAC351A60u},
        {COMPLETE_READ, 0x10400003u}, {RESUME_LZS, 0x0C00D357u},
        {AFTER_LZS, 0x14400003u}, {LZS_END, 0x03E00008u}, {STREAM_END, 0x03E00008u}
    };
    for (unsigned i = 0; i < sizeof sites / sizeof sites[0]; ++i) {
        (void)psx_mod_register_instruction_plugin(OBSERVER, sites[i].address,
                                                  sites[i].expected, observe_instruction);
    }
}
