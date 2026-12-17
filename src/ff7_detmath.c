#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic ignored "-Wunknown-pragmas"
#endif
#pragma STDC FP_CONTRACT OFF
#include "ff7_detmath.h"

#include <math.h>
#include <string.h>

#include "ff7_pk_util.h"

#define DM_PI_2 (DM_PI / 2.0)
#define DM_PI_4 (DM_PI / 4.0)
#define DM_TWO_OVER_PI (2.0 / DM_PI)
#define DM_P1 1.57079632673412561417e+00
#define DM_P2 6.07710050630396597660e-11
#define DM_P3 2.02226624879595063154e-21

double dm_rint(double x) {
    double r = floor(x);
    double d = x - r;
    if (d < 0.5) return r;
    if (d > 0.5) return r + 1.0;
    return fmod(r, 2.0) == 0.0 ? r : r + 1.0;
}

int64_t dm_rint_i(double x) {
    double r = dm_rint(x);
    if (!(r > -1099511627776.0)) return -1099511627776;
    if (!(r < 1099511627776.0)) return 1099511627776;
    return (int64_t)r;
}

double dm_fmin(double a, double b) { return b < a ? b : a; }
double dm_fmax(double a, double b) { return b > a ? b : a; }

static double sin_q(double r2) {
    double q = 1.0 / 51090942171709440000.0;
    q = q * r2 - 1.0 / 121645100408832000.0;
    q = q * r2 + 1.0 / 355687428096000.0;
    q = q * r2 - 1.0 / 1307674368000.0;
    q = q * r2 + 1.0 / 6227020800.0;
    q = q * r2 - 1.0 / 39916800.0;
    q = q * r2 + 1.0 / 362880.0;
    q = q * r2 - 1.0 / 5040.0;
    q = q * r2 + 1.0 / 120.0;
    q = q * r2 - 1.0 / 6.0;
    return q;
}

static double cos_q(double r2) {
    double q = 1.0 / 2432902008176640000.0;
    q = q * r2 - 1.0 / 6402373705728000.0;
    q = q * r2 + 1.0 / 20922789888000.0;
    q = q * r2 - 1.0 / 87178291200.0;
    q = q * r2 + 1.0 / 479001600.0;
    q = q * r2 - 1.0 / 3628800.0;
    q = q * r2 + 1.0 / 40320.0;
    q = q * r2 - 1.0 / 720.0;
    q = q * r2 + 1.0 / 24.0;
    q = q * r2 - 0.5;
    return q;
}

void dm_sincos(double x, double *so, double *co) {
    double k = dm_rint(x * DM_TWO_OVER_PI);
    if (!(fabs(k) < 4.0e18)) k = 0.0;
    double r = ((x - k * DM_P1) - k * DM_P2) - k * DM_P3;
    double r2 = r * r;
    double s = r + (r * r2) * sin_q(r2);
    double c = 1.0 + r2 * cos_q(r2);
    unsigned quad = (unsigned)((uint64_t)(int64_t)k & 3u);
    if (quad == 0) {
        *so = s; *co = c;
    } else if (quad == 1) {
        *so = c; *co = -s;
    } else if (quad == 2) {
        *so = -s; *co = -c;
    } else {
        *so = -c; *co = s;
    }
}

static double atan_small(double u) {
    static const double d[] = {43.0, 41.0, 39.0, 37.0, 35.0, 33.0, 31.0, 29.0, 27.0, 25.0, 23.0,
                               21.0, 19.0, 17.0, 15.0, 13.0, 11.0, 9.0, 7.0, 5.0, 3.0, 1.0};
    double u2 = u * u;
    double p = 1.0 / 45.0;
    for (size_t i = 0; i < sizeof d / sizeof d[0]; i++) p = 1.0 / d[i] - u2 * p;
    return u * p;
}

static double atan_unit(double t) {
    if (t > 0.41421356237309503) {
        double u = (t - 1.0) / (t + 1.0);
        return DM_PI_4 + atan_small(u);
    }
    return atan_small(t);
}

double dm_atan2(double y, double x) {
    double ax = fabs(x), ay = fabs(y), r;
    if (ax == 0.0 && ay == 0.0) {
        if (x < 0.0 || copysign(1.0, x) < 0.0) return copysign(DM_PI, y);
        return y;
    }
    if (ay > ax) r = DM_PI_2 - atan_unit(ax / ay);
    else r = atan_unit(ay / ax);
    if (x < 0.0) r = DM_PI - r;
    return y < 0.0 ? -r : r;
}

double dm_asin(double x) { return dm_atan2(x, sqrt((1.0 - x) * (1.0 + x))); }

double dm_norm3(const double *v) { return sqrt((v[0] * v[0] + v[1] * v[1]) + v[2] * v[2]); }
double dm_dot3(const double *a, const double *b) { return (a[0] * b[0] + a[1] * b[1]) + a[2] * b[2]; }

void dm_cross3(double *o, const double *a, const double *b) {
    double r0 = a[1] * b[2] - a[2] * b[1];
    double r1 = a[2] * b[0] - a[0] * b[2];
    double r2 = a[0] * b[1] - a[1] * b[0];
    o[0] = r0; o[1] = r1; o[2] = r2;
}

void dm_v_sub(double *o, const double *a, const double *b) {
    double r0 = a[0] - b[0], r1 = a[1] - b[1], r2 = a[2] - b[2];
    o[0] = r0; o[1] = r1; o[2] = r2;
}

void dm_v_add(double *o, const double *a, const double *b) {
    double r0 = a[0] + b[0], r1 = a[1] + b[1], r2 = a[2] + b[2];
    o[0] = r0; o[1] = r1; o[2] = r2;
}

void dm_v_scale(double *o, const double *a, double s) {
    double r0 = a[0] * s, r1 = a[1] * s, r2 = a[2] * s;
    o[0] = r0; o[1] = r1; o[2] = r2;
}

void dm_v_div(double *o, const double *a, double s) {
    double r0 = a[0] / s, r1 = a[1] / s, r2 = a[2] / s;
    o[0] = r0; o[1] = r1; o[2] = r2;
}

void dm_unit3(double *o, const double *v) { dm_v_div(o, v, dm_norm3(v)); }

void dm_m3_mul(double *o, const double *a, const double *b) {
    double t[9];
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++)
            t[3 * i + j] = (a[3 * i] * b[j] + a[3 * i + 1] * b[3 + j]) + a[3 * i + 2] * b[6 + j];
    memcpy(o, t, sizeof t);
}

void dm_m3_tmul(double *o, const double *a, const double *b) {
    double t[9];
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++)
            t[3 * i + j] = (a[i] * b[j] + a[3 + i] * b[3 + j]) + a[6 + i] * b[6 + j];
    memcpy(o, t, sizeof t);
}

void dm_m3_mult(double *o, const double *a, const double *b) {
    double t[9];
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++)
            t[3 * i + j] = (a[3 * i] * b[3 * j] + a[3 * i + 1] * b[3 * j + 1]) + a[3 * i + 2] * b[3 * j + 2];
    memcpy(o, t, sizeof t);
}

void dm_m3_vec(double *o, const double *a, const double *v) {
    double t[3];
    for (int i = 0; i < 3; i++)
        t[i] = (a[3 * i] * v[0] + a[3 * i + 1] * v[1]) + a[3 * i + 2] * v[2];
    memcpy(o, t, sizeof t);
}

void dm_m3_tvec(double *o, const double *a, const double *v) {
    double t[3];
    for (int i = 0; i < 3; i++)
        t[i] = (a[i] * v[0] + a[3 + i] * v[1]) + a[6 + i] * v[2];
    memcpy(o, t, sizeof t);
}

void dm_m3_col(double *o, const double *a, int j) {
    double t[3] = {a[j], a[3 + j], a[6 + j]};
    memcpy(o, t, sizeof t);
}

void dm_m3_ident(double *o) {
    static const double id[9] = {1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0};
    memcpy(o, id, sizeof id);
}
