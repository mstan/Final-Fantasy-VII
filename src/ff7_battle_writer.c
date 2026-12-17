#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic ignored "-Wunknown-pragmas"
#endif
#pragma STDC FP_CONTRACT OFF
#include "ff7_battle_writer.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "ff7_detmath.h"

#define PIKACHU_HEIGHT_UNITS 350.0
#define TEX_PAGE_WORD 0x25
#define ATLAS_W 176
#define ATLAS_H 64
#define GOURAUD_TRI 0x30
#define STRETCH_MIN_UNITS 8.0
#define MAX_BONES 47
#define BODY_SLOTS 52
#define MAXB 128               /* bone scratch capacity */
#define MAXROT 64
#define MAXFRAMES 64
#define NJ SSB_JOINTS
#define CLUT_COLOURS (16 - 1)  /* entry 0 is transparent, see FF7_BATTLE_CLUT_ROWS */

static const uint8_t NULL_MOTION[4] = {0x30, 0x1a, 0x00, 0x00};
static const int ROOT_ANGLES[3] = {0, 0, 0};
static const double DOWN[3] = {0.0, 0.0, -1.0};

enum { KIND_JOINT, KIND_STRETCH, KIND_STRETCH2, KIND_CONNECTOR };
enum { XZ_LOCAL, XZ_ZERO, XZ_SEPH, XZ_SEPH_LOCAL };

typedef struct PlanSlot {
    int slot;
    const char *clip;
    int frames;
    int has_window, w0, w1;
    int loop;
    int xz;
    int auto_lo, auto_hi;      /* 0/0 = none */
    int reverse;
} PlanSlot;

static const PlanSlot PLAN[] = {
    {0, "Idle", 30, 0, 0, 0, 1, XZ_LOCAL, 60, 140, 0},
    {1, "Sleep", 30, 0, 0, 0, 1, XZ_LOCAL, 0, 0, 0},
    {2, "Win1", 45, 0, 0, 0, 0, XZ_LOCAL, 0, 0, 0},
    {3, "ShieldOn", 6, 1, 0, 4, 0, XZ_SEPH, 0, 0, 0},
    {4, "ShieldOff", 6, 0, 0, 0, 0, XZ_SEPH, 0, 0, 0},
    {5, "JumpB", 16, 0, 0, 0, 0, XZ_ZERO, 0, 0, 0},
    {6, "NeutralSpecialGround", 9, 0, 0, 0, 0, XZ_LOCAL, 0, 0, 0},
    {7, "Run", 6, 0, 0, 0, 1, XZ_ZERO, 0, 0, 0},
    {8, "ShieldOn", 1, 1, 4, 4, 0, XZ_ZERO, 0, 0, 0},
    {9, "LightItemPickup", 14, 0, 0, 0, 0, XZ_ZERO, 0, 0, 0},
    {10, "LightItemPickup", 15, 0, 0, 0, 0, XZ_ZERO, 0, 0, 0},
    {12, "DownSpecialStart", 23, 0, 0, 0, 0, XZ_LOCAL, 0, 0, 0},
    {13, "DownSpecialStart", 6, 1, 24, 24, 0, XZ_LOCAL, 0, 0, 0},
    {14, "DownSpecialEnd", 7, 0, 0, 0, 0, XZ_LOCAL, 0, 0, 0},
    {15, "Damaged1", 9, 0, 0, 0, 0, XZ_ZERO, 0, 0, 0},
    {16, "DownBackD", 19, 0, 0, 0, 0, XZ_ZERO, 0, 0, 1},
    {24, "Idle", 7, 1, 0, 12, 0, XZ_SEPH, 0, 0, 0},
    {25, "Idle", 3, 1, 0, 4, 0, XZ_SEPH, 0, 0, 0},
    {26, "Dash", 5, 0, 0, 0, 0, XZ_SEPH, 0, 0, 0},
    {27, "FTilt", 3, 1, 0, 12, 0, XZ_SEPH_LOCAL, 0, 0, 0},
    {28, "JumpB", 8, 0, 0, 0, 0, XZ_SEPH, 0, 0, 0},
    {29, "Run", 5, 0, 0, 0, 1, XZ_SEPH, 0, 0, 0},
    {30, "FTilt", 2, 1, 14, 30, 0, XZ_SEPH_LOCAL, 0, 0, 0},
};
#define NPLAN ((int)(sizeof PLAN / sizeof PLAN[0]))
static const int SCRIPT_PATCHES[][4] = {{1, 0, 0, 1}, {2, 0, 0, 16}, {5, 0, 0, 15},
                                        {6, 0, 0, 15}, {6, 1, 0, 15}, {7, 0, 0, 15}};

/* ------------------------------------------------------------------ small helpers */
static uint32_t le16(const uint8_t *b, size_t o) { return (uint32_t)b[o] | ((uint32_t)b[o + 1] << 8); }
static uint32_t le32(const uint8_t *b, size_t o) {
    return (uint32_t)b[o] | ((uint32_t)b[o + 1] << 8) | ((uint32_t)b[o + 2] << 16) | ((uint32_t)b[o + 3] << 24);
}

/* ------------------------------------------------------------------ palettes */
static unsigned rgb555_opaque(const uint8_t c[4]) {
    unsigned w = (unsigned)(c[0] >> 3) | ((unsigned)(c[1] >> 3) << 5) | ((unsigned)(c[2] >> 3) << 10);
    return w ? w : 0x0421u;    /* 0x0000 would be transparent on PS1 */
}

static int colour_dist(unsigned a, unsigned b) {
    int d = 0;
    for (int s = 0; s <= 10; s += 5) {
        int t = (int)((a >> s) & 31u) - (int)((b >> s) & 31u);
        d += t * t;
    }
    return d;
}

static int colour_find(const unsigned *cols, int n, unsigned w) {
    for (int i = 0; i < n; i++) if (cols[i] == w) return i;
    return -1;
}

/* Merge the nearest pair (first minimum in list order) until n <= budget; orig/rep map every
 * original colour to the colour it was kept as. */
static int reduce_colours(unsigned *cols, int n, int budget, unsigned *orig, unsigned *rep) {
    for (int i = 0; i < n; i++) orig[i] = rep[i] = cols[i];
    int nrep = n;
    while (n > budget) {
        int bd = -1, bi = 0, bj = 1;
        for (int i = 0; i < n; i++)
            for (int j = i + 1; j < n; j++) {
                int d = colour_dist(cols[i], cols[j]);
                if (bd < 0 || d < bd) { bd = d; bi = i; bj = j; }
            }
        unsigned gone = cols[bj];
        memmove(&cols[bj], &cols[bj + 1], sizeof cols[0] * (size_t)(n - bj - 1));
        n--;
        for (int k = 0; k < nrep; k++) if (rep[k] == gone) rep[k] = cols[bi];
    }
    return n;
}

int ff7_battle_pack_palettes(int ntex, const uint16_t (*words_in)[16], const uint8_t *const *idx, const int *nidx,
                             uint16_t rows_out[FF7_BATTLE_CLUT_ROWS][16], int *nrows_out, int *row_of,
                             uint8_t (*maps)[16], PkErr *e) {
    if (ntex < 0 || ntex > 64) return pk_fail(e, "too many textures");
    for (int budget = CLUT_COLOURS; budget > 0; budget--) {
        unsigned rows[64][CLUT_COLOURS];
        int rown[64], nrows = 0;
        for (int oi = 0; oi < ntex; oi++) {
            unsigned words[16], cols[16], orig[16], rep[16];
            int used[16] = {0}, ncols = 0;
            for (int k = 0; k < 16; k++) words[k] = words_in[oi][k];
            for (int i = 0; i < nidx[oi]; i++) used[idx[oi][i] & 15] = 1;
            for (int k = 0; k < 16; k++)
                if (used[k] && colour_find(cols, ncols, words[k]) < 0) cols[ncols++] = words[k];
            int nrep = ncols;
            ncols = reduce_colours(cols, ncols, budget, orig, rep);
            int r = -1;
            for (int ri = 0; ri < nrows && r < 0; ri++) {
                int extra = 0;
                for (int i = 0; i < ncols; i++) if (colour_find(rows[ri], rown[ri], cols[i]) < 0) extra++;
                if (rown[ri] + extra <= CLUT_COLOURS) {
                    for (int i = 0; i < ncols; i++)
                        if (colour_find(rows[ri], rown[ri], cols[i]) < 0) rows[ri][rown[ri]++] = cols[i];
                    r = ri;
                }
            }
            if (r < 0) {
                memcpy(rows[nrows], cols, sizeof cols[0] * (size_t)ncols);
                rown[nrows] = ncols;
                r = nrows++;
            }
            row_of[oi] = r;
            memset(maps[oi], 0, 16);
            for (int k = 0; k < 16; k++) {
                if (!used[k]) continue;
                int o = colour_find(orig, nrep, words[k]);
                maps[oi][k] = (uint8_t)(colour_find(rows[r], rown[r], rep[o]) + 1);
            }
        }
        if (nrows <= FF7_BATTLE_CLUT_ROWS) {
            for (int ri = 0; ri < nrows; ri++) {
                rows_out[ri][0] = 0;
                for (int k = 0; k < CLUT_COLOURS; k++) rows_out[ri][k + 1] = (uint16_t)(k < rown[ri] ? rows[ri][k] : 0u);
            }
            *nrows_out = nrows;
            return 0;
        }
    }
    return pk_fail(e, "textures do not fit the battle CLUT rows");
}

/* ------------------------------------------------------------------ parts */
typedef struct TexTri { uint16_t a, b, c, d; uint8_t u0, v0; uint16_t clut; uint8_t u1, v1, u2, v2; } TexTri;
typedef struct ColTri { uint16_t a, b, c, d; uint8_t col[12]; } ColTri;

typedef int16_t Vtx[3];

typedef struct Part {
    Vtx *v;                    /* x y z (pad is always 0) */
    int nv, capv;
    TexTri *tt; int ntt, captt;
    ColTri *ct; int nct, capct;
} Part;

typedef struct Bone { int parent, length; Part *part; } Bone;

static void part_free(Part *p) {
    free(p->v); free(p->tt); free(p->ct);
    memset(p, 0, sizeof *p);
}

#define GROW(ptr, n, cap, T)                                                             \
    do {                                                                                 \
        if ((n) == (cap)) {                                                              \
            int nc_ = (cap) ? (cap) * 2 : 64;                                            \
            T *np_ = (T *)realloc((ptr), sizeof(T) * (size_t)nc_);                       \
            if (!np_) return pk_fail(e, "out of memory");                                \
            (ptr) = np_;                                                                 \
            (cap) = nc_;                                                                 \
        }                                                                                \
    } while (0)

static int part_vid(Part *p, const double q[3], unsigned *idx8, PkErr *e) {
    int64_t key[3];
    for (int k = 0; k < 3; k++) {
        key[k] = dm_rint_i(q[k]);
        if (key[k] < -32768 || key[k] > 32767) return pk_fail(e, "vertex out of int16 range");
    }
    for (int i = 0; i < p->nv; i++)
        if (p->v[i][0] == key[0] && p->v[i][1] == key[1] && p->v[i][2] == key[2]) { *idx8 = (unsigned)i * 8u; return 0; }
    GROW(p->v, p->nv, p->capv, Vtx);
    for (int k = 0; k < 3; k++) p->v[p->nv][k] = (int16_t)key[k];
    p->nv++;
    *idx8 = (unsigned)(p->nv - 1) * 8u;
    if (*idx8 > 65535u) return pk_fail(e, "vertex index out of range");
    return 0;
}

static int part_pack(const Part *p, PkBytes *o) {
    int rc = 0;
    rc |= pk_bytes_put_u32(o, (uint32_t)(8 * p->nv));
    for (int i = 0; i < p->nv; i++) {
        for (int k = 0; k < 3; k++) rc |= pk_bytes_put_u16(o, (unsigned)(uint16_t)p->v[i][k]);
        rc |= pk_bytes_put_u16(o, 0);
    }
    rc |= pk_bytes_put_u16(o, (unsigned)p->ntt);
    rc |= pk_bytes_put_u16(o, TEX_PAGE_WORD);
    for (int i = 0; i < p->ntt; i++) {
        const TexTri *t = &p->tt[i];
        rc |= pk_bytes_put_u16(o, t->a); rc |= pk_bytes_put_u16(o, t->b);
        rc |= pk_bytes_put_u16(o, t->c); rc |= pk_bytes_put_u16(o, t->d);
        rc |= pk_bytes_put_u8(o, t->u0); rc |= pk_bytes_put_u8(o, t->v0);
        rc |= pk_bytes_put_u16(o, t->clut);
        rc |= pk_bytes_put_u8(o, t->u1); rc |= pk_bytes_put_u8(o, t->v1);
        rc |= pk_bytes_put_u8(o, t->u2); rc |= pk_bytes_put_u8(o, t->v2);
    }
    rc |= pk_bytes_put_u16(o, 0); rc |= pk_bytes_put_u16(o, 0);              /* TEXQUAD: empty */
    rc |= pk_bytes_put_u16(o, (unsigned)p->nct); rc |= pk_bytes_put_u16(o, 0);
    for (int i = 0; i < p->nct; i++) {
        const ColTri *t = &p->ct[i];
        rc |= pk_bytes_put_u16(o, t->a); rc |= pk_bytes_put_u16(o, t->b);
        rc |= pk_bytes_put_u16(o, t->c); rc |= pk_bytes_put_u16(o, t->d);
        rc |= pk_bytes_put(o, t->col, 12);
    }
    rc |= pk_bytes_put_u16(o, 0); rc |= pk_bytes_put_u16(o, 0);              /* COLQUAD: empty */
    return rc ? -1 : 0;
}

/* Part of the minimal weapon (TEXTRI pcs word 0x25 even when empty; COLTRI pcs 0). */
static int minimal_weapon_bytes(PkBytes *o) {
    int rc = 0;
    rc |= pk_bytes_put_u32(o, 0);
    rc |= pk_bytes_put_u16(o, 0); rc |= pk_bytes_put_u16(o, (unsigned)(uint16_t)-25); rc |= pk_bytes_put_u32(o, 12);
    rc |= pk_bytes_put_u32(o, 24);
    rc |= pk_bytes_put_zero(o, 24);
    rc |= pk_bytes_put_u16(o, 0); rc |= pk_bytes_put_u16(o, TEX_PAGE_WORD);
    rc |= pk_bytes_put_u16(o, 0); rc |= pk_bytes_put_u16(o, 0);
    rc |= pk_bytes_put_u16(o, 1); rc |= pk_bytes_put_u16(o, 0);
    {
        uint8_t prim[20] = {0, 0, 8, 0, 16, 0, 0, 0, 0, 0, 0, GOURAUD_TRI, 0, 0, 0, 0, 0, 0, 0, 0};
        rc |= pk_bytes_put(o, prim, 20);
    }
    rc |= pk_bytes_put_u16(o, 0); rc |= pk_bytes_put_u16(o, 0);
    return rc ? -1 : 0;
}

/* ------------------------------------------------------------------ LZS */
static int lzs_decompress(const uint8_t *raw, size_t n, uint8_t **out, size_t *out_n, PkErr *e) {
    const size_t limit = 2u * 1024u * 1024u;
    if (n < 4 || le32(raw, 0) != n - 4) return pk_fail(e, "LZS compressed-size header mismatch");
    uint8_t ring[4096];
    memset(ring, 0, sizeof ring);
    uint8_t *buf = (uint8_t *)malloc(limit);
    if (!buf) return pk_fail(e, "out of memory");
    size_t len = 0, cursor = 4;
    unsigned position = 0xFEE;
    while (cursor < n) {
        unsigned flags = raw[cursor++];
        if (cursor == n) { free(buf); return pk_fail(e, "LZS flag byte without a token"); }
        for (int bit = 0; bit < 8; bit++) {
            if (cursor == n) break;
            int is_lit;
            unsigned literal = 0, source = 0, count;
            if (flags & (1u << bit)) {
                is_lit = 1; count = 1;
                literal = raw[cursor++];
            } else {
                if (cursor + 2 > n) { free(buf); return pk_fail(e, "Truncated LZS backreference"); }
                unsigned low = raw[cursor], high = raw[cursor + 1];
                cursor += 2;
                is_lit = 0;
                source = low | ((high & 0xF0u) << 4);
                count = (high & 15u) + 3u;
            }
            if (len + count > limit) { free(buf); return pk_fail(e, "LZS output exceeds configured limit"); }
            for (unsigned k = 0; k < count; k++) {
                uint8_t value = is_lit ? (uint8_t)literal : ring[source];
                buf[len++] = value;
                ring[position] = value;
                position = (position + 1) & 4095u;
                if (!is_lit) source = (source + 1) & 4095u;
            }
        }
    }
    *out = buf;
    *out_n = len;
    return 0;
}

static int lzs_compress(const uint8_t *data, size_t n, PkBytes *out, PkErr *e) {
    int rc = -1;
    uint32_t *prev = (uint32_t *)malloc(sizeof(uint32_t) * (n ? n : 1));
    uint32_t *head = (uint32_t *)malloc(sizeof(uint32_t) * 65536u);
    PkBytes body = {0};
    if (!prev || !head) { pk_fail(e, "out of memory"); goto done; }
    for (size_t i = 0; i < 65536u; i++) head[i] = 0xFFFFFFFFu;
    size_t i = 0, flags_pos = 0;
    int bit = 8;
    while (i < n) {
        if (bit == 8) {
            flags_pos = body.n;
            if (pk_bytes_put_u8(&body, 0)) { pk_fail(e, "out of memory"); goto done; }
            bit = 0;
        }
        int best_len = 0;
        size_t best_j = 0;
        if (i + 3 <= n) {
            unsigned h = (((unsigned)data[i] << 8) ^ ((unsigned)data[i + 1] << 4) ^ (unsigned)data[i + 2] ^
                          ((unsigned)data[i + 2] << 11)) & 0xFFFFu;
            for (uint32_t j = head[h]; j != 0xFFFFFFFFu; j = prev[j]) {
                if (i - j >= 4096) break;
                if (data[j] != data[i] || data[j + 1] != data[i + 1] || data[j + 2] != data[i + 2]) continue;
                int ln = 0;
                while (ln < 18 && i + (size_t)ln < n && data[j + (size_t)ln] == data[i + (size_t)ln]) ln++;
                if (ln > best_len) {
                    best_len = ln;
                    best_j = j;
                    if (ln == 18) break;
                }
            }
        }
        size_t step;
        if (best_len >= 3) {
            unsigned src = (0xFEEu + (unsigned)best_j) & 4095u;
            pk_bytes_put_u8(&body, src & 255u);
            pk_bytes_put_u8(&body, ((src >> 4) & 0xF0u) | (unsigned)(best_len - 3));
            step = (size_t)best_len;
        } else {
            body.p[flags_pos] = (uint8_t)(body.p[flags_pos] | (1u << bit));
            pk_bytes_put_u8(&body, data[i]);
            step = 1;
        }
        bit++;
        size_t stop = i + step < n - 2 ? i + step : (n >= 2 ? n - 2 : 0);
        if (n < 2) stop = 0;
        for (size_t k = i; k < stop; k++) {
            unsigned h = (((unsigned)data[k] << 8) ^ ((unsigned)data[k + 1] << 4) ^ (unsigned)data[k + 2] ^
                          ((unsigned)data[k + 2] << 11)) & 0xFFFFu;
            prev[k] = head[h];
            head[h] = (uint32_t)k;
        }
        i += step;
    }
    if (pk_bytes_put_u32(out, (uint32_t)body.n) || pk_bytes_put(out, body.p, body.n)) {
        pk_fail(e, "out of memory");
        goto done;
    }
    rc = 0;
done:
    pk_bytes_free(&body);
    free(prev);
    free(head);
    return rc;
}

/* ------------------------------------------------------------------ sections / TIM detect */
typedef struct Sections { size_t off[257], n; } Sections;   /* off[i]..off[i+1] */

static int sections_parse(const uint8_t *d, size_t n, Sections *s, PkErr *e) {
    if (n < 12) return pk_fail(e, "Truncated battle model header");
    uint32_t count = le32(d, 0);
    if (!(3 <= count && count <= 256) || 4 + (size_t)count * 4 > n) return pk_fail(e, "Invalid battle model section count");
    for (uint32_t i = 0; i < count; i++) s->off[i] = le32(d, 4 + 4 * (size_t)i);
    s->off[count] = n;
    s->n = count;
    if (s->off[0] != 4 + (size_t)count * 4) return pk_fail(e, "Battle model first section does not follow its offset table");
    for (uint32_t i = 0; i < count; i++)
        if (s->off[i] >= s->off[i + 1] || s->off[i] % 4) return pk_fail(e, "Invalid battle model section extents");
    return 0;
}

static int is_tim(const uint8_t *d, size_t n) {
    if (n < 20 || le32(d, 0) != 16 || (le32(d, 4) & ~15u)) return 0;
    uint32_t flags = le32(d, 4);
    size_t offset = 8;
    for (int k = 0; k < (flags & 8 ? 2 : 1); k++) {
        if (offset + 12 > n) return 0;
        uint32_t length = le32(d, offset);
        uint32_t width = le16(d, offset + 8), height = le16(d, offset + 10);
        if ((uint64_t)length != 12u + (uint64_t)width * height * 2u || offset + length > n) return 0;
        offset += length;
    }
    return offset == n;
}

/* ------------------------------------------------------------------ template (SEFIROS) */
typedef struct Template {
    uint8_t *decoded;
    size_t decoded_n;
    int nbones;
    Bone *bones;
    Part *parts;
    const uint8_t *settings;
    size_t settings_n;
    int nmotions;
    const uint8_t *mot[256];
    size_t motn[256];
    int nweapons;
} Template;

static void template_free(Template *t) {
    for (int i = 0; i < t->nbones; i++) part_free(&t->parts[i]);
    free(t->parts); free(t->bones); free(t->decoded);
    memset(t, 0, sizeof *t);
}

static int parse_part(const uint8_t *b, size_t n, size_t off, Part *p, PkErr *e) {
    if (off + 4 > n) return pk_fail(e, "part truncated");
    uint32_t pool = le32(b, off);
    if (pool % 8) return pk_fail(e, "vertex pool size not a multiple of 8");
    size_t c = off + 4;
    if (c + pool > n) return pk_fail(e, "part truncated");
    for (uint32_t i = 0; i < pool / 8; i++) {
        GROW(p->v, p->nv, p->capv, Vtx);
        for (int k = 0; k < 3; k++) p->v[p->nv][k] = (int16_t)le16(b, c + 8 * (size_t)i + 2 * (size_t)k);
        p->nv++;
    }
    c += pool;
    static const size_t psize[4] = {16, 20, 20, 24};
    for (int g = 0; g < 4; g++) {
        if (c + 4 > n) return pk_fail(e, "part truncated");
        uint32_t count = le16(b, c);
        c += 4;
        if (c + (size_t)count * psize[g] > n) return pk_fail(e, "part truncated");
        for (uint32_t i = 0; i < count; i++) {
            const uint8_t *q = b + c + (size_t)i * psize[g];
            if (g == 0) {
                GROW(p->tt, p->ntt, p->captt, TexTri);
                TexTri *t = &p->tt[p->ntt++];
                t->a = (uint16_t)le16(q, 0); t->b = (uint16_t)le16(q, 2); t->c = (uint16_t)le16(q, 4);
                t->d = (uint16_t)le16(q, 6);
            } else if (g == 2) {
                GROW(p->ct, p->nct, p->capct, ColTri);
                ColTri *t = &p->ct[p->nct++];
                t->a = (uint16_t)le16(q, 0); t->b = (uint16_t)le16(q, 2); t->c = (uint16_t)le16(q, 4);
                t->d = (uint16_t)le16(q, 6);
            }
        }
        c += (size_t)count * psize[g];
    }
    return 0;
}

static int template_load(Template *t, const uint8_t *lzs, size_t n, PkErr *e) {
    memset(t, 0, sizeof *t);
    if (lzs_decompress(lzs, n, &t->decoded, &t->decoded_n, e)) return -1;
    Sections s;
    if (sections_parse(t->decoded, t->decoded_n, &s, e)) goto fail;
    int ti = -1;
    for (size_t i = 2; i < s.n; i++)
        if (is_tim(t->decoded + s.off[i], s.off[i + 1] - s.off[i])) { ti = (int)i; break; }
    if (ti < 0) { pk_fail(e, "no TIM section in template"); goto fail; }
    const uint8_t *sk = t->decoded + s.off[0];
    size_t skn = s.off[1] - s.off[0];
    if (skn < 4) { pk_fail(e, "skeleton truncated"); goto fail; }
    uint32_t nb = le32(sk, 0);
    if (12 + 8 * (size_t)nb > skn) { pk_fail(e, "skeleton truncated"); goto fail; }
    t->nbones = (int)nb;
    t->bones = (Bone *)calloc(nb ? nb : 1, sizeof(Bone));
    t->parts = (Part *)calloc(nb ? nb : 1, sizeof(Part));
    if (!t->bones || !t->parts) { pk_fail(e, "out of memory"); goto fail; }
    for (uint32_t i = 1; i <= nb; i++) {
        size_t rec = 4 + 8 * (size_t)i;
        t->bones[i - 1].parent = (int)le16(sk, rec);
        int len = (int)le16(sk, rec + 2);
        t->bones[i - 1].length = len >= 32768 ? len - 65536 : len;
        uint32_t po = le32(sk, rec + 4);
        if (po) {
            if (parse_part(sk, skn, po, &t->parts[i - 1], e)) goto fail;
            t->bones[i - 1].part = &t->parts[i - 1];
        }
    }
    t->settings = t->decoded + s.off[1];
    t->settings_n = s.off[2] - s.off[1];
    t->nmotions = ti - 2;
    for (int i = 0; i < t->nmotions; i++) {
        t->mot[i] = t->decoded + s.off[2 + i];
        t->motn[i] = s.off[3 + i] - s.off[2 + i];
    }
    t->nweapons = (int)s.n - ti - 1;
    return 0;
fail:
    template_free(t);
    return -1;
}

/* ------------------------------------------------------------------ motions */
typedef struct BitR { const uint8_t *d; size_t nbits, pos; int bad; } BitR;

static int bitr_read(BitR *b, unsigned count, int is_signed) {
    if (count < 1 || count > 24 || b->pos + count > b->nbits) { b->bad = 1; return 0; }
    uint32_t v = 0;
    for (unsigned i = 0; i < count; i++) {
        v = (v << 1) | (uint32_t)((b->d[b->pos >> 3] >> (7 - (b->pos & 7))) & 1);
        b->pos++;
    }
    if (is_signed && (v & (1u << (count - 1)))) return (int)v - (int)(1u << count);
    return (int)v;
}

typedef struct Frame { int pos[3]; int ang[MAXROT][3]; } Frame;

/* Decodes only what the converter needs: every frame's position and frame 0's angles. */
static int decode_motion(const uint8_t *data, size_t n, int rotations, int **pos_out, int *nframes,
                         int first_ang[MAXROT][3], PkErr *e) {
    if (n < 5) return pk_fail(e, "motion truncated");
    if (rotations > MAXROT) return pk_fail(e, "too many rotations");
    unsigned frames = le16(data, 0), size = le16(data, 2), key = data[4];
    if (key > 11) return pk_fail(e, "bad motion key");
    size_t avail = n - 5 < size ? n - 5 : size;
    BitR b = {data + 5, avail * 8, 0, 0};
    int *posv = (int *)malloc(sizeof(int) * 3 * (frames ? frames : 1));
    if (!posv) return pk_fail(e, "out of memory");
    int pos[3];
    for (int a = 0; a < 3; a++) pos[a] = bitr_read(&b, 16, 1);
    for (int i = 0; i < rotations * 3; i++) {
        int v = bitr_read(&b, 12 - key, 1);
        first_ang[i / 3][i % 3] = (int)(((uint32_t)((int64_t)v * (1 << key))) & 4095u);
    }
    if (frames) memcpy(posv, pos, sizeof pos);
    for (unsigned f = 1; f < frames; f++) {
        for (int a = 0; a < 3; a++) {
            unsigned width = bitr_read(&b, 1, 0) ? 16 : 7;
            int d = bitr_read(&b, width, 1);
            uint32_t v = ((uint32_t)(pos[a] + d)) & 65535u;
            pos[a] = v & 32768u ? (int)v - 65536 : (int)v;
        }
        for (int i = 0; i < rotations * 3; i++) {
            if (!bitr_read(&b, 1, 0)) continue;
            unsigned width = (unsigned)bitr_read(&b, 3, 0);
            if (width == 0) continue;
            if (width == 7) bitr_read(&b, 12 - key, 1);
            else bitr_read(&b, width, 1);
        }
        memcpy(&posv[3 * f], pos, sizeof pos);
        if (b.bad) break;
    }
    if (b.bad) { free(posv); return pk_fail(e, "Motion bitstream is truncated"); }
    *pos_out = posv;
    *nframes = (int)frames;
    return 0;
}

typedef struct BitW { PkBytes b; size_t nbits; } BitW;

static int bitw_put(BitW *w, int n, uint32_t v) {
    for (int i = n - 1; i >= 0; i--) {
        if ((w->nbits & 7u) == 0 && pk_bytes_put_u8(&w->b, 0)) return -1;
        if ((v >> i) & 1u) w->b.p[w->nbits >> 3] = (uint8_t)(w->b.p[w->nbits >> 3] | (0x80u >> (w->nbits & 7u)));
        w->nbits++;
    }
    return 0;
}

static int bit_length(unsigned v) { int n = 0; while (v) { n++; v >>= 1; } return n; }

static int encode_motion(const Frame *frames, int nframes, int rotations, PkBytes *out, PkErr *e) {
    BitW w;
    memset(&w, 0, sizeof w);
    int rc = 0;
    for (int a = 0; a < 3; a++) rc |= bitw_put(&w, 16, (uint32_t)frames[0].pos[a] & 0xFFFFu);
    for (int r = 0; r < rotations; r++)
        for (int a = 0; a < 3; a++) rc |= bitw_put(&w, 12, (uint32_t)frames[0].ang[r][a] & 4095u);
    for (int f = 1; f < nframes; f++) {
        const Frame *cur = &frames[f], *pv = &frames[f - 1];
        for (int a = 0; a < 3; a++) {
            int d = (int)(((uint32_t)(cur->pos[a] - pv->pos[a] + 32768)) & 0xFFFFu) - 32768;
            if (-64 <= d && d <= 63) {
                rc |= bitw_put(&w, 1, 0);
                rc |= bitw_put(&w, 7, (uint32_t)d & 127u);
            } else {
                rc |= bitw_put(&w, 1, 1);
                rc |= bitw_put(&w, 16, (uint32_t)d & 0xFFFFu);
            }
        }
        for (int r = 0; r < rotations; r++) {
            for (int a = 0; a < 3; a++) {
                int d = (int)(((uint32_t)(cur->ang[r][a] - pv->ang[r][a])) & 4095u);
                if (d >= 2048) d -= 4096;
                if (d == 0) { rc |= bitw_put(&w, 1, 0); continue; }
                rc |= bitw_put(&w, 1, 1);
                int wd = d > 0 ? bit_length((unsigned)d) : (d < -1 ? bit_length((unsigned)(-d - 1)) : 0);
                if (d == -1) {
                    rc |= bitw_put(&w, 3, 0);
                } else if (1 <= wd && wd <= 6) {
                    rc |= bitw_put(&w, 3, (uint32_t)wd);
                    rc |= bitw_put(&w, wd, (uint32_t)(d > 0 ? d - (1 << (wd - 1)) : d + (1 << (wd - 1))));
                } else {
                    rc |= bitw_put(&w, 3, 7);
                    rc |= bitw_put(&w, 12, (uint32_t)d & 4095u);
                }
            }
        }
    }
    if (rc) { pk_bytes_free(&w.b); return pk_fail(e, "out of memory"); }
    size_t nbytes = (w.nbits + 7) / 8;
    size_t total = (nbytes + 8) & ~(size_t)3;
    rc |= pk_bytes_put_u16(out, (unsigned)nframes);
    rc |= pk_bytes_put_u16(out, (unsigned)nbytes);
    rc |= pk_bytes_put_u8(out, 0);
    rc |= pk_bytes_put(out, w.b.p, nbytes);
    rc |= pk_bytes_put_zero(out, total - 5 - nbytes);
    pk_bytes_free(&w.b);
    return rc ? pk_fail(e, "out of memory") : 0;
}

/* ------------------------------------------------------------------ kinematics */
static void rot_axis(double *m, int axis, double a) {
    double s, c;
    dm_sincos(a, &s, &c);
    if (axis == 0) { double t[9] = {1.0, 0.0, 0.0, 0.0, c, -s, 0.0, s, c}; memcpy(m, t, sizeof t); }
    else if (axis == 1) { double t[9] = {c, 0.0, s, 0.0, 1.0, 0.0, -s, 0.0, c}; memcpy(m, t, sizeof t); }
    else { double t[9] = {c, -s, 0.0, s, c, 0.0, 0.0, 0.0, 1.0}; memcpy(m, t, sizeof t); }
}

static void rotation(double *o, const int ang[3]) {
    double m[9], r[9];
    rot_axis(m, 1, (double)ang[1] * DM_ANG);
    rot_axis(r, 0, (double)ang[0] * DM_ANG);
    dm_m3_mul(m, m, r);
    rot_axis(r, 2, (double)ang[2] * DM_ANG);
    dm_m3_mul(o, m, r);
}

static double winding_outward(const Bone *bones, int nb, const int pos[3], int (*ang)[3]) {
    SsbWorld *W = (SsbWorld *)malloc(sizeof(SsbWorld) * (size_t)(nb + 1));
    if (!W) return 0.0;
    rotation(W[0].R, ang[0]);
    for (int k = 0; k < 3; k++) W[0].t[k] = (double)pos[k];
    for (int i = 1; i <= nb; i++) {
        const Bone *b = &bones[i - 1];
        int plen = b->parent == 0 ? 0 : bones[b->parent - 1].length;
        const SsbWorld *pw = &W[b->parent];
        double zl[3] = {0.0, 0.0, (double)plen}, t[3], rm[9];
        dm_m3_vec(t, pw->R, zl);
        dm_v_add(t, t, pw->t);
        rotation(rm, ang[i]);
        dm_m3_mul(W[i].R, pw->R, rm);
        memcpy(W[i].t, t, sizeof t);
    }
    double s = 0.0;
    int count = 0;
    for (int i = 1; i <= nb; i++) {
        const Part *p = bones[i - 1].part;
        if (!p || !p->nv) continue;
        double (*w)[3] = (double (*)[3])malloc(sizeof(double[3]) * (size_t)p->nv);
        if (!w) { free(W); return 0.0; }
        double c[3] = {0.0, 0.0, 0.0};
        for (int k = 0; k < p->nv; k++) {
            double v[3] = {(double)p->v[k][0], (double)p->v[k][1], (double)p->v[k][2]};
            dm_m3_vec(v, W[i].R, v);
            dm_v_add(w[k], v, W[i].t);
            dm_v_add(c, c, w[k]);
        }
        dm_v_div(c, c, (double)p->nv);
        for (int g = 0; g < 2; g++) {
            int np = g == 0 ? p->ntt : p->nct;
            for (int k = 0; k < np; k++) {
                unsigned ia = g == 0 ? p->tt[k].a : p->ct[k].a, ib = g == 0 ? p->tt[k].b : p->ct[k].b,
                         ic = g == 0 ? p->tt[k].c : p->ct[k].c;
                if (ia / 8 >= (unsigned)p->nv || ib / 8 >= (unsigned)p->nv || ic / 8 >= (unsigned)p->nv) continue;
                const double *a = w[ia / 8], *bb = w[ib / 8], *cc = w[ic / 8];
                double e1[3], e2[3], nrm[3], cen[3], dd[3];
                dm_v_sub(e1, bb, a);
                dm_v_sub(e2, cc, a);
                dm_cross3(nrm, e1, e2);
                if (dm_norm3(nrm) > 1e-6) {
                    dm_v_add(cen, a, bb);
                    dm_v_add(cen, cen, cc);
                    dm_v_div(cen, cen, 3.0);
                    dm_v_sub(dd, cen, c);
                    s += copysign(1.0, dm_dot3(nrm, dd));
                    count++;
                }
            }
        }
        free(w);
    }
    free(W);
    return count ? s / (double)count : 0.0;
}

static int angles_from_rotation(const double *m, const int *prev, int out[3]) {
    double a = dm_asin(dm_fmax(-1.0, dm_fmin(1.0, -m[5])));
    double sa, ca, b, c;
    dm_sincos(a, &sa, &ca);
    if (fabs(ca) > 1e-6) {
        c = dm_atan2(m[3], m[4]);
        b = dm_atan2(m[2], m[8]);
    } else {
        c = 0.0;
        b = dm_atan2(-m[6], m[0]);
    }
    double xs[3] = {a, b, c};
    int t1[3];
    for (int i = 0; i < 3; i++) t1[i] = (int)((uint64_t)dm_rint_i(xs[i] / DM_ANG) & 4095u);
    if (!prev) { memcpy(out, t1, sizeof t1); return 0; }
    int t2[3] = {(2048 - t1[0]) & 4095, (t1[1] + 2048) & 4095, (t1[2] + 2048) & 4095};
    int d1 = 0, d2 = 0;
    for (int i = 0; i < 3; i++) {
        int x1 = (((t1[i] - prev[i] + 2048) % 4096) + 4096) % 4096 - 2048;
        int x2 = (((t2[i] - prev[i] + 2048) % 4096) + 4096) % 4096 - 2048;
        if (x1 < 0) x1 = -x1;
        if (x2 < 0) x2 = -x2;
        if (x1 > d1) d1 = x1;
        if (x2 > d2) d2 = x2;
    }
    memcpy(out, d2 < d1 ? t2 : t1, sizeof t1);
    return 0;
}

static void arc(double *o, const double *u0, const double *v0) {
    double u[3], v[3];
    dm_unit3(u, u0);
    dm_unit3(v, v0);
    double c = dm_dot3(u, v);
    if (c > 1 - 1e-12) { dm_m3_ident(o); return; }
    if (c < -1 + 1e-12) {
        double ax[3], ex[3] = {1.0, 0.0, 0.0}, ey[3] = {0.0, 1.0, 0.0}, id[9];
        dm_cross3(ax, u, ex);
        if (dm_norm3(ax) < 1e-6) dm_cross3(ax, u, ey);
        dm_v_div(ax, ax, dm_norm3(ax));
        dm_m3_ident(id);
        for (int i = 0; i < 3; i++)
            for (int j = 0; j < 3; j++) o[3 * i + j] = 2.0 * ax[i] * ax[j] - id[3 * i + j];
        return;
    }
    double ax[3];
    dm_cross3(ax, u, v);
    double s = dm_norm3(ax);
    double k[9] = {0.0, -ax[2], ax[1], ax[2], 0.0, -ax[0], -ax[1], ax[0], 0.0}, kk[9], id[9];
    for (int i = 0; i < 9; i++) k[i] = k[i] / s;
    dm_m3_mul(kk, k, k);
    dm_m3_ident(id);
    double omc = 1.0 - c;
    for (int i = 0; i < 9; i++) o[i] = (id[i] + k[i] * s) + kk[i] * omc;
}

static void stretch_mid(double *out, const double *s, const double *t, int Lh, const double *Fp) {
    double d[3], u[3], n[3], col[3];
    dm_v_sub(d, t, s);
    double dist = dm_norm3(d);
    if (dist < 1e-6) {
        dm_m3_col(col, Fp, 0);
        dm_v_scale(col, col, (double)Lh);
        dm_v_add(out, s, col);
        return;
    }
    dm_v_div(u, d, dist);
    double cap = 2.0 * (double)Lh - 1e-6;
    dist = cap < dist ? cap : dist;
    for (int c = 0; c < 3; c++) {
        double r[3], proj[3];
        dm_m3_col(r, Fp, c);
        dm_v_scale(proj, u, dm_dot3(r, u));
        dm_v_sub(n, r, proj);
        if (dm_norm3(n) > 1e-3) break;
    }
    dm_v_div(n, n, dm_norm3(n));
    double half = dist / 2.0;
    double h = sqrt(dm_fmax(0.0, (double)(Lh * Lh) - half * half));
    double a[3], b[3];
    dm_v_scale(a, u, half);
    dm_v_add(a, s, a);
    dm_v_scale(b, n, h);
    dm_v_add(out, a, b);
}

/* ------------------------------------------------------------------ slot ticks */
static int loop_window(const SsbAssets *a, const SsbClip *clip, int lo, int hi, int *out_t0, int *out_ln) {
    int have = 0;
    double best_cost = 0.0;
    int bt0 = 0, bln = 0;
    double stop_d = dm_fmax(1.0, clip->ticks - (double)lo);
    int stop = (int)stop_d;
    double Ta[NJ][3], Ra[NJ][3], Sa[NJ][3], Tb[NJ][3], Rb[NJ][3], Sb[NJ][3];
    for (int t0 = 0; t0 < stop; t0 += 5) {
        for (int ln = lo; ln <= hi; ln += 2) {
            if ((double)(t0 + ln) > clip->ticks) break;
            ssb_sample_tick(a, clip, (double)t0, Ta, Ra, Sa);
            ssb_sample_tick(a, clip, (double)(t0 + ln), Tb, Rb, Sb);
            double sr = 0.0, sp = 0.0;
            for (int j = 0; j < NJ; j++)
                for (int k = 0; k < 3; k++) {
                    double d = Rb[j][k] - Ra[j][k];
                    d = d - DM_TWO_PI * dm_rint(d / DM_TWO_PI);
                    sr += fabs(d);
                }
            for (int j = 0; j < NJ; j++)
                for (int k = 0; k < 3; k++) sp += fabs(Tb[j][k] - Ta[j][k]);
            double cost = (sr + 0.02 * sp) + 0.004 * (double)ln;
            if (!have || cost < best_cost) { have = 1; best_cost = cost; bt0 = t0; bln = ln; }
        }
    }
    if (!have) return -1;
    *out_t0 = bt0;
    *out_ln = bln;
    return 0;
}

static int slot_ticks(const SsbAssets *a, const PlanSlot *sp, double *ticks, PkErr *e) {
    const SsbClip *clip = ssb_clip(a, sp->clip);
    if (!clip) return pk_fail(e, "missing clip %s", sp->clip);
    double t0, t1;
    if (sp->auto_lo) {
        int w0, wl;
        if (loop_window(a, clip, sp->auto_lo, sp->auto_hi, &w0, &wl)) return pk_fail(e, "no loop window");
        t0 = (double)w0;
        t1 = (double)(w0 + wl);
    } else if (sp->has_window) {
        t0 = (double)sp->w0;
        t1 = (double)sp->w1;
    } else {
        t0 = 0.0;
        t1 = clip->ticks;
    }
    int n = sp->frames;
    if (t0 == t1 || n == 1) {
        double v = (sp->has_window && t0 == t1) ? t1 : t0;
        for (int i = 0; i < n; i++) ticks[i] = v;
        return 0;
    }
    double div = (double)(sp->loop ? n : n - 1);
    for (int i = 0; i < n; i++) ticks[i] = t0 + ((t1 - t0) * (double)i) / div;
    if (sp->reverse)
        for (int i = 0; i < n / 2; i++) { double t = ticks[i]; ticks[i] = ticks[n - 1 - i]; ticks[n - 1 - i] = t; }
    return 0;
}

/* ------------------------------------------------------------------ texture tile splitting */
#define POLY_V 32
#define POLY_MAX 512
typedef struct PV { double b[3]; double p[2]; } PV;
typedef struct Poly { int n; PV v[POLY_V]; } Poly;
typedef struct Piece { double bary[3][3]; double uv[3][2]; } Piece;

static int cmp_double(const void *x, const void *y) {
    double a = *(const double *)x, b = *(const double *)y;
    return a < b ? -1 : (a > b ? 1 : 0);
}

static int clip_polys(Poly *in, int nin, Poly *out, int *nout, int axis, double c, PkErr *e) {
    int no = 0;
    for (int pi = 0; pi < nin; pi++) {
        const Poly *poly = &in[pi];
        Poly lo, hi;
        lo.n = hi.n = 0;
        for (int i = 0; i < poly->n; i++) {
            const PV *v0 = &poly->v[i], *v1 = &poly->v[(i + 1) % poly->n];
            double d0 = v0->p[axis] - c, d1 = v1->p[axis] - c;
            if (lo.n + 2 > POLY_V || hi.n + 2 > POLY_V) return pk_fail(e, "polygon too large");
            if (d0 <= 0) lo.v[lo.n++] = *v0; else hi.v[hi.n++] = *v0;
            if ((d0 < 0 && 0 < d1) || (d1 < 0 && 0 < d0)) {
                double t = d0 / (d0 - d1);
                PV nv;
                for (int k = 0; k < 3; k++) nv.b[k] = v0->b[k] + (v1->b[k] - v0->b[k]) * t;
                for (int k = 0; k < 2; k++) nv.p[k] = v0->p[k] + (v1->p[k] - v0->p[k]) * t;
                lo.v[lo.n++] = nv;
                hi.v[hi.n++] = nv;
            }
        }
        if (lo.n >= 3) { if (no >= POLY_MAX) return pk_fail(e, "too many polygons"); out[no++] = lo; }
        if (hi.n >= 3) { if (no >= POLY_MAX) return pk_fail(e, "too many polygons"); out[no++] = hi; }
    }
    *nout = no;
    return 0;
}

static double mean_n(const double *v, int n) {
    double s = 0.0;
    for (int i = 0; i < n; i++) s += v[i];
    return s / (double)n;
}

static void fold_piece(double *vals, int n, int cm, int win, int size) {
    double c = mean_n(vals, n);
    if ((cm & 2) && win > 0) {
        if (c < 0) { for (int i = 0; i < n; i++) vals[i] = 0.0; }
        else if (c >= (double)win) { for (int i = 0; i < n; i++) vals[i] = (double)win - 1.0; }
        else for (int i = 0; i < n; i++) vals[i] = dm_fmin(dm_fmax(vals[i], 0.0), (double)win - 1.0);
    }
    int cell = (int)floor(mean_n(vals, n) / (double)size);
    int odd = ((cell % 2) + 2) % 2;
    for (int i = 0; i < n; i++) {
        if (cm & 1) vals[i] = odd ? (double)((cell + 1) * size) - vals[i] : vals[i] - (double)(cell * size);
        else vals[i] = vals[i] - (double)(cell * size);
    }
    for (int i = 0; i < n; i++) vals[i] = dm_fmin(dm_fmax(vals[i], 0.0), (double)size - 1.0);
}

static int tile_pieces(const double uv[3][2], const SsbTexture *tex, const int sampler[4], Piece **pieces,
                       int *npieces, int *cap, PkErr *e) {
    int cms = sampler[0], cmt = sampler[1], ww = sampler[2], wh = sampler[3];
    double px[3][2];
    for (int i = 0; i < 3; i++) { px[i][0] = uv[i][0] * (double)tex->w; px[i][1] = uv[i][1] * (double)tex->h; }
    Poly *A = (Poly *)malloc(sizeof(Poly) * POLY_MAX), *B = (Poly *)malloc(sizeof(Poly) * POLY_MAX);
    int rc = -1;
    if (!A || !B) { pk_fail(e, "out of memory"); goto done; }
    int na = 1;
    A[0].n = 3;
    for (int i = 0; i < 3; i++) {
        for (int k = 0; k < 3; k++) A[0].v[i].b[k] = k == i ? 1.0 : 0.0;
        A[0].v[i].p[0] = px[i][0];
        A[0].v[i].p[1] = px[i][1];
    }
    for (int axis = 0; axis < 2; axis++) {
        int cm = axis ? cmt : cms, win = axis ? wh : ww, size = axis ? tex->h : tex->w;
        double lo = dm_fmin(dm_fmin(px[0][axis], px[1][axis]), px[2][axis]);
        double hi = dm_fmax(dm_fmax(px[0][axis], px[1][axis]), px[2][axis]);
        double cuts[4096];
        int nc = 0;
        if ((cm & 2) && win > 0) {
            cuts[nc++] = 0.0;
            cuts[nc++] = (double)win;
            for (int k = 1; k <= win / size; k++)
                if (k * size < win) { if (nc >= 4090) { pk_fail(e, "too many cuts"); goto done; } cuts[nc++] = (double)(k * size); }
        } else {
            int k0 = (int)floor(lo / (double)size) + 1, k1 = (int)ceil(hi / (double)size);
            for (int k = k0; k < k1; k++) { if (nc >= 4090) { pk_fail(e, "too many cuts"); goto done; } cuts[nc++] = (double)(k * size); }
        }
        qsort(cuts, (size_t)nc, sizeof(double), cmp_double);
        double last = 0.0;
        int have_last = 0;
        for (int ci = 0; ci < nc; ci++) {
            double c = cuts[ci];
            if (have_last && c == last) continue;
            last = c;
            have_last = 1;
            if (!(lo < c && c < hi)) continue;
            int nb2 = 0;
            if (clip_polys(A, na, B, &nb2, axis, c, e)) goto done;
            Poly *t = A; A = B; B = t;
            na = nb2;
        }
    }
    *npieces = 0;
    for (int pi = 0; pi < na; pi++) {
        const Poly *poly = &A[pi];
        double fu[POLY_V], fv[POLY_V];
        for (int i = 0; i < poly->n; i++) { fu[i] = poly->v[i].p[0]; fv[i] = poly->v[i].p[1]; }
        fold_piece(fu, poly->n, cms, ww, tex->w);
        fold_piece(fv, poly->n, cmt, wh, tex->h);
        for (int k = 1; k < poly->n - 1; k++) {
            if (*npieces == *cap) {
                int nc2 = *cap ? *cap * 2 : 64;
                Piece *np = (Piece *)realloc(*pieces, sizeof(Piece) * (size_t)nc2);
                if (!np) { pk_fail(e, "out of memory"); goto done; }
                *pieces = np;
                *cap = nc2;
            }
            Piece *pc = &(*pieces)[(*npieces)++];
            int ids[3] = {0, k, k + 1};
            for (int c = 0; c < 3; c++) {
                for (int x = 0; x < 3; x++) pc->bary[c][x] = poly->v[ids[c]].b[x];
                pc->uv[c][0] = fu[ids[c]];
                pc->uv[c][1] = fv[ids[c]];
            }
        }
    }
    rc = 0;
done:
    free(A);
    free(B);
    return rc;
}

/* ------------------------------------------------------------------ build */
typedef struct BoneB {
    int parent, length;
    double F[9], o[3];
    int angles[3];
    int joint, kind;
} BoneB;

typedef struct Ctx {
    const SsbAssets *a;
    int n;
    int parents[NJ];
    int kids[NJ][NJ], nkids[NJ];     /* filtered (sub_mesh) children, ascending */
    int stretch[NJ];
    double scale, shift_y;
    double o_des[NJ][3];
    double R_des[NJ][9];
    double Rr[9];
    BoneB bones[MAXB];
    int nbones;
    int bone_of[NJ];
    SsbWorld *worlds[NPLAN];
    int nframes[NPLAN];
    PkErr *e;
    int failed;
} Ctx;

static void to_ff7(const Ctx *c, const double *p, double *o) {
    o[0] = p[0] * c->scale + 0.0;
    o[1] = (-p[1]) * c->scale + c->shift_y;
    o[2] = (-p[2]) * c->scale + 0.0;
}

static void nrm3(const SsbWorld *W, double *o) {
    double col[3] = {W->R[0], W->R[3], W->R[6]};
    double n = dm_norm3(col);
    for (int i = 0; i < 9; i++) o[i] = W->R[i] / n;
}

static void qm_rows(double *o, const double *a) {
    for (int i = 0; i < 3; i++) o[i] = a[i];
    for (int i = 3; i < 9; i++) o[i] = -a[i];
}

static void bone_end(const BoneB *b, double *out) {
    double v[3] = {0.0, 0.0, (double)b->length};
    dm_m3_vec(v, b->F, v);
    dm_v_add(out, b->o, v);
}

static int add_bone(Ctx *c, int parent, int length, const double *F_des, const double *origin_if_root, int joint,
                    int kind) {
    if (c->nbones >= MAXB) { c->failed = 1; return pk_fail(c->e, "too many bones"); }
    double Fp[9], o[3];
    if (parent == 0) {
        memcpy(Fp, c->Rr, sizeof Fp);
        memcpy(o, origin_if_root, sizeof o);
    } else {
        memcpy(Fp, c->bones[parent - 1].F, sizeof Fp);
        bone_end(&c->bones[parent - 1], o);
    }
    double rel[9], rot[9];
    dm_m3_tmul(rel, Fp, F_des);
    BoneB *b = &c->bones[c->nbones];
    angles_from_rotation(rel, NULL, b->angles);
    rotation(rot, b->angles);
    dm_m3_mul(b->F, Fp, rot);
    memcpy(b->o, o, sizeof o);
    b->parent = parent;
    b->length = length;
    b->joint = joint;
    b->kind = kind;
    c->nbones++;
    return c->nbones;
}

static double reach_for(const Ctx *c, int k, int pj, const double *end_bind) {
    double d[3];
    dm_v_sub(d, c->o_des[k], end_bind);
    double best = dm_norm3(d);
    for (int s = 0; s < NPLAN; s++) {
        for (int f = 0; f < c->nframes[s]; f++) {
            const SsbWorld *Wt = c->worlds[s] + (size_t)f * NJ;
            double A[9], q[9], Dq[9], ot_p[3], ot_k[3], moved[3], t[3];
            nrm3(&Wt[pj], A);
            qm_rows(q, A);
            dm_m3_mult(Dq, q, c->R_des[pj]);
            to_ff7(c, Wt[pj].t, ot_p);
            to_ff7(c, Wt[k].t, ot_k);
            dm_v_sub(t, end_bind, c->o_des[pj]);
            dm_m3_vec(moved, Dq, t);
            dm_v_add(moved, ot_p, moved);
            dm_v_sub(t, ot_k, moved);
            best = dm_fmax(best, dm_norm3(t));
        }
    }
    return best;
}

static const double *frame_of(const Ctx *c, int b) { return b == 0 ? c->Rr : c->bones[b - 1].F; }

static int visit(Ctx *c, int j, int parent_id, const double *origin) {
    int prim = -1;
    int nch = 0, ch[NJ];
    for (int i = 0; i < c->nkids[j]; i++)
        if (!c->stretch[c->kids[j][i]]) ch[nch++] = c->kids[j][i];
    if (nch) {
        double d[3];
        prim = ch[0];
        dm_v_sub(d, c->o_des[ch[0]], origin);
        double bd = dm_norm3(d);
        for (int i = 1; i < nch; i++) {
            dm_v_sub(d, c->o_des[ch[i]], origin);
            double dd = dm_norm3(d);
            if (dd > bd) { prim = ch[i]; bd = dd; }
        }
        dm_v_sub(d, c->o_des[prim], origin);
        if (dm_norm3(d) < 0.5) prim = -1;
    }
    double base_F[9], F_des[9];
    memcpy(base_F, frame_of(c, parent_id), sizeof base_F);
    int length;
    if (prim >= 0) {
        double dv[3], bd[3], A[9];
        dm_v_sub(dv, c->o_des[prim], origin);
        dm_m3_vec(bd, base_F, DOWN);
        arc(A, bd, dv);
        dm_m3_mul(F_des, A, base_F);
        length = -(int)dm_rint_i(dm_norm3(dv));
    } else {
        memcpy(F_des, base_F, sizeof F_des);
        length = 0;
    }
    int bid = add_bone(c, parent_id, length, F_des, origin, j, KIND_JOINT);
    if (bid < 0) return -1;
    c->bone_of[j] = bid;
    double end_j[3];
    bone_end(&c->bones[bid - 1], end_j);
    int order[NJ], no = 0;
    if (prim >= 0) order[no++] = prim;
    for (int i = 0; i < c->nkids[j]; i++)
        if (c->kids[j][i] != prim) order[no++] = c->kids[j][i];
    for (int oi = 0; oi < no; oi++) {
        int k = order[oi];
        double dv[3];
        dm_v_sub(dv, c->o_des[k], end_j);
        double bF[9];
        memcpy(bF, c->bones[bid - 1].F, sizeof bF);
        if (c->stretch[k]) {
            int Lh = (int)ceil(reach_for(c, k, j, end_j) / 2.0) + 3;
            double m[3], dd[3], bd[3], A[9], F1[9], e1[3], F2[9], F2b[9];
            stretch_mid(m, end_j, c->o_des[k], Lh, bF);
            dm_v_sub(dd, m, end_j);
            dm_m3_vec(bd, bF, DOWN);
            arc(A, bd, dd);
            dm_m3_mul(F1, A, bF);
            int x1 = add_bone(c, bid, -Lh, F1, end_j, k, KIND_STRETCH);
            if (x1 < 0) return -1;
            bone_end(&c->bones[x1 - 1], e1);
            memcpy(F2b, c->bones[x1 - 1].F, sizeof F2b);
            dm_v_sub(dd, c->o_des[k], e1);
            dm_m3_vec(bd, F2b, DOWN);
            arc(A, bd, dd);
            dm_m3_mul(F2, A, F2b);
            int x2 = add_bone(c, x1, -Lh, F2, e1, k, KIND_STRETCH2);
            if (x2 < 0) return -1;
            double e2[3];
            bone_end(&c->bones[x2 - 1], e2);
            if (visit(c, k, x2, e2)) return -1;
        } else if (dm_norm3(dv) < 0.75) {
            if (visit(c, k, bid, end_j)) return -1;
        } else {
            double bd[3], A[9], F_x[9], e2[3];
            dm_m3_vec(bd, bF, DOWN);
            arc(A, bd, dv);
            dm_m3_mul(F_x, A, bF);
            int xid = add_bone(c, bid, -(int)dm_rint_i(dm_norm3(dv)), F_x, end_j, k, KIND_CONNECTOR);
            if (xid < 0) return -1;
            bone_end(&c->bones[xid - 1], e2);
            if (visit(c, k, xid, e2)) return -1;
        }
    }
    return 0;
}

static void pose(const Ctx *c, const SsbWorld *Wt, int prev[][3], int out_ang[][3], double pos[3]) {
    double o_t[NJ][3], D[NJ][9];
    for (int j = 0; j < NJ; j++) {
        double A[9], q[9];
        to_ff7(c, Wt[j].t, o_t[j]);
        nrm3(&Wt[j], A);
        qm_rows(q, A);
        dm_m3_mult(D[j], q, c->R_des[j]);
    }
    int nb = c->nbones;
    double Fa[MAXB + 1][9], Oa[MAXB + 1][3];
    memcpy(pos, o_t[0], sizeof(double) * 3);
    for (int bid = 1; bid <= nb; bid++) {
        const BoneB *bn = &c->bones[bid - 1];
        int p = bn->parent;
        double Fp[9], end_p[3], Fp_bind[9];
        if (p == 0) {
            memcpy(Fp, c->Rr, sizeof Fp);
            memcpy(Fp_bind, c->Rr, sizeof Fp_bind);
            memcpy(end_p, pos, sizeof end_p);
        } else {
            const BoneB *pb = &c->bones[p - 1];
            memcpy(Fp, Fa[p], sizeof Fp);
            memcpy(Fp_bind, pb->F, sizeof Fp_bind);
            double v[3] = {0.0, 0.0, (double)pb->length};
            dm_m3_vec(v, Fp, v);
            dm_v_add(end_p, Oa[p], v);
        }
        double target[9];
        if (bn->kind == KIND_JOINT) {
            dm_m3_mul(target, D[bn->joint], bn->F);
        } else {
            double base[9], dt[3], t1[9], bd[3], A[9];
            dm_m3_mult(t1, Fp, Fp_bind);
            dm_m3_mul(base, t1, bn->F);
            if (bn->kind == KIND_STRETCH) {
                double mid[3];
                stretch_mid(mid, end_p, o_t[bn->joint], -bn->length, Fp);
                dm_v_sub(dt, mid, end_p);
            } else {
                dm_v_sub(dt, o_t[bn->joint], end_p);
            }
            if (dm_norm3(dt) > 1e-6) {
                dm_m3_vec(bd, base, DOWN);
                arc(A, bd, dt);
                dm_m3_mul(target, A, base);
            } else {
                memcpy(target, base, sizeof target);
            }
        }
        double rel[9], rot[9];
        dm_m3_tmul(rel, Fp, target);
        angles_from_rotation(rel, prev[bid - 1], out_ang[bid - 1]);
        rotation(rot, out_ang[bid - 1]);
        dm_m3_mul(Fa[bid], Fp, rot);
        memcpy(Oa[bid], end_p, sizeof end_p);
    }
}

typedef struct Model {
    Bone *bones;
    Part *parts;
    int nb, connectors;
    PkBytes tim;
    PkBytes motions[256];
    int has_motion[256];
    Frame first_frame;
} Model;

static void model_free(Model *m) {
    if (m->parts) for (int i = 0; i < m->nb; i++) part_free(&m->parts[i]);
    free(m->parts); free(m->bones);
    pk_bytes_free(&m->tim);
    for (int i = 0; i < 256; i++) pk_bytes_free(&m->motions[i]);
    memset(m, 0, sizeof *m);
}

static int build_pikachu(const SsbAssets *a, const Template *tpl, int flip_winding, Model *model, PkErr *e) {
    memset(model, 0, sizeof *model);
    Ctx *c = (Ctx *)calloc(1, sizeof(Ctx));
    double *P = (double *)malloc(sizeof(double) * 9 * (size_t)(a->ntris ? a->ntris : 1));
    double *N = (double *)malloc(sizeof(double) * 9 * (size_t)(a->ntris ? a->ntris : 1));
    Piece *pieces = NULL;
    int npieces = 0, cappieces = 0;
    Frame *frames = NULL;
    int rc = -1;
    PkBytes weap_body = {0}, body_motion = {0}, weap_motion = {0};
    if (!c || !P || !N) { pk_fail(e, "out of memory"); goto done; }
    c->a = a; c->e = e; c->n = NJ;
    if (a->ntris <= 0) { pk_fail(e, "no triangles"); goto done; }
    double T[NJ][3], R[NJ][3], S[NJ][3];
    SsbWorld Ws[NJ];
    for (int j = 0; j < NJ; j++) c->parents[j] = a->joints[j].parent;
    ssb_bind_pose(a, T, R, S);
    ssb_world_matrices(a, T, R, S, Ws);
    ssb_posed_triangles(a, Ws, P, N);
    double ymin = P[1], ymax = P[1];
    for (int k = 0; k < a->ntris * 3; k++) {
        ymin = dm_fmin(ymin, P[k * 3 + 1]);
        ymax = dm_fmax(ymax, P[k * 3 + 1]);
    }
    c->scale = PIKACHU_HEIGHT_UNITS / (ymax - ymin);
    c->shift_y = (-P[1]) * c->scale;
    for (int k = 0; k < a->ntris * 3; k++) c->shift_y = dm_fmax(c->shift_y, (-P[k * 3 + 1]) * c->scale);

    double nrm3Ws[NJ][9];
    for (int j = 0; j < NJ; j++) {
        to_ff7(c, Ws[j].t, c->o_des[j]);
        double A[9];
        nrm3(&Ws[j], A);
        qm_rows(c->R_des[j], A);
        nrm3(&Ws[j], nrm3Ws[j]);
    }
    int sub_mesh[NJ];
    for (int j = NJ - 1; j >= 0; j--) {
        sub_mesh[j] = a->joints[j].tri1 > a->joints[j].tri0;
        for (int k = j + 1; k < NJ; k++)
            if (a->joints[k].parent == j && sub_mesh[k]) sub_mesh[j] = 1;
    }
    for (int j = 0; j < NJ; j++) {
        c->nkids[j] = 0;
        for (int k = 0; k < NJ; k++)
            if (a->joints[k].parent == j && sub_mesh[k]) c->kids[j][c->nkids[j]++] = k;
    }

    /* per-plan-slot ticks and world matrices */
    double ticks[NPLAN][MAXFRAMES];
    for (int s = 0; s < NPLAN; s++) {
        if (PLAN[s].frames > MAXFRAMES) { pk_fail(e, "plan too long"); goto done; }
        if (slot_ticks(a, &PLAN[s], ticks[s], e)) goto done;
        c->nframes[s] = PLAN[s].frames;
        c->worlds[s] = (SsbWorld *)malloc(sizeof(SsbWorld) * NJ * (size_t)PLAN[s].frames);
        if (!c->worlds[s]) { pk_fail(e, "out of memory"); goto done; }
        const SsbClip *clip = ssb_clip(a, PLAN[s].clip);
        for (int f = 0; f < PLAN[s].frames; f++) {
            double Tt[NJ][3], Rt[NJ][3], St[NJ][3];
            ssb_sample_tick(a, clip, ticks[s][f], Tt, Rt, St);
            ssb_world_matrices(a, Tt, Rt, St, c->worlds[s] + (size_t)f * NJ);
        }
    }
    double dev[NJ];
    int tra[NJ];
    for (int j = 0; j < NJ; j++) { dev[j] = 0.0; tra[j] = 0; }
    for (int s = 0; s < NPLAN; s++) {
        const SsbClip *clip = ssb_clip(a, PLAN[s].clip);
        for (int j = 0; j < NJ; j++) if (clip->has_tra[j]) tra[j] = 1;
        for (int f = 0; f < c->nframes[s]; f++) {
            const SsbWorld *Wt = c->worlds[s] + (size_t)f * NJ;
            for (int k = 1; k < NJ; k++) {
                int q = c->parents[k];
                double A[9], Dq[9], d[3], pred[3];
                nrm3(&Wt[q], A);
                dm_m3_mult(Dq, A, nrm3Ws[q]);
                dm_v_sub(d, Ws[k].t, Ws[q].t);
                dm_m3_vec(pred, Dq, d);
                dm_v_add(pred, Wt[q].t, pred);
                dm_v_sub(d, Wt[k].t, pred);
                dev[k] = dm_fmax(dev[k], dm_norm3(d) * c->scale);
            }
        }
    }
    int stretch_list[NJ], nstretch = 0;
    for (int k = 1; k < NJ; k++) {
        c->stretch[k] = dev[k] > STRETCH_MIN_UNITS && tra[k] && sub_mesh[k];
        if (c->stretch[k]) stretch_list[nstretch++] = k;
    }
    rotation(c->Rr, ROOT_ANGLES);
    if (visit(c, 0, 0, c->o_des[0])) { if (!c->failed) pk_fail(e, "skeleton build failed"); goto done; }
    int nb = c->nbones;
    if (nb > MAX_BONES) { pk_fail(e, "bone count exceeds the SEFIROS limit"); goto done; }

    /* atlas / palettes */
    uint8_t *atlas = (uint8_t *)calloc((size_t)ATLAS_W * ATLAS_H, 1);
    if (!atlas) { pk_fail(e, "out of memory"); goto done; }
    int tex_order[64], pal_of_tex[64], pos_x[64], pos_y[64], row_of[64];
    uint8_t idx_map[64][16];
    uint16_t pal_rows[FF7_BATTLE_CLUT_ROWS][16];
    int npal = 0;
    if (a->ntex > 64) { free(atlas); pk_fail(e, "too many textures"); goto done; }
    for (int i = 0; i < a->ntex; i++) tex_order[i] = i;
    for (int i = 1; i < a->ntex; i++) {         /* stable insertion sort, tallest first */
        int v = tex_order[i], k = i - 1;
        while (k >= 0 && a->tex[tex_order[k]].h < a->tex[v].h) { tex_order[k + 1] = tex_order[k]; k--; }
        tex_order[k + 1] = v;
    }
    {
        uint16_t words[64][16];
        const uint8_t *tidx[64];
        int tn[64];
        for (int oi = 0; oi < a->ntex; oi++) {
            const SsbTexture *t = &a->tex[tex_order[oi]];
            for (int k = 0; k < 16; k++) words[oi][k] = (uint16_t)rgb555_opaque(t->pal[k]);
            tidx[oi] = t->idx;
            tn[oi] = t->w * t->h;
        }
        if (ff7_battle_pack_palettes(a->ntex, (const uint16_t (*)[16])words, tidx, tn, pal_rows, &npal, row_of,
                                     idx_map, e)) { free(atlas); goto done; }
    }
    int cx = 0, cy = 0, row_h = 0;
    for (int oi = 0; oi < a->ntex; oi++) {
        int ti = tex_order[oi];
        const SsbTexture *t = &a->tex[ti];
        if (cx + t->w > ATLAS_W) { cy += row_h; cx = 0; row_h = 0; }
        if (cy + t->h > ATLAS_H) { free(atlas); pk_fail(e, "texture atlas overflow"); goto done; }
        pos_x[ti] = cx; pos_y[ti] = cy;
        for (int y = 0; y < t->h; y++)
            for (int x = 0; x < t->w; x++) atlas[(cy + y) * ATLAS_W + cx + x] = idx_map[oi][t->idx[y * t->w + x] & 15];
        cx += t->w;
        if (t->h > row_h) row_h = t->h;
        pal_of_tex[ti] = row_of[oi];
    }
    PkBytes clut = {0};
    for (int r = 0; r < npal; r++)
        for (int k = 0; k < 16; k++) pk_bytes_put_u16(&clut, pal_rows[r][k]);

    /* parts */
    model->bones = (Bone *)calloc((size_t)nb, sizeof(Bone));
    model->parts = (Part *)calloc((size_t)nb, sizeof(Part));
    model->nb = nb;
    if (!model->bones || !model->parts) { free(atlas); pk_bytes_free(&clut); pk_fail(e, "out of memory"); goto done; }
    static const double BODY_LIGHT_SRC[3] = {-0.45, 0.55, 0.70};
    double BODY_LIGHT[3];
    dm_unit3(BODY_LIGHT, BODY_LIGHT_SRC);
    int has_part[MAXB + 1];
    memset(has_part, 0, sizeof has_part);
    for (int ji = 0; ji < NJ; ji++) {
        const SsbJoint *j = &a->joints[ji];
        /* Own triangles, then seam copies: triangles of other joints with a vertex skinned to
         * this joint, copied rigid so one copy stays attached to each side of the bend
         * (mirrors ff7_ref_battle.seam_copies). A copy needs this joint to own a bone. */
        int own = j->tri1 > j->tri0 ? j->tri1 - j->tri0 : 0, any = own;
        for (int ti = 0; ti < a->ntris && !any; ti++)
            for (int cc = 0; cc < 3; cc++) if (a->tris[ti].src[cc] == ji && (ti < j->tri0 || ti >= j->tri1)) any = 1;
        if (!any || !c->bone_of[ji]) continue;
        BoneB *bn = &c->bones[c->bone_of[ji] - 1];
        Part *part = &model->parts[c->bone_of[ji] - 1];
        has_part[c->bone_of[ji]] = 1;
        for (int k = 0; k < own + a->ntris; k++) {
            int ti = k < own ? j->tri0 + k : k - own;
            if (k >= own) {
                if (ti >= j->tri0 && ti < j->tri1) continue;
                const int *s = a->tris[ti].src;
                if (s[0] != ji && s[1] != ji && s[2] != ji) continue;
            }
            const SsbTri *tri = &a->tris[ti];
            double loc[3][3];
            for (int cc = 0; cc < 3; cc++) {
                double w4[3], d[3];
                to_ff7(c, &P[ti * 9 + cc * 3], w4);
                dm_v_sub(d, w4, bn->o);
                dm_m3_tvec(loc[cc], bn->F, d);
            }
            int order[3] = {0, flip_winding ? 2 : 1, flip_winding ? 1 : 2};
            const SsbMaterial *mat = &a->mats[tri->mat];
            if (mat->texture >= 0) {
                const SsbTexture *tex = &a->tex[mat->texture];
                if (tile_pieces(tri->uv, tex, mat->sampler, &pieces, &npieces, &cappieces, e)) {
                    free(atlas); pk_bytes_free(&clut); goto done;
                }
                int ox = pos_x[mat->texture], oy = pos_y[mat->texture];
                unsigned clutw = ((unsigned)(480 + pal_of_tex[mat->texture]) << 6) | 0u;
                for (int pi = 0; pi < npieces; pi++) {
                    const Piece *pc = &pieces[pi];
                    double pl[3][3], e1[3], e2[3], cr[3];
                    for (int cc = 0; cc < 3; cc++)
                        for (int x = 0; x < 3; x++)
                            pl[cc][x] = (pc->bary[cc][0] * loc[0][x] + pc->bary[cc][1] * loc[1][x]) + pc->bary[cc][2] * loc[2][x];
                    dm_v_sub(e1, pl[1], pl[0]);
                    dm_v_sub(e2, pl[2], pl[0]);
                    dm_cross3(cr, e1, e2);
                    if (dm_norm3(cr) < 1e-6) continue;
                    unsigned ii[3];
                    for (int q = 0; q < 3; q++) if (part_vid(part, pl[order[q]], &ii[q], e)) { free(atlas); pk_bytes_free(&clut); goto done; }
                    int64_t u[3], v[3];
                    for (int q = 0; q < 3; q++) {
                        u[q] = dm_rint_i((double)ox + pc->uv[order[q]][0]);
                        v[q] = dm_rint_i((double)oy + pc->uv[order[q]][1]);
                        if (u[q] < 0 || u[q] > 255 || v[q] < 0 || v[q] > 255) {
                            free(atlas); pk_bytes_free(&clut); pk_fail(e, "texture coordinate out of range"); goto done;
                        }
                    }
                    if (clutw > 65535u) { free(atlas); pk_bytes_free(&clut); pk_fail(e, "clut out of range"); goto done; }
                    if (part->ntt == part->captt) {
                        int nc2 = part->captt ? part->captt * 2 : 64;
                        TexTri *np = (TexTri *)realloc(part->tt, sizeof(TexTri) * (size_t)nc2);
                        if (!np) { free(atlas); pk_bytes_free(&clut); pk_fail(e, "out of memory"); goto done; }
                        part->tt = np; part->captt = nc2;
                    }
                    TexTri *t = &part->tt[part->ntt++];
                    t->a = (uint16_t)ii[0]; t->b = (uint16_t)ii[1]; t->c = (uint16_t)ii[2]; t->d = 128;
                    t->u0 = (uint8_t)u[0]; t->v0 = (uint8_t)v[0]; t->clut = (uint16_t)clutw;
                    t->u1 = (uint8_t)u[1]; t->v1 = (uint8_t)v[1]; t->u2 = (uint8_t)u[2]; t->v2 = (uint8_t)v[2];
                }
            } else {
                unsigned idx[3];
                uint8_t cols[3][3];
                for (int q = 0; q < 3; q++) if (part_vid(part, loc[order[q]], &idx[q], e)) { free(atlas); pk_bytes_free(&clut); goto done; }
                for (int q = 0; q < 3; q++) {
                    double nw[3] = {N[ti * 9 + order[q] * 3], -N[ti * 9 + order[q] * 3 + 1], -N[ti * 9 + order[q] * 3 + 2]};
                    double sh = 0.80 + 0.20 * dm_fmax(0.0, dm_dot3(nw, BODY_LIGHT));
                    for (int k = 0; k < 3; k++) {
                        int64_t v = dm_rint_i((double)mat->color[k] * sh);
                        if (v > 255) v = 255;
                        if (v < 0) v = 0;
                        cols[q][k] = (uint8_t)v;
                    }
                }
                if (part->nct == part->capct) {
                    int nc2 = part->capct ? part->capct * 2 : 64;
                    ColTri *np = (ColTri *)realloc(part->ct, sizeof(ColTri) * (size_t)nc2);
                    if (!np) { free(atlas); pk_bytes_free(&clut); pk_fail(e, "out of memory"); goto done; }
                    part->ct = np; part->capct = nc2;
                }
                ColTri *t = &part->ct[part->nct++];
                t->a = (uint16_t)idx[0]; t->b = (uint16_t)idx[1]; t->c = (uint16_t)idx[2]; t->d = 0;
                memset(t->col, 0, sizeof t->col);
                memcpy(&t->col[0], cols[0], 3); t->col[3] = GOURAUD_TRI;
                memcpy(&t->col[4], cols[1], 3);
                memcpy(&t->col[8], cols[2], 3);
            }
        }
    }
    for (int bid = 1; bid <= nb; bid++) {
        BoneB *bn = &c->bones[bid - 1];
        if (bn->kind == KIND_JOINT && bn->length == 0 && c->nkids[bn->joint] == 0) {
            const Part *p = &model->parts[bid - 1];
            if (has_part[bid] && p->nv) {
                double z = 0.0;
                for (int i = 0; i < p->nv; i++) z = dm_fmax(z, fabs((double)p->v[i][2]));
                int64_t zl = dm_rint_i(z);
                bn->length = -(int)(zl > 1 ? zl : 1);
            }
        }
        model->bones[bid - 1].parent = bn->parent;
        model->bones[bid - 1].length = bn->length;
        model->bones[bid - 1].part = has_part[bid] ? &model->parts[bid - 1] : NULL;
        if (bn->kind == KIND_CONNECTOR) model->connectors++;
    }

    /* TIM */
    {
        int rc2 = 0;
        rc2 |= pk_bytes_put_u32(&model->tim, 0x10);
        rc2 |= pk_bytes_put_u32(&model->tim, 8);
        rc2 |= pk_bytes_put_u32(&model->tim, (uint32_t)(12 + clut.n));
        rc2 |= pk_bytes_put_u16(&model->tim, 0); rc2 |= pk_bytes_put_u16(&model->tim, 480);
        rc2 |= pk_bytes_put_u16(&model->tim, 16); rc2 |= pk_bytes_put_u16(&model->tim, (unsigned)npal);
        rc2 |= pk_bytes_put(&model->tim, clut.p, clut.n);
        rc2 |= pk_bytes_put_u32(&model->tim, (uint32_t)(12 + (ATLAS_W / 2) * ATLAS_H));
        rc2 |= pk_bytes_put_u16(&model->tim, 320); rc2 |= pk_bytes_put_u16(&model->tim, 0);
        rc2 |= pk_bytes_put_u16(&model->tim, ATLAS_W / 4); rc2 |= pk_bytes_put_u16(&model->tim, ATLAS_H);
        for (int y = 0; y < ATLAS_H; y++)
            for (int k = 0; k < ATLAS_W / 2; k++)
                rc2 |= pk_bytes_put_u8(&model->tim, (unsigned)atlas[y * ATLAS_W + 2 * k] | ((unsigned)atlas[y * ATLAS_W + 2 * k + 1] << 4));
        pk_bytes_free(&clut);
        free(atlas);
        if (rc2) { pk_fail(e, "out of memory"); goto done; }
    }

    /* motions */
    if (tpl->nmotions > 256 || tpl->nmotions < BODY_SLOTS) { pk_fail(e, "template motion slots"); goto done; }
    frames = (Frame *)malloc(sizeof(Frame) * MAXFRAMES);
    if (!frames) { pk_fail(e, "out of memory"); goto done; }
    int root_pos[3];
    for (int k = 0; k < 3; k++) root_pos[k] = (int)dm_rint_i(c->o_des[0][k]);
    {
        Frame f0;
        memset(&f0, 0, sizeof f0);
        memcpy(f0.pos, root_pos, sizeof root_pos);
        for (int r = 0; r < nb; r++) memcpy(f0.ang[r + 1], c->bones[r].angles, sizeof(int) * 3);
        if (encode_motion(&f0, 1, nb + 1, &body_motion, e)) goto done;
        Frame w0;
        memset(&w0, 0, sizeof w0);
        memcpy(w0.pos, root_pos, sizeof root_pos);
        if (encode_motion(&w0, 1, 1, &weap_motion, e)) goto done;
    }
    for (int i = 0; i < tpl->nmotions; i++) {
        model->has_motion[i] = 1;
        if (tpl->motn[i] == 4 && memcmp(tpl->mot[i], NULL_MOTION, 4) == 0) {
            if (pk_bytes_put(&model->motions[i], tpl->mot[i], 4)) { pk_fail(e, "out of memory"); goto done; }
        } else {
            const PkBytes *src = i < BODY_SLOTS ? &body_motion : &weap_motion;
            if (pk_bytes_put(&model->motions[i], src->p, src->n)) { pk_fail(e, "out of memory"); goto done; }
        }
    }
    for (int s = 0; s < NPLAN; s++) {
        const PlanSlot *sp = &PLAN[s];
        if (sp->slot + BODY_SLOTS >= tpl->nmotions) { pk_fail(e, "template has too few motion slots"); goto done; }
        int nf = sp->frames;
        int prev[MAXB][3], cur[MAXB][3];
        for (int r = 0; r < nb; r++) memcpy(prev[r], c->bones[r].angles, sizeof(int) * 3);
        double (*pos)[3] = (double (*)[3])malloc(sizeof(double[3]) * (size_t)nf);
        int (*angs)[MAXB][3] = (int (*)[MAXB][3])malloc(sizeof(int[MAXB][3]) * (size_t)nf);
        double (*xz)[2] = (double (*)[2])malloc(sizeof(double[2]) * (size_t)nf);
        double (*local)[2] = (double (*)[2])malloc(sizeof(double[2]) * (size_t)nf);
        double (*seph)[2] = (double (*)[2])malloc(sizeof(double[2]) * (size_t)nf);
        if (!pos || !angs || !xz || !local || !seph) { free(pos); free(angs); free(xz); free(local); free(seph); pk_fail(e, "out of memory"); goto done; }
        for (int f = 0; f < nf; f++) {
            pose(c, c->worlds[s] + (size_t)f * NJ, prev, cur, pos[f]);
            memcpy(angs[f], cur, sizeof(int) * 3 * (size_t)nb);
            memcpy(prev, cur, sizeof(int) * 3 * (size_t)nb);
        }
        for (int f = 0; f < nf; f++) {
            local[f][0] = pos[f][0] - pos[0][0];
            local[f][1] = pos[f][2] - pos[0][2];
        }
        if (sp->xz == XZ_SEPH || sp->xz == XZ_SEPH_LOCAL) {
            int *sfpos = NULL, nsf = 0;
            int first[MAXROT][3];
            if (decode_motion(tpl->mot[sp->slot], tpl->motn[sp->slot], tpl->nbones + 1, &sfpos, &nsf, first, e)) {
                free(pos); free(angs); free(xz); free(local); free(seph); goto done;
            }
            int den = nf - 1 > 1 ? nf - 1 : 1;
            for (int i = 0; i < nf; i++) {
                int64_t k = dm_rint_i((double)(i * (nsf - 1)) / (double)den);
                if (k < 0 || k >= nsf) { free(sfpos); free(pos); free(angs); free(xz); free(local); free(seph); pk_fail(e, "bad template motion"); goto done; }
                seph[i][0] = (double)sfpos[3 * k];
                seph[i][1] = (double)sfpos[3 * k + 2];
            }
            free(sfpos);
        }
        for (int f = 0; f < nf; f++) {
            if (sp->xz == XZ_ZERO) { xz[f][0] = 0.0; xz[f][1] = 0.0; }
            else if (sp->xz == XZ_LOCAL) { xz[f][0] = local[f][0]; xz[f][1] = local[f][1]; }
            else if (sp->xz == XZ_SEPH) { xz[f][0] = seph[f][0]; xz[f][1] = seph[f][1]; }
            else { xz[f][0] = seph[f][0] + local[f][0]; xz[f][1] = seph[f][1] + local[f][1]; }
        }
        for (int f = 0; f < nf; f++) {
            Frame *fr = &frames[f];
            memset(fr, 0, sizeof *fr);
            fr->pos[0] = (int)dm_rint_i(xz[f][0]);
            fr->pos[1] = (int)dm_rint_i(pos[f][1]);
            fr->pos[2] = (int)dm_rint_i(xz[f][1]);
            for (int k = 0; k < 3; k++) fr->ang[0][k] = ROOT_ANGLES[k];
            for (int r = 0; r < nb; r++) memcpy(fr->ang[r + 1], angs[f][r], sizeof(int) * 3);
        }
        if (sp->slot == 0) model->first_frame = frames[0];
        free(pos); free(angs); free(xz); free(local); free(seph);
        PkBytes *m = &model->motions[sp->slot];
        pk_bytes_free(m);
        if (encode_motion(frames, nf, nb + 1, m, e)) goto done;
        Frame *wf = (Frame *)calloc((size_t)nf, sizeof(Frame));
        if (!wf) { pk_fail(e, "out of memory"); goto done; }
        for (int f = 0; f < nf; f++) memcpy(wf[f].pos, root_pos, sizeof root_pos);
        PkBytes *wm = &model->motions[BODY_SLOTS + sp->slot];
        pk_bytes_free(wm);
        int er = encode_motion(wf, nf, 1, wm, e);
        free(wf);
        if (er) goto done;
    }
    (void)nstretch; (void)stretch_list; (void)weap_body;
    rc = 0;
done:
    if (c) for (int s = 0; s < NPLAN; s++) free(c->worlds[s]);
    free(c); free(P); free(N); free(pieces); free(frames);
    pk_bytes_free(&body_motion);
    pk_bytes_free(&weap_motion);
    if (rc) model_free(model);
    return rc;
}

/* ------------------------------------------------------------------ assembly */
static int patch_settings(const uint8_t *settings, size_t n, PkBytes *out, PkErr *e) {
    if (n < 0x68 + 74 * 4) return pk_fail(e, "settings section too short");
    if (pk_bytes_put(out, settings, n)) return pk_fail(e, "out of memory");
    for (size_t i = 0; i < sizeof SCRIPT_PATCHES / sizeof SCRIPT_PATCHES[0]; i++) {
        uint32_t tab = le32(settings, 0x68 + 4 * (size_t)SCRIPT_PATCHES[i][0]);
        size_t at = (size_t)tab + (size_t)SCRIPT_PATCHES[i][1];
        if (at >= n || out->p[at] != SCRIPT_PATCHES[i][2]) return pk_fail(e, "unexpected byte in action script");
        out->p[at] = (uint8_t)SCRIPT_PATCHES[i][3];
    }
    return 0;
}

static int pack_skeleton(const Model *m, PkBytes *o) {
    int rc = 0;
    PkBytes body = {0};
    size_t base = 12 + 8 * (size_t)m->nb;
    size_t *offs = (size_t *)calloc((size_t)m->nb + 1, sizeof(size_t));
    if (!offs) return -1;
    for (int i = 1; i <= m->nb; i++) {
        if (m->bones[i - 1].part) {
            offs[i] = base + body.n;
            rc |= part_pack(m->bones[i - 1].part, &body);
        }
    }
    rc |= pk_bytes_put_u32(o, (uint32_t)m->nb);
    rc |= pk_bytes_put_u16(o, 0); rc |= pk_bytes_put_u16(o, 0); rc |= pk_bytes_put_u32(o, 0);
    for (int i = 1; i <= m->nb; i++) {
        rc |= pk_bytes_put_u16(o, (unsigned)m->bones[i - 1].parent);
        rc |= pk_bytes_put_u16(o, (unsigned)(uint16_t)m->bones[i - 1].length);
        rc |= pk_bytes_put_u32(o, (uint32_t)offs[i]);
    }
    rc |= pk_bytes_put(o, body.p, body.n);
    pk_bytes_free(&body);
    free(offs);
    return rc ? -1 : 0;
}

int ff7_battle_emit(const SsbAssets *a, const uint8_t *sefiros, size_t sefiros_size, PkBytes *lzs, PkErr *e) {
    Template tpl;
    Model model;
    PkBytes sk = {0}, settings = {0}, decoded = {0};
    int rc = -1;
    memset(&model, 0, sizeof model);
    if (template_load(&tpl, sefiros, sefiros_size, e)) return -1;
    int *sfpos = NULL, nsf = 0;
    int first[MAXROT][3];
    if (decode_motion(tpl.mot[0], tpl.motn[0], tpl.nbones + 1, &sfpos, &nsf, first, e)) goto done;
    int sfp0[3] = {sfpos[0], sfpos[1], sfpos[2]};
    free(sfpos);
    double retail = winding_outward(tpl.bones, tpl.nbones, sfp0, first);
    if (build_pikachu(a, &tpl, 0, &model, e)) goto done;
    double ours = winding_outward(model.bones, model.nb, model.first_frame.pos, model.first_frame.ang);
    if (ours * retail < 0) {
        model_free(&model);
        if (build_pikachu(a, &tpl, 1, &model, e)) goto done;
    }
    if (patch_settings(tpl.settings, tpl.settings_n, &settings, e)) goto done;
    if (pack_skeleton(&model, &sk)) { pk_fail(e, "out of memory"); goto done; }
    /* sections: skeleton, settings, motions[], tim, weapons[] */
    {
        size_t nchunks = 3 + (size_t)tpl.nmotions + (size_t)tpl.nweapons - 1 + 1;
        nchunks = 2 + (size_t)tpl.nmotions + 1 + (size_t)tpl.nweapons;
        PkBytes weapon = {0};
        if (minimal_weapon_bytes(&weapon)) { pk_fail(e, "out of memory"); goto done; }
        const uint8_t **cp = (const uint8_t **)malloc(sizeof(uint8_t *) * nchunks);
        size_t *cn = (size_t *)malloc(sizeof(size_t) * nchunks);
        if (!cp || !cn) { free(cp); free(cn); pk_bytes_free(&weapon); pk_fail(e, "out of memory"); goto done; }
        size_t k = 0;
        cp[k] = sk.p; cn[k++] = sk.n;
        cp[k] = settings.p; cn[k++] = settings.n;
        for (int i = 0; i < tpl.nmotions; i++) { cp[k] = model.motions[i].p; cn[k++] = model.motions[i].n; }
        cp[k] = model.tim.p; cn[k++] = model.tim.n;
        for (int i = 0; i < tpl.nweapons; i++) { cp[k] = weapon.p; cn[k++] = weapon.n; }
        int er = 0;
        er |= pk_bytes_put_u32(&decoded, (uint32_t)nchunks);
        size_t cursor = 4 + nchunks * 4;
        for (size_t i = 0; i < nchunks; i++) {
            if (!cn[i] || cn[i] % 4) { er = -2; break; }
            er |= pk_bytes_put_u32(&decoded, (uint32_t)cursor);
            cursor += cn[i];
        }
        if (!er) for (size_t i = 0; i < nchunks; i++) er |= pk_bytes_put(&decoded, cp[i], cn[i]);
        free(cp); free(cn); pk_bytes_free(&weapon);
        if (er == -2) { pk_fail(e, "Battle model sections must be nonempty and aligned"); goto done; }
        if (er) { pk_fail(e, "out of memory"); goto done; }
    }
    if (decoded.n > tpl.decoded_n) { pk_fail(e, "decoded model exceeds the SEFIROS budget"); goto done; }
    if (lzs_compress(decoded.p, decoded.n, lzs, e)) goto done;
    rc = 0;
done:
    pk_bytes_free(&sk); pk_bytes_free(&settings); pk_bytes_free(&decoded);
    model_free(&model);
    template_free(&tpl);
    return rc;
}

int ff7_mode2_pack(const uint8_t *data, size_t n, PkBytes *out, PkErr *e) {
    static const uint8_t sub[8] = {0, 0, 8, 0, 0, 0, 8, 0};
    if (!n) return pk_fail(e, "empty input");
    for (size_t off = 0; off < n; off += 2048) {
        size_t take = n - off < 2048 ? n - off : 2048;
        if (pk_bytes_put(out, sub, 8) || pk_bytes_put(out, data + off, take) || pk_bytes_put_zero(out, 2048 - take) ||
            pk_bytes_put_zero(out, 280))
            return pk_fail(e, "out of memory");
    }
    return 0;
}
