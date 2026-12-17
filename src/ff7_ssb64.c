#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic ignored "-Wunknown-pragmas"
#endif
#pragma STDC FP_CONTRACT OFF
#include "ff7_ssb64.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "ff7_detmath.h"

#define RELOC_TABLE_ROM_ADDR 0x001AC870u
#define RELOC_FILE_COUNT 2132u
#define RELOC_TABLE_ENTRY_SIZE 12u
#define RELOC_DATA_START (RELOC_TABLE_ROM_ADDR + (RELOC_FILE_COUNT + 1u) * RELOC_TABLE_ENTRY_SIZE)
#define MODEL_ID 341u
#define MODEL_JOINT_TREE 0x2650u
#define GL_LIGHTING 0x00020000u

static const struct { unsigned id; const char *name; } CLIP_TABLE[SSB_CLIPS] = {
    {1957, "Idle"}, {1963, "Run"}, {1962, "Dash"}, {1968, "JumpB"},
    {1981, "Damaged1"}, {2096, "Damage"}, {2067, "DownBackD"},
    {2068, "DownBackU"}, {1980, "Sleep"}, {2016, "Jab1"}, {2019, "FTilt"},
    {2023, "FSmash"}, {2033, "ShieldOn"}, {2034, "ShieldOff"},
    {2090, "DownSpecialStart"}, {2092, "DownSpecialEnd"},
    {2086, "NeutralSpecialGround"}, {1997, "Taunt"},
    {1998, "LightItemPickup"}, {477, "Win1"}, {478, "Win2"},
    {2081, "Appear1"},
};
#define EVENT32_CLIP 2081u

enum { HOLD, LINEAR, CUBIC, STEP };
enum { OP_END, OP_BLOCK, OP_SETVALBLOCK, OP_SETVAL, OP_SETVALRATEBLOCK, OP_SETVALRATE, OP_SETTARGETRATE,
       OP_SETVAL0RATEBLOCK, OP_SETVAL0RATE, OP_SETVALAFTERBLOCK, OP_SETVALAFTER, OP_ADDLENGTH,
       OP_SETTRANSLATEINTERP, OP_LOOP, OP_SETFLAGS };
#define TRK_TRAI 3

/* ------------------------------------------------------------------ byte reads */
typedef struct Rd {
    const uint8_t *b;
    size_t n;
    int bad;
} Rd;

static uint32_t rd_u16(Rd *r, int64_t o) {
    if (o < 0 || (uint64_t)o + 2 > r->n) { r->bad = 1; return 0; }
    return ((uint32_t)r->b[o] << 8) | r->b[o + 1];
}
static int rd_s16(Rd *r, int64_t o) {
    uint32_t v = rd_u16(r, o);
    return v & 0x8000u ? (int)v - 65536 : (int)v;
}
static uint32_t rd_u32(Rd *r, int64_t o) {
    if (o < 0 || (uint64_t)o + 4 > r->n) { r->bad = 1; return 0; }
    return ((uint32_t)r->b[o] << 24) | ((uint32_t)r->b[o + 1] << 16) | ((uint32_t)r->b[o + 2] << 8) | r->b[o + 3];
}
static double rd_f32(Rd *r, int64_t o) {
    uint32_t v = rd_u32(r, o);
    union { uint32_t u; float f; } c;
    c.u = v;
    return (double)c.f;
}

/* ------------------------------------------------------------------ VPK0 */
typedef struct Bits {
    const uint8_t *d;
    size_t nbits, pos;
    int bad;
} Bits;

static uint32_t bits_read(Bits *b, unsigned count) {
    if (count > 32 || b->pos + count > b->nbits) { b->bad = 1; return 0; }
    uint32_t v = 0;
    for (unsigned i = 0; i < count; i++) {
        v = (v << 1) | (uint32_t)((b->d[b->pos >> 3] >> (7 - (b->pos & 7))) & 1);
        b->pos++;
    }
    return v;
}

#define HUFF_MAX 1024
typedef struct Huff {
    int value[HUFF_MAX], left[HUFF_MAX], right[HUFF_MAX];
    int n, root;
} Huff;

static int huff_tree(Bits *b, Huff *h) {
    int stack[HUFF_MAX], sp = 0;
    h->n = 0;
    for (;;) {
        uint32_t branch = bits_read(b, 1);
        if (b->bad) return -1;
        if (branch && sp < 2) {
            if (sp == 0) return -1;
            h->root = stack[0];
            return 0;
        }
        if (h->n >= HUFF_MAX - 1) return -1;
        if (branch) {
            h->value[h->n] = 0;
            h->left[h->n] = stack[sp - 2];
            h->right[h->n] = stack[sp - 1];
            sp -= 2;
            stack[sp++] = h->n++;
        } else {
            h->value[h->n] = (int)bits_read(b, 8);
            h->left[h->n] = h->right[h->n] = -1;
            stack[sp++] = h->n++;
            if (b->bad) return -1;
        }
    }
}

static int huff_decode(Bits *b, const Huff *h) {
    int node = h->root;
    while (h->left[node] >= 0) {
        node = bits_read(b, 1) ? h->right[node] : h->left[node];
        if (b->bad) return 0;
    }
    return h->value[node];
}

/* Decodes into out[expected]; returns 0 on success. */
static int vpk0_decode(const uint8_t *src, size_t n, uint8_t *out, size_t expected, PkErr *e) {
    if (n < 9 || memcmp(src, "vpk0", 4) != 0) return pk_fail(e, "expected a VPK0 stream");
    Rd r = {src, n, 0};
    uint32_t output_size = rd_u32(&r, 4);
    if (output_size != expected) return pk_fail(e, "VPK0 size mismatch");
    Bits b = {src + 4, (n - 4) * 8, 0, 0};
    bits_read(&b, 32);
    uint32_t sample_method = bits_read(&b, 8);
    Huff *offsets = (Huff *)malloc(sizeof(Huff) * 2);
    if (!offsets) return pk_fail(e, "out of memory");
    Huff *lengths = offsets + 1;
    int rc = -1;
    if (huff_tree(&b, offsets) || huff_tree(&b, lengths)) { pk_fail(e, "VPK0 bad huffman tree"); goto done; }
    size_t len = 0;
    while (len < output_size) {
        if (bits_read(&b, 1) == 0) {
            out[len++] = (uint8_t)bits_read(&b, 8);
            if (b.bad) { pk_fail(e, "VPK0 bitstream ended unexpectedly"); goto done; }
            continue;
        }
        unsigned offset_bits = (unsigned)huff_decode(&b, offsets);
        int64_t value = offset_bits ? (int64_t)bits_read(&b, offset_bits) : 0;
        int64_t from;
        if (sample_method) {
            int64_t sub = 0;
            if (value <= 2) {
                sub = value + 1;
                unsigned eb = (unsigned)huff_decode(&b, offsets);
                value = eb ? (int64_t)bits_read(&b, eb) : 0;
            }
            from = (int64_t)len - value * 4 - sub + 8;
        } else {
            from = (int64_t)len - value;
        }
        unsigned lb = (unsigned)huff_decode(&b, lengths);
        uint32_t length = lb ? bits_read(&b, lb) : 0;
        if (b.bad) { pk_fail(e, "VPK0 bitstream ended unexpectedly"); goto done; }
        for (uint32_t i = 0; i < length; i++) {
            if (from < 0 || from >= (int64_t)len) { pk_fail(e, "VPK0 invalid back-reference"); goto done; }
            out[len] = out[from];
            len++;
            from++;
            if (len == output_size) break;
        }
    }
    rc = 0;
done:
    free(offsets);
    return rc;
}

/* malloc'd decoded reloc file */
static int extract_reloc(const uint8_t *rom, size_t rom_size, unsigned id, uint8_t **out, size_t *out_n,
                         PkErr *e) {
    if (id >= RELOC_FILE_COUNT) return pk_fail(e, "invalid reloc file id");
    Rd r = {rom, rom_size, 0};
    uint64_t off = RELOC_TABLE_ROM_ADDR + (uint64_t)id * RELOC_TABLE_ENTRY_SIZE;
    uint32_t first = rd_u32(&r, (int64_t)off);
    uint32_t cwords = rd_u16(&r, (int64_t)off + 6), dwords = rd_u16(&r, (int64_t)off + 10);
    if (r.bad) return pk_fail(e, "reloc table out of range");
    int compressed = (int)(first >> 31);
    uint64_t begin = RELOC_DATA_START + (uint64_t)(first & 0x7FFFFFFFu);
    uint64_t end = begin + (uint64_t)cwords * 4;
    if (end > rom_size) return pk_fail(e, "reloc points outside the ROM");
    size_t want = (size_t)dwords * 4;
    uint8_t *buf = (uint8_t *)malloc(want ? want : 1);
    if (!buf) return pk_fail(e, "out of memory");
    if (compressed) {
        if (vpk0_decode(rom + begin, (size_t)(end - begin), buf, want, e)) { free(buf); return -1; }
    } else {
        if ((size_t)(end - begin) < want) { free(buf); return pk_fail(e, "reloc decoded to the wrong size"); }
        memcpy(buf, rom + begin, want);
    }
    *out = buf;
    *out_n = want;
    return 0;
}

/* pointer tokens: 0 = none */
static int token_word(uint32_t word, uint32_t *off) {
    if (word == 0 || (word >> 16) == 0x0E00u) return 0;
    uint32_t o = (word & 0xFFFFu) * 4u;
    if (!o) return 0;
    *off = o;
    return 1;
}
static int token(Rd *r, int64_t at, uint32_t *off) { return token_word(rd_u32(r, at), off); }

/* ------------------------------------------------------------------ model */
typedef struct Mobj {
    uint32_t offset;
    int format;
    int has_sprite;
    uint32_t sprite;
    int has_pal;
    uint32_t pal_off;
    uint8_t pal[16][4];
    int w, h;
    uint8_t color[4];
} Mobj;

static void rgba5551(uint32_t v, uint8_t o[4]) {
    o[0] = (uint8_t)((((v >> 11) & 31u) * 255u) / 31u);
    o[1] = (uint8_t)((((v >> 6) & 31u) * 255u) / 31u);
    o[2] = (uint8_t)((((v >> 1) & 31u) * 255u) / 31u);
    o[3] = (uint8_t)((v & 1u) * 255u);
}

static int read_mobj(Rd *r, uint32_t offset, Mobj *m, PkErr *e) {
    if ((uint64_t)offset + 0x78 > r->n) return pk_fail(e, "MObjSub exceeds model");
    uint32_t st, pt;
    memset(m, 0, sizeof *m);
    int have_st = token(r, (int64_t)offset + 4, &st);
    int have_pt = token(r, (int64_t)offset + 0x2C, &pt);
    if (have_st) m->has_sprite = token(r, st, &m->sprite);
    if (have_pt) m->has_pal = token(r, pt, &m->pal_off);
    if (m->has_pal) {
        if ((uint64_t)m->pal_off + 32 > r->n) return pk_fail(e, "palette exceeds model");
        for (int i = 0; i < 16; i++) rgba5551(rd_u16(r, m->pal_off + 2 * i), m->pal[i]);
    }
    m->offset = offset;
    m->format = r->b[offset + 2];
    m->w = (int)rd_u16(r, offset + 0x0C);
    m->h = (int)rd_u16(r, offset + 0x0E);
    for (int i = 0; i < 4; i++) m->color[i] = r->b[offset + 0x50 + i];
    if (r->bad) return pk_fail(e, "model read out of range");
    return 0;
}

typedef struct Op3 { uint32_t opc, w0, w1; } Op3;

static int decode_dl(Rd *r, uint32_t offset, Op3 *ops, int *nops, PkErr *e) {
    uint64_t cur = offset;
    for (int i = 0; i < 4096; i++) {
        if (cur + 8 > r->n) return pk_fail(e, "display list ran past model EOF");
        uint32_t w0 = rd_u32(r, (int64_t)cur), w1 = rd_u32(r, (int64_t)cur + 4);
        cur += 8;
        ops[i].opc = w0 >> 24;
        ops[i].w0 = w0;
        ops[i].w1 = w1;
        if ((w0 >> 24) == 0xDF) { *nops = i + 1; return 0; }
    }
    return pk_fail(e, "display list lacks G_ENDDL");
}

typedef struct Slot { int valid, joint, lit; double v[9]; } Slot;

typedef struct Builder {
    SsbTexture *tex; int ntex, captex;
    SsbMaterial *mat; int nmat, capmat;
    SsbTri *tri; int ntri, captri;
} Builder;

static int builder_texture(Builder *B, const uint8_t *model, size_t model_n, uint32_t image_off,
                           const Mobj *mo, int w, int h, int *out, PkErr *e) {
    int64_t kpal = mo->has_pal ? (int64_t)mo->pal_off : -1;
    for (int i = 0; i < B->ntex; i++) {
        if (B->tex[i].key_image == image_off && B->tex[i].key_pal == kpal && B->tex[i].w == w && B->tex[i].h == h) {
            *out = i;
            return 0;
        }
    }
    if (!mo->has_pal) return pk_fail(e, "CI4 material without palette");
    size_t need = ((size_t)w * (size_t)h + 1) / 2;
    if ((uint64_t)image_off + need > model_n) return pk_fail(e, "CI4 texture data truncated");
    if (B->ntex == B->captex) {
        int cap = B->captex ? B->captex * 2 : 8;
        SsbTexture *p = (SsbTexture *)realloc(B->tex, sizeof(SsbTexture) * (size_t)cap);
        if (!p) return pk_fail(e, "out of memory");
        B->tex = p;
        B->captex = cap;
    }
    SsbTexture *t = &B->tex[B->ntex];
    memset(t, 0, sizeof *t);
    t->w = w; t->h = h;
    t->key_image = image_off; t->key_pal = kpal;
    memcpy(t->pal, mo->pal, sizeof t->pal);
    t->idx = (uint8_t *)malloc((size_t)w * (size_t)h);
    if (!t->idx) return pk_fail(e, "out of memory");
    for (int n = 0; n < w * h; n++) {
        uint8_t b = model[image_off + (size_t)(n >> 1)];
        t->idx[n] = (n & 1) == 0 ? (uint8_t)(b >> 4) : (uint8_t)(b & 15);
    }
    *out = B->ntex++;
    return 0;
}

static int builder_material(Builder *B, int texture, const uint8_t color[4], const int sampler[4], int *out,
                            PkErr *e) {
    int samp[4] = {0, 0, 0, 0};
    if (texture >= 0) memcpy(samp, sampler, sizeof samp);
    for (int i = 0; i < B->nmat; i++) {
        if (B->mat[i].texture == texture && memcmp(B->mat[i].color, color, 4) == 0 &&
            memcmp(B->mat[i].sampler, samp, sizeof samp) == 0) {
            *out = i;
            return 0;
        }
    }
    if (B->nmat == B->capmat) {
        int cap = B->capmat ? B->capmat * 2 : 8;
        SsbMaterial *p = (SsbMaterial *)realloc(B->mat, sizeof(SsbMaterial) * (size_t)cap);
        if (!p) return pk_fail(e, "out of memory");
        B->mat = p;
        B->capmat = cap;
    }
    SsbMaterial *m = &B->mat[B->nmat];
    m->texture = texture;
    memcpy(m->color, color, 4);
    memcpy(m->sampler, samp, sizeof samp);
    *out = B->nmat++;
    return 0;
}

static int s16_of(uint32_t v) { return v & 0x8000u ? (int)v - 65536 : (int)v; }

static int run_joint_dl(Rd *r, int joint, const Op3 *ops, int nops, const Mobj *mobjs, int nmobjs, Slot *slots,
                        Builder *B, PkErr *e) {
    int lit = 1;
    const Mobj *material = NULL;
    int tex = -1;
    int tex_w = 1, tex_h = 1;
    int cms = 0, cmt = 0, masks = 0, maskt = 0;
    double uls = 0.0, ult = 0.0, lrs = 0.0, lrt = 0.0;
    double sc_s = 1.0, sc_t = 1.0;
    uint8_t cur_color[4] = {255, 217, 51, 255};
    int cur_image = 0;
    int pending = 0;
    uint32_t pending_off = 0;
    const Mobj *pending_mo = NULL;

    for (int oi = 0; oi < nops; oi++) {
        uint32_t opc = ops[oi].opc, w0 = ops[oi].w0, w1 = ops[oi].w1;
        if (opc == 0xDE && (w1 >> 24) == 0x0E) {
            uint32_t mi = (w1 & 0x00FFFFFFu) / 8u;
            if (mi >= (uint32_t)nmobjs) return pk_fail(e, "missing material");
            material = &mobjs[mi];
            if (material->format == 2) {
                if (material->has_sprite) {
                    pending = 1; pending_off = material->sprite; pending_mo = material;
                    tex = -1; cur_image = 1;
                }
            } else {
                tex = -1; tex_w = 1; tex_h = 1; cur_image = 0; pending = 0;
                memcpy(cur_color, material->color, 4);
            }
        } else if (opc == 0xF2 && ((w1 >> 24) & 7u) == 0) {
            uls = (double)((w0 >> 12) & 0xFFFu) / 4.0;
            ult = (double)(w0 & 0xFFFu) / 4.0;
            lrs = (double)((w1 >> 12) & 0xFFFu) / 4.0;
            lrt = (double)(w1 & 0xFFFu) / 4.0;
        } else if (opc == 0xF5 && ((w1 >> 24) & 7u) == 0) {
            cms = (int)((w1 >> 8) & 3u);
            cmt = (int)((w1 >> 18) & 3u);
            masks = (int)((w1 >> 4) & 15u);
            maskt = (int)((w1 >> 14) & 15u);
        } else if (opc == 0xD7) {
            sc_s = (double)(w1 >> 16) / 65536.0;
            sc_t = (double)(w1 & 0xFFFFu) / 65536.0;
        } else if (opc == 0xFD && material != NULL && material->format == 2) {
            uint32_t ptr;
            if (token_word(w1, &ptr)) {
                pending = 1; pending_off = ptr; pending_mo = material;
                tex = -1; cur_image = 1;
            }
        } else if (opc == 0xD9) {
            uint32_t clear = (~w0) & 0xFFFFFFu, setb = w1;
            lit = (lit && !(clear & GL_LIGHTING)) || (setb & GL_LIGHTING) ? 1 : 0;
        } else if (opc == 0x01) {
            int n = (int)((w0 >> 12) & 0xFFu);
            int v0 = (int)((w0 >> 1) & 0x7Fu) - n;
            uint32_t ptr;
            if (!token_word(w1, &ptr)) continue;
            for (int i = 0; i < n; i++) {
                if (0 <= v0 + i && v0 + i < 32) {
                    int64_t o = (int64_t)ptr + (int64_t)i * 16;
                    Slot *s = &slots[v0 + i];
                    s->valid = 1; s->joint = joint; s->lit = lit;
                    s->v[0] = rd_s16(r, o); s->v[1] = rd_s16(r, o + 2); s->v[2] = rd_s16(r, o + 4);
                    s->v[3] = (double)rd_s16(r, o + 8) / 32.0;
                    s->v[4] = (double)rd_s16(r, o + 10) / 32.0;
                    for (int k = 0; k < 4; k++) {
                        if (o + 12 + k < 0 || (uint64_t)(o + 12 + k) >= r->n) { r->bad = 1; s->v[5 + k] = 0; }
                        else s->v[5 + k] = r->b[o + 12 + k];
                    }
                    if (r->bad) return pk_fail(e, "vertex read out of range");
                }
            }
        } else if (opc == 0x02) {
            uint32_t where = (w0 >> 16) & 0xFFu, slot = (w0 & 0xFFFFu) >> 1;
            if (slot >= 32 || !slots[slot].valid) return pk_fail(e, "modify unloaded vertex");
            double *v = slots[slot].v;
            if (where == 0x10) {
                v[5] = (double)((w1 >> 24) & 255u); v[6] = (double)((w1 >> 16) & 255u);
                v[7] = (double)((w1 >> 8) & 255u); v[8] = (double)(w1 & 255u);
            } else if (where == 0x14) {
                v[3] = (double)s16_of(w1 >> 16) / 32.0;
                v[4] = (double)s16_of(w1 & 0xFFFFu) / 32.0;
            }
        } else if (opc == 0x05 || opc == 0x06) {
            uint32_t words[2] = {w0, w1};
            int nw = opc == 0x05 ? 1 : 2;
            for (int wi = 0; wi < nw; wi++) {
                uint32_t wd = words[wi];
                uint32_t idxs[3] = {((wd >> 16) & 0xFFu) / 2u, ((wd >> 8) & 0xFFu) / 2u, (wd & 0xFFu) / 2u};
                Slot cs[3];
                for (int c = 0; c < 3; c++) {
                    if (idxs[c] >= 32 || !slots[idxs[c]].valid)
                        return pk_fail(e, "triangle references unloaded vertex");
                    cs[c] = slots[idxs[c]];
                }
                if (pending) {
                    tex_w = masks ? (1 << masks) : (pending_mo->w > 1 ? pending_mo->w : 1);
                    tex_h = maskt ? (1 << maskt) : (pending_mo->h > 1 ? pending_mo->h : 1);
                    if (builder_texture(B, r->b, r->n, pending_off, pending_mo, tex_w, tex_h, &tex, e)) return -1;
                    pending = 0;
                }
                int textured = tex >= 0 && cur_image;
                double us[3] = {0.0, 0.0, 0.0}, vs[3] = {0.0, 0.0, 0.0};
                int sampler[4] = {0, 0, 0, 0};
                if (textured) {
                    for (int c = 0; c < 3; c++) {
                        us[c] = (cs[c].v[3] * sc_s - uls) / (double)tex_w;
                        vs[c] = (cs[c].v[4] * sc_t - ult) / (double)tex_h;
                    }
                    sampler[0] = cms; sampler[1] = cmt;
                    sampler[2] = (int)(lrs - uls) + 1;
                    sampler[3] = (int)(lrt - ult) + 1;
                }
                int mat = 0;
                if (builder_material(B, textured ? tex : -1, cur_color, sampler, &mat, e)) return -1;
                if (B->ntri == B->captri) {
                    int cap = B->captri ? B->captri * 2 : 512;
                    SsbTri *p = (SsbTri *)realloc(B->tri, sizeof(SsbTri) * (size_t)cap);
                    if (!p) return pk_fail(e, "out of memory");
                    B->tri = p;
                    B->captri = cap;
                }
                SsbTri *t = &B->tri[B->ntri++];
                memset(t, 0, sizeof *t);
                t->joint = joint;
                t->mat = mat;
                for (int c = 0; c < 3; c++) {
                    t->src[c] = cs[c].joint;
                    for (int k = 0; k < 3; k++) t->pos[c][k] = cs[c].v[k];
                    t->uv[c][0] = us[c];
                    t->uv[c][1] = vs[c];
                    if (cs[c].lit) {
                        for (int k = 0; k < 3; k++) {
                            int x = (int)cs[c].v[5 + k];
                            t->nrm[c][k] = (double)(x >= 128 ? x - 256 : x) / 127.0;
                        }
                    }
                }
            }
        }
    }
    return 0;
}

static int load_model(const uint8_t *rom, size_t rom_n, SsbAssets *a, PkErr *e) {
    uint8_t *model = NULL;
    size_t model_n = 0;
    int rc = -1;
    Builder B;
    memset(&B, 0, sizeof B);
    Op3 *ops = NULL;
    if (extract_reloc(rom, rom_n, MODEL_ID, &model, &model_n, e)) return -1;
    Rd r = {model, model_n, 0};
    int depth_joint[256];
    for (int i = 0; i < 256; i++) depth_joint[i] = -1;
    for (int i = 0; i < SSB_JOINTS; i++) {
        uint32_t off = MODEL_JOINT_TREE + (uint32_t)i * 44u;
        uint32_t depth = rd_u32(&r, off), dlw = rd_u32(&r, off + 4);
        SsbJoint *j = &a->joints[i];
        double vals[9];
        for (int k = 0; k < 9; k++) vals[k] = rd_f32(&r, off + 8 + 4 * (uint32_t)k);
        if (r.bad || depth >= 256) { pk_fail(e, "bad joint tree"); goto done; }
        j->parent = depth ? depth_joint[depth - 1] : -1;
        for (int k = 0; k < 3; k++) { j->t[k] = vals[k]; j->r[k] = vals[3 + k]; j->s[k] = vals[6 + k]; }
        j->tri0 = j->tri1 = 0;
        depth_joint[depth] = i;
        /* dl offset kept in tri0/tri1 pass below */
        (void)dlw;
    }
    ops = (Op3 *)malloc(sizeof(Op3) * 4096);
    if (!ops) { pk_fail(e, "out of memory"); goto done; }
    Slot slots[32];
    memset(slots, 0, sizeof slots);
    for (int ji = 0; ji < SSB_JOINTS; ji++) {
        uint32_t off = MODEL_JOINT_TREE + (uint32_t)ji * 44u;
        uint32_t dl_off;
        int have_dl = token_word(rd_u32(&r, off + 4), &dl_off);
        uint32_t ml;
        int have_ml = token(&r, (int64_t)ji * 4, &ml);
        Mobj mobjs[16];
        int nm = 0;
        if (have_ml) {
            int done_list = 0;
            for (int i = 0; i < 16; i++) {
                uint32_t t;
                if (!token(&r, (int64_t)ml + (int64_t)i * 4, &t)) { done_list = 1; break; }
                if (read_mobj(&r, t, &mobjs[nm], e)) goto done;
                nm++;
            }
            if (!done_list) { pk_fail(e, "pointer list lacks a terminator"); goto done; }
        }
        if (r.bad) { pk_fail(e, "model read out of range"); goto done; }
        if (!have_dl) continue;
        int nops = 0;
        if (decode_dl(&r, dl_off, ops, &nops, e)) goto done;
        a->joints[ji].tri0 = B.ntri;
        if (run_joint_dl(&r, ji, ops, nops, mobjs, nm, slots, &B, e)) goto done;
        a->joints[ji].tri1 = B.ntri;
    }
    a->tris = B.tri; a->ntris = B.ntri;
    a->tex = B.tex; a->ntex = B.ntex;
    a->mats = B.mat; a->nmats = B.nmat;
    B.tri = NULL; B.tex = NULL; B.mat = NULL; B.ntex = 0;
    rc = 0;
done:
    free(ops);
    free(model);
    free(B.tri);
    for (int i = 0; i < B.ntex; i++) free(B.tex[i].idx);
    free(B.tex);
    free(B.mat);
    return rc;
}

/* ------------------------------------------------------------------ animation */
typedef struct Op {
    int kind;
    double dur;
    int flags;
    double val[SSB_TRACKS][2];
} Op;

#define MAX_OPS 4096

static int decode_figatree(Rd *r, uint32_t start, Op *ops, int *nops) {
    uint64_t cur = start;
    static const int words[15] = {0, 0, 1, 1, 2, 2, 1, 1, 1, 1, 1, 0, 0, 0, 0};
    int n = 0;
    for (int it = 0; it < MAX_OPS; it++) {
        uint32_t cmd = rd_u16(r, (int64_t)cur);
        if (r->bad) return -1;
        cur += 2;
        unsigned opc = cmd >> 11, flags = (cmd >> 1) & 0x3FFu, toggle = cmd & 1u;
        Op *o = &ops[n];
        memset(o, 0, sizeof *o);
        if (opc == 0) { o->kind = OP_END; *nops = n + 1; return 0; }
        if (opc == 13) {
            (void)rd_s16(r, (int64_t)cur);
            if (r->bad) return -1;
            o->kind = OP_LOOP; *nops = n + 1; return 0;
        }
        if (opc == 12) { o->kind = OP_SETTRANSLATEINTERP; o->flags = (int)flags; n++; cur += 2; continue; }
        double dur = 0.0;
        if (toggle) { dur = (double)rd_u16(r, (int64_t)cur); cur += 2; }
        if (r->bad) return -1;
        if (opc > 14) return -1;
        o->kind = (int)opc; o->dur = dur; o->flags = (int)flags;
        if (opc == 1 || opc == 11 || opc == 14) { n++; continue; }
        for (int t = 0; t < SSB_TRACKS; t++) {
            if (flags & (1u << t)) {
                for (int w = 0; w < words[opc]; w++) {
                    o->val[t][w] = (double)rd_s16(r, (int64_t)cur);
                    cur += 2;
                }
            }
        }
        if (r->bad) return -1;
        n++;
    }
    return -1;
}

static int decode_event32(Rd *r, uint32_t start, Op *ops, int *nops) {
    uint64_t cur = start;
    int n = 0;
    for (int it = 0; it < MAX_OPS; it++) {
        uint32_t word = rd_u32(r, (int64_t)cur);
        if (r->bad) return -1;
        cur += 4;
        unsigned opc = word >> 25, flags = (word >> 15) & 0x3FFu, dur = word & 0x7FFFu;
        Op *o = &ops[n];
        memset(o, 0, sizeof *o);
        if (opc == 0) { o->kind = OP_END; *nops = n + 1; return 0; }
        if (opc == 1 || opc == 14) { o->kind = OP_LOOP; *nops = n + 1; return 0; }
        if (opc == 13) { o->kind = OP_SETTRANSLATEINTERP; o->flags = (int)flags; n++; cur += 4; continue; }
        if (opc == 16 || opc == 17) return -1;
        int kind;
        switch (opc) {
        case 2: kind = OP_BLOCK; break;
        case 3: kind = OP_SETVALBLOCK; break;
        case 4: kind = OP_SETVAL; break;
        case 5: kind = OP_SETVALRATEBLOCK; break;
        case 6: kind = OP_SETVALRATE; break;
        case 7: kind = OP_SETTARGETRATE; break;
        case 8: kind = OP_SETVAL0RATEBLOCK; break;
        case 9: kind = OP_SETVAL0RATE; break;
        case 10: kind = OP_SETVALAFTERBLOCK; break;
        case 11: kind = OP_SETVALAFTER; break;
        case 12: kind = OP_ADDLENGTH; break;
        case 15: kind = OP_SETFLAGS; break;
        default: return -1;
        }
        o->kind = kind; o->dur = (double)dur; o->flags = (int)flags;
        if (opc == 2 || opc == 12 || opc == 15) { n++; continue; }
        int nf = (opc == 5 || opc == 6) ? 2 : 1;
        for (int t = 0; t < SSB_TRACKS; t++) {
            if (flags & (1u << t)) {
                for (int k = 0; k < nf; k++) o->val[t][k] = rd_f32(r, (int64_t)cur + 4 * k);
                cur += 4 * (unsigned)nf;
            }
        }
        if (r->bad) return -1;
        n++;
    }
    return -1;
}

static double raw_value(int track, double raw) {
    if (track < 3) return raw / 512.0;
    if (track < 7) return raw / 4.0;
    return raw / 4096.0;
}
static double raw_rate(int track, double raw) {
    if (track < 3) return raw / 512.0;
    if (track < 7) return raw / 32.0;
    return raw / 8192.0;
}

typedef struct SegList { SsbSeg *s[SSB_TRACKS]; int n[SSB_TRACKS], cap[SSB_TRACKS]; } SegList;

static void seglist_free(SegList *l) {
    for (int t = 0; t < SSB_TRACKS; t++) free(l->s[t]);
    memset(l, 0, sizeof *l);
}

static SsbSeg *seglist_push(SegList *l, int t) {
    if (l->n[t] == l->cap[t]) {
        int cap = l->cap[t] ? l->cap[t] * 2 : 8;
        SsbSeg *p = (SsbSeg *)realloc(l->s[t], sizeof(SsbSeg) * (size_t)cap);
        if (!p) return NULL;
        l->s[t] = p;
        l->cap[t] = cap;
    }
    return &l->s[t][l->n[t]++];
}

static int compile_segments(const Op *ops, int nops, int is_float, SegList *segs, double *length) {
    int has_state[SSB_TRACKS] = {0};
    double st_target[SSB_TRACKS] = {0}, st_rate[SSB_TRACKS] = {0};
    double frame = 0.0;
    memset(segs, 0, sizeof *segs);
    for (int oi = 0; oi < nops; oi++) {
        const Op *o = &ops[oi];
        int kind = o->kind;
        double dur = o->dur;
        if (kind == OP_BLOCK) { frame += dur; continue; }
        if (kind == OP_LOOP) continue;
        if (kind == OP_SETTARGETRATE) {
            for (int t = 0; t < SSB_TRACKS; t++) {
                if ((o->flags & (1 << t)) && t != TRK_TRAI) {
                    double pv = o->val[t][0];
                    has_state[t] = 1;
                    st_rate[t] = is_float ? pv : raw_rate(t, pv);
                }
            }
            continue;
        }
        if (kind == OP_ADDLENGTH) {
            for (int t = 0; t < SSB_TRACKS; t++)
                if ((o->flags & (1 << t)) && segs->n[t]) segs->s[t][segs->n[t] - 1].start -= dur;
            continue;
        }
        if (kind == OP_SETTRANSLATEINTERP) continue;
        if (kind == OP_SETFLAGS) { frame += dur; continue; }
        if (!(kind == OP_SETVALBLOCK || kind == OP_SETVAL || kind == OP_SETVALRATEBLOCK || kind == OP_SETVALRATE ||
              kind == OP_SETVAL0RATEBLOCK || kind == OP_SETVAL0RATE || kind == OP_SETVALAFTERBLOCK ||
              kind == OP_SETVALAFTER))
            continue;
        int is_block = (kind == OP_SETVALBLOCK || kind == OP_SETVALRATEBLOCK || kind == OP_SETVAL0RATEBLOCK ||
                        kind == OP_SETVALAFTERBLOCK) && dur > 0.0;
        for (int t = 0; t < SSB_TRACKS; t++) {
            if (!(o->flags & (1 << t))) continue;
            if (t == TRK_TRAI) continue;
            const double *pl = o->val[t];
            double target = is_float ? pl[0] : raw_value(t, pl[0]);
            has_state[t] = 1;
            double base = st_target[t], rate_base = st_rate[t];
            double rate_t;
            int k;
            if (kind == OP_SETVALRATEBLOCK || kind == OP_SETVALRATE) {
                rate_t = is_float ? pl[1] : raw_rate(t, pl[1]);
                k = CUBIC;
            } else if (kind == OP_SETVAL0RATEBLOCK || kind == OP_SETVAL0RATE) {
                rate_t = 0.0; k = CUBIC;
            } else if (kind == OP_SETVALAFTERBLOCK || kind == OP_SETVALAFTER) {
                rate_t = 0.0; k = STEP;
            } else {
                rate_t = 0.0; k = LINEAR;
            }
            if (dur > 0.0) {
                SsbSeg *s = seglist_push(segs, t);
                if (!s) return -1;
                s->start = frame; s->dur = dur; s->base = base; s->target = target;
                s->rate0 = rate_base; s->rate1 = rate_t; s->kind = k;
            } else if (k == STEP) {
                SsbSeg *s = seglist_push(segs, t);
                if (!s) return -1;
                s->start = frame; s->dur = 0.0; s->base = target; s->target = target;
                s->rate0 = 0.0; s->rate1 = 0.0; s->kind = HOLD;
            }
            st_target[t] = target;
            st_rate[t] = rate_t;
        }
        if (is_block) frame += dur;
    }
    for (int t = 0; t < SSB_TRACKS; t++) {
        if (has_state[t] && segs->n[t] == 0) {
            SsbSeg *s = seglist_push(segs, t);
            if (!s) return -1;
            s->start = 0.0; s->dur = 0.0; s->base = st_target[t]; s->target = st_target[t];
            s->rate0 = st_rate[t]; s->rate1 = st_rate[t]; s->kind = HOLD;
        }
    }
    *length = frame;
    return 0;
}

static int pointer_table_length(Rd *r, int *out) {
    uint32_t i = 0;
    for (int guard = 0; guard < 256; guard++) {
        uint32_t hi = rd_u32(r, (int64_t)i * 4) >> 16;
        if (r->bad) return -1;
        if (hi == 0xFFFFu) { *out = (int)i + 1; return 0; }
        if (hi <= i) return -1;
        i = hi;
    }
    return -1;
}

static int load_clip(const uint8_t *rom, size_t rom_n, unsigned reloc_id, const char *name, SsbClip *c,
                     Op *ops, PkErr *e) {
    uint8_t *raw = NULL;
    size_t raw_n = 0;
    memset(c, 0, sizeof *c);
    c->name = name;
    if (extract_reloc(rom, rom_n, reloc_id, &raw, &raw_n, e)) return -1;
    Rd r = {raw, raw_n, 0};
    int slots;
    int rc = -1;
    if (pointer_table_length(&r, &slots)) { pk_fail(e, "bad animation pointer table (%s)", name); goto done; }
    int aux = slots >= SSB_JOINTS;
    int is_e32 = reloc_id == EVENT32_CLIP;
    double ticks = 0.0;
    for (int slot = 0; slot < slots; slot++) {
        uint32_t target;
        if (!token(&r, (int64_t)slot * 4, &target)) {
            if (r.bad) { pk_fail(e, "animation table read out of range"); goto done; }
            continue;
        }
        int nops = 0;
        Rd rr = {raw, raw_n, 0};
        if (is_e32 ? decode_event32(&rr, target, ops, &nops) : decode_figatree(&rr, target, ops, &nops)) continue;
        SegList segs;
        double length = 0.0;
        if (compile_segments(ops, nops, is_e32, &segs, &length)) { seglist_free(&segs); pk_fail(e, "out of memory"); goto done; }
        if (aux && slot == 0) {
            ticks = dm_fmax(ticks, length);
            seglist_free(&segs);
            continue;
        }
        int joint = aux ? slot - 1 : slot;
        if (!(0 <= joint && joint < SSB_JOINTS)) { seglist_free(&segs); continue; }
        ticks = dm_fmax(ticks, length);
        for (int t = 0; t < SSB_TRACKS; t++) {
            if (segs.n[t]) {
                free(c->seg[joint][t]);
                c->seg[joint][t] = segs.s[t];
                c->nseg[joint][t] = segs.n[t];
                segs.s[t] = NULL;
            }
        }
        seglist_free(&segs);
    }
    c->ticks = ticks;
    for (int j = 0; j < SSB_JOINTS; j++)
        c->has_tra[j] = c->nseg[j][4] > 0 || c->nseg[j][5] > 0 || c->nseg[j][6] > 0;
    rc = 0;
done:
    free(raw);
    return rc;
}

/* ------------------------------------------------------------------ public */
int ssb_load(const uint8_t *rom, size_t rom_size, SsbAssets *a, PkErr *e) {
    memset(a, 0, sizeof *a);
    if (rom_size != SSB_ROM_SIZE || memcmp(rom, "\x80\x37\x12\x40", 4) != 0)
        return pk_fail(e, "rom must be the normalized (z64) 16 MiB Smash 64 ROM");
    if (load_model(rom, rom_size, a, e)) { ssb_free(a); return -1; }
    Op *ops = (Op *)malloc(sizeof(Op) * MAX_OPS);
    if (!ops) { ssb_free(a); return pk_fail(e, "out of memory"); }
    for (int i = 0; i < SSB_CLIPS; i++) {
        if (load_clip(rom, rom_size, CLIP_TABLE[i].id, CLIP_TABLE[i].name, &a->clips[i], ops, e)) {
            free(ops);
            ssb_free(a);
            return -1;
        }
    }
    free(ops);
    return 0;
}

void ssb_free(SsbAssets *a) {
    free(a->tris);
    for (int i = 0; i < a->ntex; i++) free(a->tex[i].idx);
    free(a->tex);
    free(a->mats);
    for (int c = 0; c < SSB_CLIPS; c++)
        for (int j = 0; j < SSB_JOINTS; j++)
            for (int t = 0; t < SSB_TRACKS; t++) free(a->clips[c].seg[j][t]);
    memset(a, 0, sizeof *a);
}

const SsbClip *ssb_clip(const SsbAssets *a, const char *name) {
    for (int i = 0; i < SSB_CLIPS; i++)
        if (strcmp(a->clips[i].name, name) == 0) return &a->clips[i];
    return NULL;
}

/* returns 1 and *v when a segment applies at t */
static int eval_segments(const SsbSeg *segs, int n, double t, double *v) {
    const SsbSeg *cur = NULL;
    for (int i = 0; i < n; i++) {
        if (segs[i].start <= t + 1e-9) cur = &segs[i];
        else break;
    }
    if (!cur) return 0;
    if (cur->kind == HOLD || cur->dur <= 0) { *v = cur->target; return 1; }
    double local = t - cur->start;
    if (local >= cur->dur) { *v = cur->target; return 1; }
    if (cur->kind == STEP) { *v = cur->base; return 1; }
    if (cur->kind == LINEAR) { *v = cur->base + (cur->target - cur->base) * (local / cur->dur); return 1; }
    double u = local / cur->dur;
    double u2 = u * u;
    double u3 = u * u * u;
    *v = ((2.0 * u3 - 3.0 * u2 + 1.0) * cur->base + (3.0 * u2 - 2.0 * u3) * cur->target +
          (u3 - 2.0 * u2 + u) * cur->dur * cur->rate0 + (u3 - u2) * cur->dur * cur->rate1);
    return 1;
}

void ssb_bind_pose(const SsbAssets *a, double T[SSB_JOINTS][3], double R[SSB_JOINTS][3], double S[SSB_JOINTS][3]) {
    for (int j = 0; j < SSB_JOINTS; j++)
        for (int k = 0; k < 3; k++) { T[j][k] = a->joints[j].t[k]; R[j][k] = a->joints[j].r[k]; S[j][k] = a->joints[j].s[k]; }
}

void ssb_sample_tick(const SsbAssets *a, const SsbClip *c, double tick, double T[SSB_JOINTS][3],
                     double R[SSB_JOINTS][3], double S[SSB_JOINTS][3]) {
    ssb_bind_pose(a, T, R, S);
    for (int j = 0; j < SSB_JOINTS; j++) {
        for (int t = 0; t < SSB_TRACKS; t++) {
            if (!c->nseg[j][t]) continue;
            double v;
            if (!eval_segments(c->seg[j][t], c->nseg[j][t], tick, &v)) continue;
            if (t < 3) R[j][t] = v;
            else if (t < 7) T[j][t - 4] = v;     /* t == 3 (TraI) never present */
            else S[j][t - 7] = v;
        }
    }
}

static void local_matrix(const double *t, const double *r, const double *s, double *Rm, double *tm) {
    double sx, cx, sy, cy, sz, cz;
    dm_sincos(r[0], &sx, &cx);
    dm_sincos(r[1], &sy, &cy);
    dm_sincos(r[2], &sz, &cz);
    double Rx[9] = {1.0, 0.0, 0.0, 0.0, cx, -sx, 0.0, sx, cx};
    double Ry[9] = {cy, 0.0, sy, 0.0, 1.0, 0.0, -sy, 0.0, cy};
    double Rz[9] = {cz, -sz, 0.0, sz, cz, 0.0, 0.0, 0.0, 1.0};
    double m[9];
    dm_m3_mul(m, Rz, Ry);
    dm_m3_mul(m, m, Rx);
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) Rm[3 * i + j] = m[3 * i + j] * s[j];
    for (int k = 0; k < 3; k++) tm[k] = t[k];
}

void ssb_world_matrices(const SsbAssets *a, double T[SSB_JOINTS][3], double R[SSB_JOINTS][3],
                        double S[SSB_JOINTS][3], SsbWorld out[SSB_JOINTS]) {
    for (int i = 0; i < SSB_JOINTS; i++) {
        double m[9], t[3];
        local_matrix(T[i], R[i], S[i], m, t);
        int p = a->joints[i].parent;
        if (p < 0) {
            memcpy(out[i].R, m, sizeof m);
            memcpy(out[i].t, t, sizeof t);
        } else {
            double nr[9], nt[3];
            dm_m3_mul(nr, out[p].R, m);
            dm_m3_vec(nt, out[p].R, t);
            dm_v_add(nt, nt, out[p].t);
            memcpy(out[i].R, nr, sizeof nr);
            memcpy(out[i].t, nt, sizeof nt);
        }
    }
}

void ssb_xform_point(const SsbWorld *w, const double *p, double *o) {
    double t[3];
    dm_m3_vec(t, w->R, p);
    dm_v_add(o, t, w->t);
}

void ssb_posed_triangles(const SsbAssets *a, const SsbWorld W[SSB_JOINTS], double *P, double *N) {
    for (int k = 0; k < a->ntris; k++) {
        const SsbTri *t = &a->tris[k];
        for (int c = 0; c < 3; c++) {
            const SsbWorld *w = &W[t->src[c]];
            ssb_xform_point(w, t->pos[c], &P[k * 9 + c * 3]);
            double n[3];
            dm_m3_vec(n, w->R, t->nrm[c]);
            double ln = dm_norm3(n);
            double *o = &N[k * 9 + c * 3];
            if (ln > 1e-9) dm_v_div(o, n, dm_fmax(ln, 1e-9));
            else { o[0] = o[1] = o[2] = 0.0; }
        }
    }
}
