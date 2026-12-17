#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic ignored "-Wunknown-pragmas"
#endif
#pragma STDC FP_CONTRACT OFF
#include "ff7_pikachu_convert.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "ff7_battle_writer.h"
#include "ff7_detmath.h"
#include "ff7_pk_util.h"
#include "ff7_ssb64.h"

/* ------------------------------------------------------------------ portrait render */
#define PSIZE 48
#define PSS 8
#define BANK_COLORS 64
#define TIM_BYTES 2848
static const int HEAD_JOINTS[3] = {7, 9, 10};

static int64_t floor_i(double x) {
    double f = floor(x);
    if (!(f > -1.0e15)) return -1000000000000000LL;
    if (!(f < 1.0e15)) return 1000000000000000LL;
    return (int64_t)f;
}

static int64_t mod_pos(int64_t a, int64_t m) { int64_t r = a % m; return r < 0 ? r + m : r; }

static int tile_index(double x, int size, int cm, int window) {
    int64_t i = floor_i(x);
    if ((cm & 2) && window > 0) {
        if (i < 0) i = 0;
        if (i > window - 1) i = window - 1;
    }
    if (cm & 1) {
        int64_t m = mod_pos(i, 2 * (int64_t)size);
        return (int)(m >= size ? 2 * (int64_t)size - 1 - m : m);
    }
    return (int)mod_pos(i, size);
}

static int head_window(const SsbAssets *a, const SsbWorld *W, double center[3], double *size) {
    double lo[3] = {0}, hi[3] = {0};
    int have = 0;
    for (int hj = 0; hj < 3; hj++) {
        const SsbJoint *j = &a->joints[HEAD_JOINTS[hj]];
        for (int ti = j->tri0; ti < j->tri1; ti++) {
            const SsbTri *t = &a->tris[ti];
            for (int c = 0; c < 3; c++) {
                double p[3];
                ssb_xform_point(&W[t->src[c]], t->pos[c], p);
                if (!have) {
                    memcpy(lo, p, sizeof lo);
                    memcpy(hi, p, sizeof hi);
                    have = 1;
                } else {
                    for (int k = 0; k < 3; k++) {
                        lo[k] = dm_fmin(lo[k], p[k]);
                        hi[k] = dm_fmax(hi[k], p[k]);
                    }
                }
            }
        }
    }
    if (!have) return -1;
    double h = hi[1] - lo[1];
    double bottom = lo[1] - 0.42 * h;
    double sz = (hi[1] - bottom) * 1.06;
    center[0] = (lo[0] + hi[0]) / 2.0;
    center[1] = (bottom + sz / 2.0) - 0.01 * sz;
    center[2] = (lo[2] + hi[2]) / 2.0;
    *size = sz;
    return 0;
}

/* rgba[PSIZE*PSIZE][4] */
static int render_portrait(const SsbAssets *a, uint8_t *rgba, PkErr *e) {
    double T[SSB_JOINTS][3], R[SSB_JOINTS][3], S[SSB_JOINTS][3];
    SsbWorld W[SSB_JOINTS];
    ssb_bind_pose(a, T, R, S);
    ssb_world_matrices(a, T, R, S, W);
    double center[3], size;
    if (head_window(a, W, center, &size)) return pk_fail(e, "no head geometry");
    double ortho_half = size / 2.0;
    double sy_, cy_, sp_, cp_;
    dm_sincos(32.0 * DM_DEG_TO_RAD, &sy_, &cy_);
    dm_sincos(6.0 * DM_DEG_TO_RAD, &sp_, &cp_);
    double d[3] = {sy_ * cp_, sp_, cy_ * cp_}, eye[3], zc[3], xc[3], yc[3], tmp[3], rot[9];
    for (int k = 0; k < 3; k++) eye[k] = center[k] + d[k] * 1000.0;
    dm_v_sub(tmp, eye, center);
    dm_unit3(zc, tmp);
    {
        double up[3] = {0.0, 1.0, 0.0};
        dm_cross3(tmp, up, zc);
        dm_unit3(xc, tmp);
    }
    dm_cross3(yc, zc, xc);
    memcpy(rot, xc, sizeof xc);
    memcpy(rot + 3, yc, sizeof yc);
    memcpy(rot + 6, zc, sizeof zc);
    static const double LIGHT_SRC[3] = {-0.45, 0.55, 0.70};
    double LIGHT[3];
    dm_unit3(LIGHT, LIGHT_SRC);

    const int n = PSIZE * PSS;
    double *P = (double *)malloc(sizeof(double) * 9 * (size_t)(a->ntris ? a->ntris : 1));
    double *N = (double *)malloc(sizeof(double) * 9 * (size_t)(a->ntris ? a->ntris : 1));
    double *zbuf = (double *)malloc(sizeof(double) * (size_t)n * (size_t)n);
    double *img = (double *)malloc(sizeof(double) * 3 * (size_t)n * (size_t)n);
    uint8_t *has = (uint8_t *)calloc((size_t)n * (size_t)n, 1);
    int rc = -1;
    if (!P || !N || !zbuf || !img || !has) { pk_fail(e, "out of memory"); goto done; }
    ssb_posed_triangles(a, W, P, N);
    for (size_t i = 0; i < (size_t)n * (size_t)n; i++) zbuf[i] = HUGE_VAL;
    for (int k = 0; k < a->ntris; k++) {
        const SsbTri *tri = &a->tris[k];
        double cn[3][3], depth[3], X[3], Y[3];
        for (int c = 0; c < 3; c++) {
            double q[3], pe[3];
            dm_v_sub(pe, &P[k * 9 + c * 3], eye);
            dm_m3_vec(q, rot, pe);
            dm_m3_vec(cn[c], rot, &N[k * 9 + c * 3]);
            depth[c] = -q[2] + 1e3;
            double sx = q[0] / ortho_half;
            double sy = q[1] / ortho_half;
            X[c] = (sx * 0.5 + 0.5) * (double)n;
            Y[c] = (0.5 - sy * 0.5) * (double)n;
        }
        if (depth[0] <= 1e-6 || depth[1] <= 1e-6 || depth[2] <= 1e-6) continue;
        double x0d = dm_fmax(0.0, floor(dm_fmin(dm_fmin(X[0], X[1]), X[2])));
        double x1d = dm_fmin((double)(n - 1), ceil(dm_fmax(dm_fmax(X[0], X[1]), X[2])));
        double y0d = dm_fmax(0.0, floor(dm_fmin(dm_fmin(Y[0], Y[1]), Y[2])));
        double y1d = dm_fmin((double)(n - 1), ceil(dm_fmax(dm_fmax(Y[0], Y[1]), Y[2])));
        if (x1d < x0d || y1d < y0d) continue;
        int x0 = (int)x0d, x1 = (int)x1d, y0 = (int)y0d, y1 = (int)y1d;
        double area = (X[1] - X[0]) * (Y[2] - Y[0]) - (X[2] - X[0]) * (Y[1] - Y[0]);
        if (fabs(area) < 1e-9) continue;
        const SsbMaterial *m = &a->mats[tri->mat];
        const SsbTexture *tex = m->texture >= 0 ? &a->tex[m->texture] : NULL;
        for (int iy = y0; iy <= y1; iy++) {
            double py = (double)iy + 0.5;
            for (int ix = x0; ix <= x1; ix++) {
                double px = (double)ix + 0.5;
                double w0 = ((X[1] - px) * (Y[2] - py) - (X[2] - px) * (Y[1] - py)) / area;
                double w1 = ((X[2] - px) * (Y[0] - py) - (X[0] - px) * (Y[2] - py)) / area;
                double w2 = (1.0 - w0) - w1;
                double eps = -1e-7;
                if (!(w0 >= eps && w1 >= eps && w2 >= eps)) continue;
                double z = (w0 * depth[0] + w1 * depth[1]) + w2 * depth[2];
                size_t pi = (size_t)iy * (size_t)n + (size_t)ix;
                if (!(z < zbuf[pi])) continue;
                double base[3];
                if (tex) {
                    double u = (w0 * tri->uv[0][0] + w1 * tri->uv[1][0]) + w2 * tri->uv[2][0];
                    double v = (w0 * tri->uv[0][1] + w1 * tri->uv[1][1]) + w2 * tri->uv[2][1];
                    int ti = tile_index(u * (double)tex->w, tex->w, m->sampler[0], m->sampler[2]);
                    int tj = tile_index(v * (double)tex->h, tex->h, m->sampler[1], m->sampler[3]);
                    int ci = tex->idx[tj * tex->w + ti];
                    const uint8_t *texel = tex->pal[ci];
                    if (texel[3] < 128) continue;
                    base[0] = texel[0]; base[1] = texel[1]; base[2] = texel[2];
                } else {
                    base[0] = m->color[0]; base[1] = m->color[1]; base[2] = m->color[2];
                }
                double nn[3];
                for (int c = 0; c < 3; c++) nn[c] = (w0 * cn[0][c] + w1 * cn[1][c]) + w2 * cn[2][c];
                double ln = dm_norm3(nn);
                if (ln > 1e-9) dm_v_div(nn, nn, dm_fmax(ln, 1e-9));
                else { nn[0] = nn[1] = nn[2] = 0.0; }
                if (nn[2] < 0) { nn[0] = -nn[0]; nn[1] = -nn[1]; nn[2] = -nn[2]; }
                double shade = 0.50 + 0.68 * dm_fmax(0.0, dm_dot3(nn, LIGHT));
                shade = dm_fmin(dm_fmax(shade, 0.0), 1.15);
                for (int c = 0; c < 3; c++) img[pi * 3 + (size_t)c] = dm_fmin(dm_fmax(base[c] * shade, 0.0), 255.0);
                has[pi] = 1;
                zbuf[pi] = z;
            }
        }
    }
    for (int oy = 0; oy < PSIZE; oy++)
        for (int ox = 0; ox < PSIZE; ox++) {
            double sr = 0.0, sg = 0.0, sb = 0.0, sa = 0.0;
            for (int j = 0; j < PSS; j++)
                for (int i = 0; i < PSS; i++) {
                    size_t pi = (size_t)(oy * PSS + j) * (size_t)n + (size_t)(ox * PSS + i);
                    if (!has[pi]) continue;
                    sr += img[pi * 3]; sg += img[pi * 3 + 1]; sb += img[pi * 3 + 2];
                    sa += 1.0;
                }
            double cnt = (double)(PSS * PSS);
            double alpha = sa / cnt;
            double rgb[3] = {0.0, 0.0, 0.0};
            if (alpha > 1e-6) { rgb[0] = sr / cnt / alpha; rgb[1] = sg / cnt / alpha; rgb[2] = sb / cnt / alpha; }
            double vals[4] = {rgb[0], rgb[1], rgb[2], alpha * 255.0};
            for (int c = 0; c < 4; c++) {
                int64_t v = dm_rint_i(vals[c]);
                if (v < 0) v = 0;
                if (v > 255) v = 255;
                rgba[(oy * PSIZE + ox) * 4 + c] = (uint8_t)v;
            }
        }
    rc = 0;
done:
    free(P); free(N); free(zbuf); free(img); free(has);
    return rc;
}

/* ------------------------------------------------------------------ quantiser (integer only) */
typedef struct Pix { int c[3]; } Pix;

typedef struct SortCtx { const Pix *pix; int axis; } SortCtx;

static int key_less(const SortCtx *s, int a, int b) {
    const Pix *pa = &s->pix[a], *pb = &s->pix[b];
    if (pa->c[s->axis] != pb->c[s->axis]) return pa->c[s->axis] < pb->c[s->axis];
    for (int k = 0; k < 3; k++)
        if (pa->c[k] != pb->c[k]) return pa->c[k] < pb->c[k];
    return a < b;
}

static void merge_sort(int *v, int *tmp, int n, const SortCtx *s) {
    for (int w = 1; w < n; w *= 2) {
        for (int lo = 0; lo < n; lo += 2 * w) {
            int mid = lo + w < n ? lo + w : n, hi = lo + 2 * w < n ? lo + 2 * w : n;
            int i = lo, j = mid, k = lo;
            while (i < mid && j < hi) tmp[k++] = key_less(s, v[j], v[i]) ? v[j++] : v[i++];
            while (i < mid) tmp[k++] = v[i++];
            while (j < hi) tmp[k++] = v[j++];
        }
        memcpy(v, tmp, sizeof(int) * (size_t)n);
    }
}

static void box_stats(const Pix *pix, const int *order, int lo, int hi, int64_t *score, int rng[3]) {
    int64_t n = hi - lo, sums[3] = {0, 0, 0}, sq[3] = {0, 0, 0};
    int mn[3] = {255, 255, 255}, mx[3] = {0, 0, 0};
    for (int p = lo; p < hi; p++) {
        const Pix *q = &pix[order[p]];
        for (int c = 0; c < 3; c++) {
            int v = q->c[c];
            sums[c] += v;
            sq[c] += (int64_t)v * v;
            if (v < mn[c]) mn[c] = v;
            if (v > mx[c]) mx[c] = v;
        }
    }
    int64_t sc = 0;
    for (int c = 0; c < 3; c++) sc += n * sq[c] - sums[c] * sums[c];
    *score = sc;
    for (int c = 0; c < 3; c++) rng[c] = mx[c] - mn[c];
}

static int64_t floor_div(int64_t a, int64_t b) {
    int64_t q = a / b;
    if ((a % b) < 0) q--;
    return q;
}

/* returns palette size */
static int median_cut(const Pix *pix, int npix, int colors, int pal[][3]) {
    int *order = (int *)malloc(sizeof(int) * 2 * (size_t)npix);
    if (!order) return -1;
    int *tmp = order + npix;
    for (int i = 0; i < npix; i++) order[i] = i;
    int blo[BANK_COLORS], bhi[BANK_COLORS], nbox = 1;
    blo[0] = 0; bhi[0] = npix;
    while (nbox < colors) {
        int64_t best = -1;
        int bi = -1;
        for (int b = 0; b < nbox; b++) {
            if (bhi[b] - blo[b] < 2) continue;
            int64_t score;
            int rng[3];
            box_stats(pix, order, blo[b], bhi[b], &score, rng);
            if (rng[0] == 0 && rng[1] == 0 && rng[2] == 0) continue;
            if (score > best) { best = score; bi = b; }
        }
        if (bi < 0) break;
        int lo = blo[bi], hi = bhi[bi];
        int64_t score;
        int rng[3];
        box_stats(pix, order, lo, hi, &score, rng);
        int axis = 0;
        for (int c = 1; c < 3; c++) if (rng[c] > rng[axis]) axis = c;
        SortCtx sc = {pix, axis};
        merge_sort(order + lo, tmp + lo, hi - lo, &sc);
        int mid = (lo + hi) / 2, cut = -1, cut_d = 1 << 30;
        for (int p = lo + 1; p < hi; p++) {
            if (pix[order[p - 1]].c[axis] != pix[order[p]].c[axis]) {
                int dd = p > mid ? p - mid : mid - p;
                if (dd < cut_d) { cut = p; cut_d = dd; }
            }
        }
        bhi[bi] = cut;
        blo[nbox] = cut;
        bhi[nbox] = hi;
        nbox++;
    }
    for (int b = 0; b < nbox; b++) {
        int64_t n = bhi[b] - blo[b], s[3] = {0, 0, 0};
        for (int p = blo[b]; p < bhi[b]; p++)
            for (int c = 0; c < 3; c++) s[c] += pix[order[p]].c[c];
        for (int c = 0; c < 3; c++) pal[b][c] = (int)((s[c] + n / 2) / n);
    }
    free(order);
    return nbox;
}

/* indices[PSIZE*PSIZE], palette[BANK_COLORS][3]; returns palette size or -1 */
static int quantize(const uint8_t *rgba, uint8_t *indices, int palette[][3]) {
    const int N = PSIZE * PSIZE;
    Pix *pix = (Pix *)malloc(sizeof(Pix) * (size_t)N);
    int (*err)[3] = (int (*)[3])calloc((size_t)N, sizeof(int[3]));
    uint8_t *data = (uint8_t *)malloc((size_t)N);
    int rc = -1;
    int pal[BANK_COLORS][3];
    if (!pix || !err || !data) goto done;
    for (int i = 0; i < N; i++) {
        int al = rgba[i * 4 + 3];
        for (int c = 0; c < 3; c++) pix[i].c[c] = (rgba[i * 4 + c] * al + 255 * (255 - al) + 127) / 255;
    }
    int np = median_cut(pix, N, BANK_COLORS - 1, pal);
    if (np < 0) goto done;
    for (int y = 0; y < PSIZE; y++)
        for (int x = 0; x < PSIZE; x++) {
            int p = y * PSIZE + x;
            int v[3];
            for (int c = 0; c < 3; c++) {
                int64_t t = floor_div((int64_t)pix[p].c[c] * 16 + err[p][c] + 8, 16);
                v[c] = (int)(t < 0 ? 0 : (t > 255 ? 255 : t));
            }
            int bi = 0;
            int64_t bd = -1;
            for (int i = 0; i < np; i++) {
                int64_t dd = 0;
                for (int c = 0; c < 3; c++) dd += (int64_t)(v[c] - pal[i][c]) * (v[c] - pal[i][c]);
                if (bd < 0 || dd < bd) { bi = i; bd = dd; }
            }
            data[p] = (uint8_t)bi;
            int e3[3];
            for (int c = 0; c < 3; c++) e3[c] = v[c] - pal[bi][c];
            static const int DX[4] = {1, -1, 0, 1}, DY[4] = {0, 1, 1, 1}, WG[4] = {7, 3, 5, 1};
            for (int k = 0; k < 4; k++) {
                int xx = x + DX[k], yy = y + DY[k];
                if (0 <= xx && xx < PSIZE && yy < PSIZE)
                    for (int c = 0; c < 3; c++) err[yy * PSIZE + xx][c] += e3[c] * WG[k];
            }
        }
    {
        int used[BANK_COLORS], remap[BANK_COLORS], nu = 0;
        memset(used, 0, sizeof used);
        for (int i = 0; i < N; i++) used[data[i]] = 1;
        for (int i = 0; i < np; i++) {
            if (used[i]) {
                remap[i] = nu;
                for (int c = 0; c < 3; c++) palette[nu][c] = pal[i][c];
                nu++;
            }
        }
        for (int i = 0; i < N; i++) indices[i] = (uint8_t)remap[data[i]];
        int has_white = 0;
        for (int i = 0; i < nu; i++) {
            int mn = palette[i][0];
            if (palette[i][1] < mn) mn = palette[i][1];
            if (palette[i][2] < mn) mn = palette[i][2];
            if (mn >= 247) { palette[i][0] = palette[i][1] = palette[i][2] = 255; }
            if (palette[i][0] == 255 && palette[i][1] == 255 && palette[i][2] == 255) has_white = 1;
        }
        if (!has_white) {
            if (nu >= BANK_COLORS) goto done;
            palette[nu][0] = palette[nu][1] = palette[nu][2] = 255;
            nu++;
        }
        rc = nu;
    }
done:
    free(pix); free(err); free(data);
    return rc;
}

static unsigned rgb555(int r, int g, int b) {
    unsigned v = (unsigned)((r * 31 + 127) / 255) | ((unsigned)((g * 31 + 127) / 255) << 5) |
                 ((unsigned)((b * 31 + 127) / 255) << 10);
    return v ? v : 0x0421u;
}

static int build_tim(const uint8_t *indices, int palette[][3], int npal, PkBytes *tim, PkErr *e) {
    static const uint8_t HEADER[20] = {0x10, 0, 0, 0, 9, 0, 0, 0, 0x0c, 2, 0, 0, 0, 0, 0xe0, 1, 0, 1, 1, 0};
    for (int i = 0; i < PSIZE * PSIZE; i++)
        if (indices[i] >= npal) return pk_fail(e, "indices/palette do not fit the 64-colour bank");
    int rc = 0;
    rc |= pk_bytes_put(tim, HEADER, 20);
    for (int i = 0; i < 256; i++) rc |= pk_bytes_put_u16(tim, i < npal ? rgb555(palette[i][0], palette[i][1], palette[i][2]) : 0u);
    rc |= pk_bytes_put_u32(tim, 0x90c);
    rc |= pk_bytes_put_u16(tim, 0); rc |= pk_bytes_put_u16(tim, 0);
    rc |= pk_bytes_put_u16(tim, 24); rc |= pk_bytes_put_u16(tim, 48);
    rc |= pk_bytes_put(tim, indices, PSIZE * PSIZE);
    if (rc || tim->n != TIM_BYTES) return pk_fail(e, "portrait TIM build failed");
    return 0;
}

/* ------------------------------------------------------------------ top level */
static int fp_probe(void) {
    /* A fused multiply-add would give -2^-60 here; correctly separated IEEE ops give 0. */
    volatile double va = 1.0 + 9.3132257461547852e-10, vb = 1.0 - 9.3132257461547852e-10, vc = -1.0;
    double a = va, b = vb, c = vc;
    double r = a * b + c;
    return r == 0.0 ? 0 : -1;
}

void ff7_pikachu_outputs_free(FF7PikachuOutputs *out) {
    if (!out) return;
    free(out->battle_m2);
    free(out->portrait_m2);
    memset(out, 0, sizeof *out);
}

int ff7_pikachu_convert(const uint8_t *rom, size_t rom_size, const uint8_t *sefiros, size_t sefiros_size,
                        FF7PikachuOutputs *out, char *err, size_t err_size) {
    PkErr e = {err, err_size};
    if (err && err_size) err[0] = 0;
    if (!out) return pk_fail(&e, "null output");
    memset(out, 0, sizeof *out);
    if (!rom || !sefiros) return pk_fail(&e, "null input");
    if (fp_probe()) return pk_fail(&e, "floating-point contraction detected: build with -ffp-contract=off");
    SsbAssets a;
    PkBytes lzs = {0}, m2 = {0}, tim = {0}, pm2 = {0};
    int rc = -1;
    memset(&a, 0, sizeof a);
    if (ssb_load(rom, rom_size, &a, &e)) goto done;
    if (ff7_battle_emit(&a, sefiros, sefiros_size, &lzs, &e)) goto done;
    if (ff7_mode2_pack(lzs.p, lzs.n, &m2, &e)) goto done;
    {
        uint8_t rgba[PSIZE * PSIZE * 4], indices[PSIZE * PSIZE];
        int palette[BANK_COLORS][3];
        if (render_portrait(&a, rgba, &e)) goto done;
        int npal = quantize(rgba, indices, palette);
        if (npal < 0) { pk_fail(&e, "portrait quantise failed"); goto done; }
        if (build_tim(indices, palette, npal, &tim, &e)) goto done;
        if (ff7_mode2_pack(tim.p, tim.n, &pm2, &e)) goto done;
    }
    out->battle_m2 = m2.p; out->battle_m2_size = m2.n;
    out->portrait_m2 = pm2.p; out->portrait_m2_size = pm2.n;
    m2.p = pm2.p = NULL;
    rc = 0;
done:
    ssb_free(&a);
    pk_bytes_free(&lzs); pk_bytes_free(&m2); pk_bytes_free(&tim); pk_bytes_free(&pm2);
    return rc;
}
