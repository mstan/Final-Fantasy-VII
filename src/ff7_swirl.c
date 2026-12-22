/* The battle swirl in the wide view.
 *
 * The game turns and zooms a 10x7 grid of 32-pixel cells over the last picture
 * and blends it with itself, 79 times. Grid and source are the 320 columns of
 * the framebuffer. In the wide view the grid gets extra columns on both sides,
 * placed by the game's own corners, so speed, fade and blend follow the game.
 *
 * The pixels beyond the 320 columns are in no guest memory. At the start the
 * last frame's ordering tables are drawn again, shifted sideways, into the
 * framebuffer half that the swirl overwrites next, and read back. From then on
 * a host copy of the whole wide picture repeats the blend and supplies the side
 * cells as texture banks. Without that copy (no texture banks, or a state loaded
 * during the swirl) the side cells show the picture mirrored at the 4:3 edge. */
#include "ff7_swirl.h"
#include "mod_plugins.h"
#include "cpu_state.h"
#include "gpu.h"
#include "../psx_symbols.h"
#include <math.h>
#include <string.h>

#define SWIRL_START  0x800140F4u
#define SWIRL_LINK   0x80013F74u /* grid projected, ordering table cleared */
#define DRAW_ENV     PSX_FN_PutDrawEnv
#define DRAW_LIST    PSX_FN_DrawOTag
#define CURTAIN      0x800C4DC8u /* BATTLE.X: one shaded strip (x, y, w, h, colours) */
#define MODULE       0x8009C560u /* 2: battle */
#define DRAWN_HALF   0x80075DECu /* 0: rows 8.., 1: rows 240.. hold the last picture */
#define GRID         0x8019D8ACu /* 11 columns x 8 rows of screen XY, 32/4 bytes apart */
#define SWIRL_ENV    0x8019DA24u
#define WIDTH 320
#define HEIGHT 224
#define UPPER 8
#define LOWER 240

enum { CELL = 32, COLUMNS = 10, ROWS = 7, SIDE = 16, GROUP = 4, BEYOND = 2, LISTS = 16, REPEATS = 512,
       MAX_WIDTH = WIDTH + 2 * SIDE * CELL, PACKET = 40,
       HALF_ARENA = (2 * SIDE * (ROWS + 2 * BEYOND) + COLUMNS * 2 * BEYOND) * 2 * PACKET,
       BANK_FIRST = 0xE000, BANK_COUNT = 1024 };

typedef struct { uint32_t packet; int period; } Repeat;
/* What drew each framebuffer half. Its tables stay intact until the game builds
 * the next picture for the same half. */
static struct {
    uint32_t env, list[LISTS];
    unsigned lists, repeats;
    int building; /* repeats belong to a picture that is not drawn yet */
    Repeat repeat[REPEATS];
} drawn[2];
static uint32_t next_env; /* set, but nothing drawn with it yet */
static int next_half = -1;
static int newest = -1; /* the half drawn last: the picture on screen */
static struct {
    int on;
    int left, right;  /* extra columns of cells */
    int picture;      /* the host copy below is valid */
    unsigned bank, half;
    int cleared, idle;      /* battle variables cleared; vblanks since the last pass */
} swirl;
static uint32_t arena;
static int stretch;
static uint8_t pixels[HEIGHT][MAX_WIDTH][3], before[HEIGHT][MAX_WIDTH][3];

static int half(uint32_t address) { return (int16_t)psx_mod_read_half(address); }

int ff7_swirl_active(void) { return swirl.on; }
void ff7_swirl_note_repeat(unsigned packet, int period) {
    const int h = psx_mod_read_half(DRAWN_HALF) & 1;
    if (!drawn[h].building) drawn[h].repeats = 0;
    drawn[h].building = 1;
    if (drawn[h].repeats < REPEATS)
        drawn[h].repeat[drawn[h].repeats] = (Repeat){packet & 0x1FFFFFu, period};
    ++drawn[h].repeats;
}
void ff7_swirl_reset(void) {
    memset(&swirl, 0, sizeof swirl);
    memset(drawn, 0, sizeof drawn);
    next_half = newest = -1;
}
void ff7_swirl_configure(int edge_stretch) {
    ff7_swirl_reset();
    stretch = edge_stretch;
    arena = psx_mod_alloc_texture_packet_memory(2u * HALF_ARENA, 4u);
}

static void note_env(struct CPUState *cpu, uint32_t address) {
    (void)address;
    const uint32_t env = cpu->gpr[4];
    next_half = -1;
    if (swirl.on || env < 0x80010000u || env > 0x801FFFA0u || (env & 3u) || half(env) != 0 ||
        half(env + 4u) != WIDTH || half(env + 6u) != HEIGHT) return;
    const int y = half(env + 2u);
    if (y != UPPER && y != LOWER) return;
    next_env = env;
    next_half = y == LOWER;
}
static void note_list(struct CPUState *cpu, uint32_t address) {
    (void)address;
    if (swirl.on) return;
    if (next_half >= 0) {
        newest = next_half;
        next_half = -1;
        drawn[newest].env = next_env;
        drawn[newest].lists = 0;
        if (!drawn[newest].building) drawn[newest].repeats = 0;
        drawn[newest].building = 0;
    }
    if (newest < 0) return;
    if (drawn[newest].lists < LISTS) drawn[newest].list[drawn[newest].lists] = cpu->gpr[4];
    ++drawn[newest].lists;
}

/* The wide view shows a short background layer again at its period. */
static void replay_repeats(int from, uint32_t node) {
    const Repeat *r = drawn[from].repeat;
    for (unsigned i = drawn[from].repeats; i--;) {
        if (r[i].packet != node || r[i].period < CELL) continue;
        const uint32_t xy = psx_mod_read_word(0x80000008u + node);
        for (int side = -1; side <= 1; side += 2)
            for (int x = (int16_t)xy + side * r[i].period; x > -SIDE * CELL && x < WIDTH + SIDE * CELL;
                 x += side * r[i].period) {
                gpu_write_gp0(psx_mod_read_word(0x80000004u + node));
                gpu_write_gp0((xy & 0xFFFF0000u) | ((uint32_t)x & 0xFFFFu));
                gpu_write_gp0(psx_mod_read_word(0x8000000Cu + node));
                gpu_write_gp0(psx_mod_read_word(0x80000010u + node));
            }
        return;
    }
}

/* Clip and offset words of a table, moved by `shift` columns and `down` rows.
 * The scrolled background, the models and the overlays each have their own. */
static uint32_t moved(uint32_t word, int shift, int down) {
    if (word >> 24 == 0xE5u)
        return 0xE5000000u | (((word >> 11) + (uint32_t)down) & 0x7FFu) << 11 | ((word + (uint32_t)shift) & 0x7FFu);
    const uint32_t row = ((word >> 10 & 0x3FFu) + (uint32_t)down) & 0x3FFu;
    return (word & 0xFF000000u) | row << 10 | (word >> 24 == 0xE4u ? WIDTH - 1u : 0u);
}

static int table_x; /* the drawing offset in force, before the shift */

/* Draws one table again. A tile over the whole screen (a fade) stays there. */
static int replay(int from, uint32_t address, int shift, int down) {
    for (unsigned node = 0; node < 65536u; ++node) {
        address &= 0xFFFFFFu;
        if (address == 0xFFFFFFu) return 1;
        if ((address & 3u) || address >= 0x200000u) return 0;
        const uint32_t tag = psx_mod_read_word(0x80000000u | address);
        const unsigned count = tag >> 24;
        if (address + 4u * count >= 0x200000u) return 0;
        for (unsigned i = 0, single = 1, tile = 0; i < count; ++i) {
            uint32_t word = psx_mod_read_word(0x80000004u + address + 4u * i);
            const uint32_t code = word >> 24;
            const int moves = single && code >= 0xE3u && code <= 0xE5u;
            if (moves && code == 0xE5u) table_x = (int)(word << 21) >> 21;
            if (tile && i == tile && i + 1u < count) {
                const int x = (int16_t)word, w = (int)(psx_mod_read_word(0x80000008u + address + 4u * i) & 0xFFFFu);
                if (table_x + x <= 0 && table_x + x + w >= WIDTH)
                    word = (word & 0xFFFF0000u) | ((uint32_t)(x - shift) & 0xFFFFu);
            }
            if (single && (code & 0xFCu) == 0x60u) tile = i + 1u;
            if (code && code != 1u && (code < 0xE1u || code > 0xE6u)) single = 0;
            gpu_write_gp0(moves ? moved(word, shift, down) : word);
        }
        if (count == 4u) replay_repeats(from, address);
        address = tag;
    }
    return 0;
}

static int draw_picture(int from, int shift, int y) {
    const uint32_t env = drawn[from].env;
    const uint32_t color = psx_mod_read_byte(env + 24u) ?
        psx_mod_read_word(env + 24u) >> 8 & 0xFFFFFFu : 0u;
    const int down = y - half(env + 2u);
    table_x = half(env + 8u);
    const int ox = table_x + shift, oy = half(env + 10u) + down;
    gpu_write_gp0(0xE6000000u);
    gpu_write_gp0(0x02000000u | color);
    gpu_write_gp0((uint32_t)y << 16);
    gpu_write_gp0((uint32_t)HEIGHT << 16 | WIDTH);
    gpu_write_gp0(0xE2000000u);
    gpu_write_gp0(0xE3000000u | (uint32_t)y << 10);
    gpu_write_gp0(0xE4000000u | (uint32_t)(y + HEIGHT - 1) << 10 | (WIDTH - 1));
    gpu_write_gp0(0xE5000000u | ((uint32_t)oy & 0x7FFu) << 11 | ((uint32_t)ox & 0x7FFu));
    for (unsigned i = 0; i < drawn[from].lists; ++i)
        if (!replay(from, drawn[from].list[i], shift, down)) return 0;
    return 1;
}

static void read_columns(int first, int count, int x, int y) {
    for (int row = 0; row < HEIGHT; ++row)
        for (int i = 0; i < count; ++i) {
            const unsigned p = gpu_vram_peek(x + i, y + row);
            for (int c = 0; c < 3; ++c)
                pixels[row][first + i][c] = (uint8_t)((p >> (5 * c) & 31u) << 3);
        }
}

static void copy_column(int to, int from) {
    for (int row = 0; row < HEIGHT; ++row)
        if (from < 0) memset(pixels[row][to], 0, 3);
        else memcpy(pixels[row][to], pixels[row][from], 3);
}

/* `left`/`right`: visible side pixels, of which the outer `pad_*` hold no artwork. */
static int capture(struct CPUState *cpu, int left, int right, int pad_left, int pad_right) {
    /* On its last pass the field has already cleared the tables of the half it
     * would draw next, and its swirl starts from that older picture. The one the
     * player saw, with its tables, is in the half drawn last. */
    const int from = newest;
    if (from < 0) return 0;
    const int last = from ? LOWER : UPPER, spare = from ? UPPER : LOWER;
    if (!psx_mod_texture_banks_supported() || !drawn[from].env || !drawn[from].lists ||
        drawn[from].lists > LISTS || drawn[from].repeats > REPEATS) return 0;
    (void)psx_mod_call_guest(cpu, PSX_FN_DrawSync, 0x8000FB00u, 0, 0, 0, 0);
    const int origin = swirl.left * CELL, width = origin + WIDTH + swirl.right * CELL;
    int ok = 1;
    read_columns(origin, WIDTH, 0, last);
    for (int done = 0; ok && done < left; done += WIDTH) {
        const int n = left - done < WIDTH ? left - done : WIDTH;
        ok = draw_picture(from, done + n, spare);
        if (ok) read_columns(origin - done - n, n, 0, spare);
    }
    for (int done = 0; ok && done < right; done += WIDTH) {
        const int n = right - done < WIDTH ? right - done : WIDTH;
        ok = draw_picture(from, -WIDTH - done, spare);
        if (ok) read_columns(origin + WIDTH + done, n, 0, spare);
    }
    /* The game starts from either half and copies only the middle. */
    (void)draw_picture(from, 0, spare);
    if (!ok) return 0;
    const int inner_left = origin - left + pad_left, inner_right = origin + WIDTH + right - pad_right;
    for (int x = 0; x < inner_left; ++x)
        copy_column(x, x >= origin - left && !stretch ? -1 : inner_left);
    for (int x = inner_right; x < width; ++x)
        copy_column(x, x < origin + WIDTH + right && !stretch ? -1 : inner_right - 1);
    if (!stretch) {
        for (int x = 0; x < origin - left; ++x) if (pad_left) copy_column(x, -1);
        for (int x = origin + WIDTH + right; x < width; ++x) if (pad_right) copy_column(x, -1);
    }
    return 1;
}

static void black(int x, int width) {
    if (width <= 0) return;
    gpu_write_gp0(0x60000000u);
    gpu_write_gp0((uint32_t)x & 0xFFFFu);
    gpu_write_gp0((uint32_t)HEIGHT << 16 | (uint32_t)width);
}

/* One spare column, so the turning edge stays out of the picture. */
static int cells(int pixels_wide) {
    const int n = (pixels_wide + CELL - 1) / CELL + 1;
    return n < SIDE ? n : SIDE;
}

static int stock_swirl(void) {
    return psx_mod_game_started() && psx_mod_read_half(MODULE) == 2u &&
           psx_mod_read_word(0x80013F68u) == 0x02A02021u &&
           psx_mod_read_word(0x80013F6Cu) == 0x0C011063u &&
           psx_mod_read_word(0x80014180u) == 0x340600F0u &&
           psx_mod_read_word(0x80014230u) == 0x0C011032u;
}

static void start(struct CPUState *cpu, uint32_t address) {
    (void)address;
    const int margin = psx_mod_widescreen_view_x_margin();
    memset(&swirl, 0, sizeof swirl);
    if (margin <= 0 || !arena || !stock_swirl()) return;
    /* Keep the place of the last picture, but open the sides it left black. */
    int left = margin, right = margin, pad_left = 0, pad_right = 0, a, b;
    if (psx_mod_widescreen_view_reveal(&a, &b)) {
        const int total = 2 * margin;
        left = a < margin ? a : margin;
        right = b < total - left ? b : total - left;
        left = a < total - right ? a : total - right;
        pad_left = (total - left - right) / 2;
        pad_right = total - left - right - pad_left;
        left += pad_left;
        right += pad_right;
        psx_mod_set_widescreen_view_reveal(1, left, right);
    }
    swirl.on = 1;
    swirl.left = cells(left);
    swirl.right = cells(right);
    (void)psx_mod_forget_texture_bank_range(BANK_FIRST, BANK_COUNT);
    swirl.picture = left <= SIDE * CELL && right <= SIDE * CELL &&
                    capture(cpu, left, right, pad_left, pad_right);
    if (!stretch && (pad_left || pad_right)) {
        gpu_write_gp0(0xE3000000u | LOWER << 10);
        gpu_write_gp0(0xE4000000u | (LOWER + HEIGHT - 1) << 10 | (WIDTH - 1));
        gpu_write_gp0(0xE5000000u | LOWER << 11);
        black(-left, pad_left);
        black(WIDTH + right - pad_right, pad_right);
    }
    psx_mod_counter_add(swirl.picture ? "ff7.swirl.wide_picture" : "ff7.swirl.mirrored", 1);
}

typedef struct { float x, y; } Point;
static Point along(Point a, Point b, float t) {
    return (Point){a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t};
}
/* The game's grid, continued in a straight line outside it. */
static Point corner(int column, int row) {
    if (row < 0 || row > ROWS) return along(corner(column, 0), corner(column, ROWS), (float)row / ROWS);
    if (column < 0 || column > COLUMNS) return along(corner(0, row), corner(COLUMNS, row), (float)column / COLUMNS);
    const uint32_t p = GRID + 32u * (uint32_t)column + 4u * (uint32_t)row;
    return (Point){(float)half(p), (float)half(p + 2u)};
}
/* The turned picture leaves corners free, on a wide screen large ones. Rows
 * beyond the first and the last show the picture mirrored there. */
static int picture_row(int row, int *mirrored) {
    *mirrored = row < 0 || row >= ROWS;
    return row < 0 ? -1 - row : row >= ROWS ? 2 * ROWS - 1 - row : row;
}
static uint32_t screen(Point p) {
    return ((uint32_t)(int)floorf(p.y + 0.5f) & 0xFFFFu) << 16 |
           ((uint32_t)(int)floorf(p.x + 0.5f) & 0xFFFFu);
}

static void triangle(uint32_t list, uint32_t p, uint32_t color, uint32_t page, unsigned bank,
                     const uint32_t xy[3], const uint32_t uv[3]) {
    const uint32_t next = psx_mod_read_word(list);
    psx_mod_write_word(p, 9u << 24 | (next & 0xFFFFFFu));
    psx_mod_write_word(p + 4u, 0x36000000u | color);
    psx_mod_write_word(p + 8u, xy[0]);
    psx_mod_write_word(p + 12u, uv[0]);
    psx_mod_write_word(p + 16u, (uint32_t)(bank & 0xFFu) << 24 | color);
    psx_mod_write_word(p + 20u, xy[1]);
    psx_mod_write_word(p + 24u, page << 16 | uv[1]);
    psx_mod_write_word(p + 28u, (uint32_t)(bank >> 8) << 24 | color);
    psx_mod_write_word(p + 32u, xy[2]);
    psx_mod_write_word(p + 36u, uv[2]);
    psx_mod_write_word(list, (next & 0xFF000000u) | (p & 0xFFFFFFu));
    psx_mod_tag_world_primitive(p, 1);
}

/* Four columns of cells from the host picture, one spare pixel to the right and below. */
static int define_bank(unsigned id, int column) {
    static uint16_t texels[(HEIGHT + 1) * (GROUP * CELL + 1)];
    const int width = (swirl.left + COLUMNS + swirl.right) * CELL;
    const int first = (swirl.left + column) * CELL;
    unsigned n = 0;
    for (int row = 0; row <= HEIGHT; ++row)
        for (int i = 0; i <= GROUP * CELL; ++i) {
            const uint8_t *p = pixels[row < HEIGHT ? row : HEIGHT - 1]
                                     [first + i < width ? first + i : width - 1];
            texels[n++] = (uint16_t)(0x8000u | p[0] >> 3 | (p[1] >> 3) << 5 | (p[2] >> 3) << 10);
        }
    return psx_mod_define_texture_bank((uint16_t)id, GROUP * CELL + 1, HEIGHT + 1, texels);
}

static void drawn_corner(int column, int row, int out[2]) {
    const uint32_t xy = screen(corner(column, row));
    out[0] = (int16_t)xy + swirl.left * CELL;
    out[1] = (int16_t)(xy >> 16) + half(SWIRL_ENV + 10u) - LOWER;
}

/* One triangle of a cell; corner i shows texel (31 * u[i], 31 * v[i]) of it.
 * Whole pixels, and every result rounded down as the renderer does: over the
 * 79 passes any other rule leaves the sides brighter than the middle. */
static void blend_triangle(const int p[3][2], const int u[3], const int v[3], int x0, int y0,
                           const int gain[3], int additive) {
    const int width = (swirl.left + COLUMNS + swirl.right) * CELL;
    const int area = (p[1][0] - p[0][0]) * (p[2][1] - p[0][1]) - (p[2][0] - p[0][0]) * (p[1][1] - p[0][1]);
    if (!area) return;
    const int sign = area < 0 ? -1 : 1;
    int low[2], high[2], step[3][2], tie[3];
    for (int k = 0; k < 2; ++k) {
        low[k] = high[k] = p[0][k];
        for (int i = 1; i < 3; ++i) {
            if (p[i][k] < low[k]) low[k] = p[i][k];
            if (p[i][k] > high[k]) high[k] = p[i][k];
        }
        if (low[k] < 0) low[k] = 0;
    }
    if (high[0] >= width) high[0] = width - 1;
    if (high[1] >= HEIGHT) high[1] = HEIGHT - 1;
    for (int i = 0; i < 3; ++i) { /* the edge across from corner i; left and top edges own their pixels */
        const int *a = p[(i + 1) % 3], *b = p[(i + 2) % 3];
        step[i][0] = sign * (a[1] - b[1]);
        step[i][1] = sign * (b[0] - a[0]);
        tie[i] = step[i][0] > 0 || (step[i][0] == 0 && step[i][1] > 0) ? 0 : 1;
    }
    for (int y = low[1]; y <= high[1]; ++y)
        for (int x = low[0]; x <= high[0]; ++x) {
            int weight[3], inside = 1;
            for (int i = 0; i < 3 && inside; ++i) {
                const int *a = p[(i + 1) % 3];
                weight[i] = step[i][0] * (x - a[0]) + step[i][1] * (y - a[1]);
                inside = weight[i] >= tie[i];
            }
            if (!inside) continue;
            const int whole = sign * area;
            const uint8_t *from =
                before[y0 + (CELL - 1) * (weight[0] * v[0] + weight[1] * v[1] + weight[2] * v[2]) / whole]
                      [x0 + (CELL - 1) * (weight[0] * u[0] + weight[1] * u[1] + weight[2] * u[2]) / whole];
            for (int c = 0; c < 3; ++c) {
                const float add = fminf((float)(from[c] * gain[c]) / 128.0f, 255.0f), old = pixels[y][x][c];
                const int f = (int)(additive ? old + add * (64.0f / 255.0f) : (old + add) * (128.0f / 255.0f));
                pixels[y][x][c] = (uint8_t)(f > 255 ? 255 : f);
            }
        }
}

/* The blend the game's grid is about to do, on the host picture. */
static void advance(uint32_t color, int additive) {
    const int width = (swirl.left + COLUMNS + swirl.right) * CELL;
    int gain[3];
    for (int c = 0; c < 3; ++c) gain[c] = (int)(color >> (8 * c) & 0xFFu);
    /* The game's copy holds 5 bits per colour and gets darker by it. */
    for (int y = 0; y < HEIGHT; ++y)
        for (int x = 0; x < width; ++x)
            for (int c = 0; c < 3; ++c) before[y][x][c] = pixels[y][x][c] & 0xF8u;
    for (int column = -swirl.left; column < COLUMNS + swirl.right; ++column)
        for (int row = -BEYOND; row < ROWS + BEYOND; ++row) {
            int p[4][2], m;
            for (int i = 0; i < 4; ++i) drawn_corner(column + (i & 1), row + (i >> 1), p[i]);
            const int x0 = (column + swirl.left) * CELL, y0 = picture_row(row, &m) * CELL;
            blend_triangle((const int (*)[2])p, (const int[]){0, 1, 0}, (const int[]){m, m, !m}, x0, y0, gain, additive);
            blend_triangle((const int (*)[2])(p + 1), (const int[]){1, 0, 1}, (const int[]){m, !m, !m}, x0, y0, gain, additive);
        }
}

static void link(struct CPUState *cpu, uint32_t address) {
    (void)address;
    const int margin = psx_mod_widescreen_view_x_margin();
    const uint32_t list = cpu->gpr[21];
    if (margin <= 0 || !arena || !stock_swirl() ||
        (list != 0x8019C000u && list != 0x8019CAF4u)) return;
    if (!swirl.on) { /* a state loaded in the middle of the swirl */
        memset(&swirl, 0, sizeof swirl);
        swirl.on = 1;
        swirl.left = swirl.right = cells(margin);
    }
    swirl.idle = 0;
    const uint32_t color = psx_mod_read_word(list + 8u) & 0xFFFFFFu;
    const uint32_t blend = psx_mod_read_word(list + 24u) >> 16 & 0x60u;
    uint32_t packet = arena + swirl.half * HALF_ARENA;
    swirl.half ^= 1u;
    for (int part = 0; part < 3; ++part) { /* left, right, above and below the game's own cells */
        const int middle = part == 2;
        const int count = middle ? COLUMNS : part ? swirl.right : swirl.left;
        const int first = middle ? 0 : part ? COLUMNS : -count;
        for (int i = 0; i < count; ++i) {
            const int column = first + i, group = i / GROUP * GROUP;
            int bank = 0;
            if (swirl.picture && !middle) {
                bank = (int)(BANK_FIRST + swirl.bank);
                if (i == group && (swirl.bank >= BANK_COUNT || !define_bank((unsigned)bank, first + group))) {
                    swirl.picture = 0;
                    bank = 0;
                } else if (i + 1 == count || i % GROUP == GROUP - 1) ++swirl.bank;
            }
            unsigned u0, u1, page = 0x100u | blend, top;
            if (bank) {
                u0 = (unsigned)(i - group) * CELL;
                u1 = u0 + CELL - 1;
                top = 0;
            } else {
                int from = ((column % (2 * COLUMNS)) + 2 * COLUMNS) % (2 * COLUMNS);
                const int mirrored = from >= COLUMNS;
                if (mirrored) from = 2 * COLUMNS - 1 - from;
                u0 = (unsigned)from * CELL & 63u;
                u1 = u0 + CELL - 1;
                page |= (unsigned)from * CELL >> 6;
                if (mirrored) { const unsigned t = u0; u0 = u1; u1 = t; }
                top = UPPER;
            }
            for (int row = -BEYOND; row < ROWS + BEYOND; ++row) {
                if (middle && row == 0) row = ROWS;
                int m;
                const unsigned edge = top + (unsigned)picture_row(row, &m) * CELL;
                const unsigned v0 = edge + (m ? CELL - 1 : 0), v1 = edge + (m ? 0 : CELL - 1);
                const uint32_t a = screen(corner(column, row)), b = screen(corner(column + 1, row));
                const uint32_t c = screen(corner(column, row + 1)), d = screen(corner(column + 1, row + 1));
                triangle(list, packet, color, page, (unsigned)bank,
                         (const uint32_t[]){a, b, c}, (const uint32_t[]){v0 << 8 | u0, v0 << 8 | u1, v1 << 8 | u0});
                triangle(list, packet + PACKET, color, page, (unsigned)bank,
                         (const uint32_t[]){b, c, d}, (const uint32_t[]){v0 << 8 | u1, v1 << 8 | u0, v1 << 8 | u1});
                packet += 2 * PACKET;
            }
        }
    }
    if (swirl.picture) advance(color, blend == 0x60u);
}

static void finish(void) {
    swirl.on = 0;
    drawn[0].lists = drawn[1].lists = 0;
    psx_mod_set_widescreen_view_reveal(0, 0, 0);
    (void)psx_mod_forget_texture_bank_range(BANK_FIRST, BANK_COUNT);
}

/* Ends with the first battle picture, or when the battle is abandoned. */
static void watch(void) {
    if (!swirl.on) return;
    const int ready = psx_mod_read_word(0x800D2538u) == 0x3C02800Fu &&
                      psx_mod_read_word(0x800D253Cu) == 0x8C4201DCu &&
                      psx_mod_read_word(0x800B3954u) == 0xA0226F64u;
    /* BATTLE loads while the swirl still turns, and until it clears its
     * variables this byte holds anything. Count it only after it was 0, or
     * when the swirl has long stopped. */
    const int drawing = ready && psx_mod_read_byte(0x80166F64u);
    if (ready && !drawing) swirl.cleared = 1;
    ++swirl.idle;
    if (psx_mod_game_started() && psx_mod_read_half(MODULE) == 2u &&
        !(drawing && (swirl.cleared || swirl.idle > 300))) return;
    finish();
}

/* The battle opens like a curtain: four shaded black strips, x 0..320. */
static void curtain(struct CPUState *cpu, uint32_t address) {
    (void)address;
    const int margin = psx_mod_widescreen_view_x_margin();
    if (margin <= 0 || !psx_mod_game_started() || psx_mod_read_half(MODULE) != 2u ||
        cpu->gpr[4] != 0u || cpu->gpr[6] != WIDTH ||
        psx_mod_read_word(CURTAIN + 8u) != 0x00809821u) return; /* move s3,a0 */
    /* The first battle picture: centred, no longer at the field's place. */
    if (swirl.on) finish();
    cpu->gpr[4] = (uint32_t)-margin;
    cpu->gpr[6] = (uint32_t)(WIDTH + 2 * margin);
    psx_mod_tag_world_primitive(psx_mod_read_word(0x80163C74u) + 0x360u, 1);
}

PSX_MOD_CONSTRUCTOR(register_ff7_swirl) {
    (void)psx_mod_register_function_entry_plugin(FF7_WIDESCREEN_PLUGIN, DRAW_ENV, note_env);
    (void)psx_mod_register_function_entry_plugin(FF7_WIDESCREEN_PLUGIN, DRAW_LIST, note_list);
    (void)psx_mod_register_function_entry_plugin(FF7_WIDESCREEN_PLUGIN, SWIRL_START, start);
    (void)psx_mod_register_instruction_plugin(FF7_WIDESCREEN_PLUGIN, SWIRL_LINK, 0x00009821u, link);
    (void)psx_mod_register_instruction_plugin(FF7_WIDESCREEN_PLUGIN, CURTAIN, 0x27BDFFC0u, curtain);
    (void)psx_mod_register_vblank_plugin(FF7_WIDESCREEN_PLUGIN, watch);
}
