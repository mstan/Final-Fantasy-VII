/* Host test of the wide battle swirl (src/ff7_swirl.c). Build from the title root:
 * gcc -std=c11 -I psxrecomp/runtime/include tests/test_ff7_swirl.c -lm -o test_ff7_swirl */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "../src/ff7_swirl.c"

static uint8_t ram[0x200000], arena_ram[4u * 65536u];
#define ARENA 0x90000000u
static uint8_t *memory(uint32_t a, uint32_t size) {
    if (a >= ARENA) { assert(a - ARENA + size <= sizeof arena_ram); return arena_ram + (a - ARENA); }
    a &= 0x1FFFFFFFu; assert(a + size <= sizeof ram && !(a & (size - 1u))); return ram + a;
}
uint8_t psx_mod_read_byte(uint32_t a) { return *memory(a, 1); }
uint16_t psx_mod_read_half(uint32_t a) { uint16_t v; memcpy(&v, memory(a, 2), 2); return v; }
uint32_t psx_mod_read_word(uint32_t a) { uint32_t v; memcpy(&v, memory(a, 4), 4); return v; }
void psx_mod_write_word(uint32_t a, uint32_t v) { memcpy(memory(a, 4), &v, 4); }
static void put_half(uint32_t a, int v) { const uint16_t h = (uint16_t)v; memcpy(memory(a, 2), &h, 2); }

static int margin, banks = 1, reveal_on, reveal_left, reveal_right, syncs, forgotten, captured, mirrored;
int psx_mod_game_started(void) { return 1; }
int32_t psx_mod_widescreen_view_x_margin(void) { return margin; }
int psx_mod_widescreen_view_reveal(int32_t *l, int32_t *r) { *l = reveal_left; *r = reveal_right; return reveal_on; }
void psx_mod_set_widescreen_view_reveal(int on, int32_t l, int32_t r) { reveal_on = on; reveal_left = l; reveal_right = r; }
int psx_mod_texture_banks_supported(void) { return banks; }
int psx_mod_forget_texture_bank_range(uint16_t first, uint32_t count) { (void)first; (void)count; ++forgotten; return 1; }
uint32_t psx_mod_alloc_texture_packet_memory(uint32_t size, uint32_t align) { (void)align; assert(size <= sizeof arena_ram); return ARENA; }
uint32_t psx_mod_call_guest(struct CPUState *c, uint32_t f, uint32_t ra, uint32_t a, uint32_t b, uint32_t d, uint32_t e) {
    (void)c; (void)ra; (void)a; (void)b; (void)d; (void)e; assert(f == PSX_FN_DrawSync); ++syncs; return 0; }
void psx_mod_counter_add(const char *n, uint32_t d) { (void)d; if (strstr(n, "mirrored")) ++mirrored; else ++captured; }
static uint32_t world_tag;
void psx_mod_tag_world_primitive(uint32_t p, int w) { world_tag = p; assert(w == 1); }
int psx_mod_register_function_entry_plugin(const char *i, uint32_t a, PSXModFunctionEntryCallback c) { (void)i; (void)a; (void)c; return 1; }
int psx_mod_register_instruction_plugin(const char *i, uint32_t a, uint32_t w, PSXModFunctionEntryCallback c) { (void)i; (void)a; (void)w; (void)c; return 1; }
int psx_mod_register_vblank_plugin(const char *i, PSXModVBlankCallback c) { (void)i; (void)c; return 1; }

/* The picture at world column x, wider than any view. */
static unsigned art(int x, int y) { return (unsigned)((x + 600) / 40 % 32) | (unsigned)(y / 8 & 31) << 5 | (unsigned)((x + 600) % 32) << 10; }
static struct { uint16_t id; uint16_t *texels; uint32_t w, h; } bank[2048];
static unsigned bank_count;
int psx_mod_define_texture_bank(uint16_t id, uint32_t w, uint32_t h, const uint16_t *t) {
    for (unsigned i = 0; i < bank_count; ++i) assert(bank[i].id != id);
    bank[bank_count].id = id; bank[bank_count].w = w; bank[bank_count].h = h;
    bank[bank_count].texels = malloc(w * h * 2u); memcpy(bank[bank_count++].texels, t, w * h * 2u); return 1;
}

/* A framebuffer that understands the few commands of the replay. */
static uint16_t vram[512][1024];
static uint32_t words[16]; static unsigned have;
static int ox, oy, env_words, tiles, tile_at[8], fades, pictures, sprites, sprite_x;
uint16_t gpu_vram_peek(int x, int y) { return vram[y][x]; }
void gpu_write_gp0(uint32_t w) {
    if (!have && (w >> 24) >= 0xE1u) {
        if (w >> 24 == 0xE5u) { ox = (int)(w << 21) >> 21; oy = (int)(w << 10) >> 21; ++env_words; }
        return;
    }
    words[have++] = w;
    const uint32_t code = words[0] >> 24;
    if (code == 2u && have == 3u) {
        for (int y = 0; y < HEIGHT; ++y) memset(vram[(words[1] >> 16) + (unsigned)y], 0, WIDTH * 2);
        have = 0;
    } else if (code == 0x7Fu) { /* the test's "field": the whole artwork */
        ++pictures; have = 0;
        for (int y = 0; y < HEIGHT; ++y) for (int x = 0; x < WIDTH; ++x) vram[oy + y][x] = (uint16_t)art(x - ox, y);
    } else if (code == 0x60u && have == 3u) { ++tiles; have = 0; }
    else if (code == 0x62u && have == 3u) { tile_at[fades++ & 7] = ox + (int16_t)words[1]; have = 0; }
    else if (code == 0x64u && have == 4u) { ++sprites; if (sprites <= 4) sprite_x ^= (int16_t)words[1]; have = 0; }
}

static struct CPUState cpu;
#define LIST 0x800F0000u
#define ENV 0x8007EB08u
/* `stopped`: the field built part of one more picture in the other half and left. */
static void setup_stopped(int m, int half_drawn, int stopped) {
    memset(ram, 0, sizeof ram); memset(vram, 0, sizeof vram); have = 0;
    for (unsigned i = 0; i < bank_count; ++i) free(bank[i].texels);
    bank_count = 0; margin = m; reveal_on = tiles = pictures = env_words = captured = mirrored = 0;
    put_half(MODULE, 2); put_half(DRAWN_HALF, half_drawn);
    psx_mod_write_word(0x80013F68u, 0x02A02021u); psx_mod_write_word(0x80013F6Cu, 0x0C011063u);
    psx_mod_write_word(0x80014180u, 0x340600F0u); psx_mod_write_word(0x80014230u, 0x0C011032u);
    const int y = half_drawn ? LOWER : UPPER;
    put_half(ENV + 2u, y); put_half(ENV + 4u, WIDTH); put_half(ENV + 6u, HEIGHT); put_half(ENV + 10u, y);
    put_half(SWIRL_ENV + 10u, LOWER);
    /* One table: its own offset and clip, which move along, then the picture. */
    psx_mod_write_word(LIST, 2u << 24 | 0xF0100u); psx_mod_write_word(LIST + 4u, 0xE5000000u | (unsigned)y << 11);
    psx_mod_write_word(LIST + 8u, 0x7F000000u); psx_mod_write_word(LIST + 0x100u, 0x00FFFFFFu);
    ff7_swirl_configure(0);
    cpu.gpr[4] = ENV; note_env(&cpu, 0); cpu.gpr[4] = LIST; note_list(&cpu, 0);
    if (stopped) {
        put_half(DRAWN_HALF, !half_drawn); ff7_swirl_note_repeat(0x1234u, 320);
        memcpy(memory(ENV + 0x100u, 4), memory(ENV, 4), 92); put_half(ENV + 0x102u, half_drawn ? UPPER : LOWER);
        cpu.gpr[4] = ENV + 0x100u;
    } else cpu.gpr[4] = ENV;
    note_env(&cpu, 0); /* set once more on the way out, nothing drawn */
    for (int r = 0; r < HEIGHT; ++r) for (int x = 0; x < WIDTH; ++x) {
        vram[y + r][x] = (uint16_t)art(x, r); vram[(half_drawn ? UPPER : LOWER) + r][x] = 0x1555u; /* an older picture */
    }
}
static void setup(int m, int half_drawn) { setup_stopped(m, half_drawn, 0); }
static void grid(float angle, float scale) {
    for (int c = 0; c <= COLUMNS; ++c) for (int r = 0; r <= ROWS; ++r) {
        const float x = (float)(c * CELL - 160) * scale, y = (float)(r * CELL - 112) * scale;
        put_half(GRID + 32u * (uint32_t)c + 4u * (uint32_t)r, (int)lroundf(160 + x * cosf(angle) - y * sinf(angle)));
        put_half(GRID + 32u * (uint32_t)c + 4u * (uint32_t)r + 2u, (int)lroundf(112 + x * sinf(angle) + y * cosf(angle)));
    }
}
typedef struct { int x[3], y[3], u[3], v[3]; unsigned bank, page, color; } Tri;
static unsigned tick(uint32_t color, unsigned blend, Tri *out) {
    static unsigned which;
    const uint32_t list = which++ & 1u ? 0x8019C000u : 0x8019CAF4u;
    psx_mod_write_word(list, 0x00FFFFFFu); psx_mod_write_word(list + 8u, 0x2E000000u | color);
    psx_mod_write_word(list + 24u, (0x100u | blend) << 16);
    cpu.gpr[21] = list; link(&cpu, 0);
    unsigned n = 0;
    for (uint32_t p = psx_mod_read_word(list) & 0xFFFFFFu; p != 0xFFFFFFu; ++n) {
        p += ARENA; const uint32_t tag = psx_mod_read_word(p); assert(tag >> 24 == 9u);
        assert(psx_mod_read_word(p + 4u) == (0x36000000u | color));
        for (unsigned i = 0; i < 3; ++i) {
            const uint32_t xy = psx_mod_read_word(p + 8u + 12u * i), uv = psx_mod_read_word(p + 12u + 12u * i);
            out[n].x[i] = (int16_t)xy; out[n].y[i] = (int16_t)(xy >> 16); out[n].u[i] = uv & 255; out[n].v[i] = uv >> 8 & 255;
        }
        out[n].page = psx_mod_read_word(p + 24u) >> 16;
        out[n].bank = psx_mod_read_word(p + 16u) >> 24 | psx_mod_read_word(p + 28u) >> 24 << 8;
        p = tag & 0xFFFFFFu;
    }
    return n;
}
static unsigned sample(const Tri *t, int i) {
    if (!t->bank) return vram[t->v[i]][(t->page & 15u) * 64u + (unsigned)t->u[i]]; /* upper half */
    for (unsigned b = 0; b < bank_count; ++b) if (bank[b].id == t->bank) {
        assert((unsigned)t->u[i] < bank[b].w && (unsigned)t->v[i] < bank[b].h);
        const unsigned p = bank[b].texels[(unsigned)t->v[i] * bank[b].w + (unsigned)t->u[i]]; assert(p & 0x8000u); return p & 0x7FFFu;
    }
    assert(!"unknown bank"); return 0;
}

int main(void) {
    static Tri tri[HALF_ARENA / PACKET];
    const unsigned beyond = 2u * BEYOND * COLUMNS * 2u;
    const int margins[] = {53, 120, 267};
    for (unsigned m = 0; m < 3; ++m) for (int h = 0; h < 2; ++h) for (int stopped = 0; stopped < 2; ++stopped) {
        setup_stopped(margins[m], h, stopped); start(&cpu, 0);
        assert(ff7_swirl_active() && captured == 1 && !mirrored && !tiles);
        assert(pictures == 3); /* both sides, then the whole picture for the half the game may start from */
        for (int y = 0; y < HEIGHT; ++y) for (int x = 0; x < WIDTH; ++x) assert(vram[LOWER + y][x] == art(x, y) && vram[UPPER + y][x] == art(x, y));
        grid(0, 1);
        const unsigned n = tick(0x808080u, 0, tri);
        assert(n == 2u * (ROWS + 2u * BEYOND) * 2u * (unsigned)cells(margins[m]) + beyond);
        int low = 0, high = 0;
        for (unsigned t = 0; t < n; ++t) {
            assert(!(tri[t].page & 0x60u));
            const int top = tri[t].y[0] < tri[t].y[2] ? tri[t].y[0] : tri[t].y[2];
            const int outside = top < 0 || top >= HEIGHT; /* mirrored there */
            assert(tri[t].bank || outside); /* the game draws its own cells itself */
            for (int i = 0; i < 3; ++i) {
                if (tri[t].x[i] < low) low = tri[t].x[i];
                if (tri[t].x[i] > high) high = tri[t].x[i];
                /* Corners on the cell's right and lower edge sample one pixel inside. */
                int x = tri[t].x[i], y = tri[t].y[i];
                if (tri[t].u[i] % CELL) --x;
                if (tri[t].v[i] % CELL) --y;
                if (outside) y = (top < 0 ? -CELL - top : 2 * HEIGHT - CELL - top) + (tri[t].y[i] == top ? CELL - 1 : 0);
                if (x >= -margins[m] && x < WIDTH + margins[m]) assert(sample(&tri[t], i) == art(x, y));
            }
        }
        assert(low <= -margins[m] && high >= WIDTH + margins[m]);
        /* An unmoved grid: the same half and half as the renderer, on whole pixels and rounded down, sides too. */
        for (int y = 0; y < HEIGHT; ++y) for (int x = -margins[m]; x < WIDTH + margins[m]; ++x) {
            const int across = x + swirl.left * CELL, column = across / CELL * CELL - swirl.left * CELL;
            const int tx = column + across % CELL * (CELL - 1) / CELL, ty = y / CELL * CELL + y % CELL * (CELL - 1) / CELL;
            if (tx < -margins[m]) continue;
            const int sum = (int)(art(x, y) & 31u) * 8 + (int)(art(tx, ty) & 31u) * 8;
            assert(pixels[y][across][0] == sum * 128 / 255);
        }
        /* The whole effect stays inside its memory and ends with the first battle picture. */
        for (int k = 1; k < 79; ++k) {
            grid((float)-k * 0.0046f, 1.0f + (float)(k * k) * 0.0001f);
            (void)tick(k > 46 ? 0x010101u * (0x80u - (unsigned)(k - 46)) : 0x808080u, k % 5 ? 0u : 0x60u, tri);
        }
        assert(swirl.picture && swirl.bank <= BANK_COUNT);
        /* Turned to the end, no corner is left out: a black pass reaches every pixel. */
        memset(pixels, 255, sizeof pixels); (void)tick(0, 0, tri);
        for (int y = 0; y < HEIGHT; ++y) for (int x = -margins[m]; x < WIDTH + margins[m]; ++x)
            assert(pixels[y][x + swirl.left * CELL][0] == 128);
        watch(); assert(ff7_swirl_active());
        psx_mod_write_word(0x800D2538u, 0x3C02800Fu); psx_mod_write_word(0x800D253Cu, 0x8C4201DCu); psx_mod_write_word(0x800B3954u, 0xA0226F64u);
        *memory(0x80166F64u, 1) = 20; watch(); assert(ff7_swirl_active()); /* not cleared yet: an older value */
        (void)tick(0x808080u, 0, tri); assert(swirl.picture);
        *memory(0x80166F64u, 1) = 0; watch(); assert(ff7_swirl_active());
        *memory(0x80166F64u, 1) = 1; watch(); assert(!ff7_swirl_active() && !reveal_on);
    }
    /* No banks: the picture is mirrored at both 4:3 edges. */
    setup(120, 0); banks = 0; start(&cpu, 0); assert(mirrored == 1 && !pictures && ff7_swirl_active());
    grid(0, 1);
    unsigned n = tick(0x808080u, 0x60u, tri); assert(n == 2u * (ROWS + 2u * BEYOND) * 2u * 5u + beyond);
    for (unsigned t = 0; t < n; ++t) for (int i = 0; i < 3; ++i) {
        assert(!tri[t].bank && (tri[t].page & 0x1F0u) == 0x160u && tri[t].v[i] >= UPPER);
        const int from = (int)(tri[t].page & 15u) * 64 + tri[t].u[i], x = tri[t].x[i];
        assert(abs(from - (x < 0 ? -x : x > WIDTH ? 2 * WIDTH - x : x)) <= 1);
    }
    banks = 1;
    /* A state from the middle of the swirl. */
    ff7_swirl_reset(); n = tick(0x808080u, 0, tri); assert(n && !tri[0].bank && ff7_swirl_active());
    /* A repeated layer: its sprite is drawn again at every period inside the view. */
    setup(53, 1); psx_mod_write_word(LIST + 0x100u, 4u << 24 | 0xFFFFFFu);
    psx_mod_write_word(LIST + 0x104u, 0x64808080u); psx_mod_write_word(LIST + 0x108u, 0x00100000u | 300u);
    psx_mod_write_word(LIST + 0x110u, 0x00200020u);
    ff7_swirl_note_repeat(LIST + 0x100u, 320); cpu.gpr[4] = ENV; note_env(&cpu, 0); cpu.gpr[4] = LIST; note_list(&cpu, 0);
    sprites = 0; start(&cpu, 0); assert(captured == 1 && sprites == 3 * 4 && sprite_x == (300 ^ -20 ^ -340 ^ 620));
    /* A layer with its own offset moves with the picture; a fade over the whole screen stays. */
    setup(53, 1); psx_mod_write_word(LIST + 0x100u, 5u << 24 | 0xFFFFFFu); psx_mod_write_word(LIST + 0x104u, 0xE5000000u | (unsigned)LOWER << 11 | 160u);
    psx_mod_write_word(LIST + 0x108u, 0xE1000040u); psx_mod_write_word(LIST + 0x10Cu, 0x62202020u); psx_mod_write_word(LIST + 0x110u, (uint32_t)-160 & 0xFFFFu);
    psx_mod_write_word(LIST + 0x114u, 0x00E00140u); fades = 0; start(&cpu, 0);
    assert(captured == 1 && fades == 3 && !tile_at[0] && !tile_at[1] && !tile_at[2]);
    psx_mod_write_word(LIST + 0x114u, 0x00E00100u); captured = fades = 0; ff7_swirl_reset(); ff7_swirl_configure(0);
    cpu.gpr[4] = ENV; note_env(&cpu, 0); cpu.gpr[4] = LIST; note_list(&cpu, 0); start(&cpu, 0);
    assert(captured == 1 && fades == 3 && tile_at[0] == 53 && tile_at[1] == -320 && !tile_at[2]);
    /* A room of 40 + 320 + 10 pixels: the view keeps its place, the rest is black. */
    setup(53, 1); psx_mod_set_widescreen_view_reveal(1, 40, 10); start(&cpu, 0);
    assert(captured == 1 && tiles == 2 && reveal_on && reveal_left + reveal_right == 106 && reveal_left == 68);
    assert(!pixels[5][swirl.left * CELL - 41][1] && !pixels[60][swirl.left * CELL - 41][2]);
    assert(pixels[60][swirl.left * CELL - 40][1] && pixels[60][swirl.left * CELL + WIDTH + 9][1]);
    assert(!pixels[60][swirl.left * CELL + WIDTH + 10][1]);
    /* A wide map near its left end leans to the right without black. */
    setup(53, 1); psx_mod_set_widescreen_view_reveal(1, 20, 900); start(&cpu, 0);
    assert(!tiles && reveal_left == 20 && reveal_right == 86);
    /* The opening curtain covers the wide picture; other strips stay. */
    psx_mod_write_word(CURTAIN + 8u, 0x00809821u); psx_mod_write_word(0x80163C74u, 0x80170000u);
    assert(ff7_swirl_active() && reveal_on); /* still at the field's place */
    cpu.gpr[4] = 0; cpu.gpr[6] = 320; curtain(&cpu, 0); assert(!ff7_swirl_active() && !reveal_on && (int)cpu.gpr[4] == -53 && cpu.gpr[6] == 426u && world_tag == 0x80170360u);
    cpu.gpr[4] = 8; cpu.gpr[6] = 320; curtain(&cpu, 0); assert(cpu.gpr[4] == 8u && cpu.gpr[6] == 320u);
    cpu.gpr[4] = 0; cpu.gpr[6] = 100; curtain(&cpu, 0); assert(cpu.gpr[4] == 0u && cpu.gpr[6] == 100u);
    margin = 0; cpu.gpr[6] = 320; curtain(&cpu, 0); assert(cpu.gpr[4] == 0u && cpu.gpr[6] == 320u);
    /* 4:3 and foreign code stay stock. */
    setup(0, 0); start(&cpu, 0); assert(!ff7_swirl_active() && !tick(0x808080u, 0, tri));
    setup(53, 0); put_half(MODULE, 1); start(&cpu, 0); assert(!ff7_swirl_active() && !tick(0x808080u, 0, tri));
    /* A damaged table ends the replay. */
    setup(53, 1); psx_mod_write_word(LIST, 2u << 24 | 0x1FFFFFu); start(&cpu, 0); assert(mirrored == 1 && ff7_swirl_active());
    puts("PASS wide swirl: three widths, both halves, a picture not finished, side pixels, mirror, loaded state, narrow rooms, curtain, guards");
    return 0;
}
