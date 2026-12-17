#ifndef FF7_DETMATH_H
#define FF7_DETMATH_H
/* Deterministic math for the Pikachu converter: 1:1 mirror of tools/ff7_detmath.py.
 * Only IEEE binary64 + - * / sqrt and the exact floor/ceil/fabs/copysign/fmod are
 * used, in a fixed evaluation order; no libm transcendentals.  See
 * ff7_pk_util.h for the required compiler flags.
 *
 * Error bounds vs libm (|x| <= 1000 rad / full atan2 domain): sincos < 4e-16,
 * atan2 < 1e-15, asin < 1e-15 absolute.  Bit-exactness is guaranteed only
 * against the Python reference, which uses the same algorithm. */
#include <stdint.h>

#define DM_PI 3.141592653589793
#define DM_TWO_PI (2.0 * DM_PI)
#define DM_ANG (DM_TWO_PI / 4096.0)
#define DM_DEG_TO_RAD (DM_PI / 180.0)

double dm_rint(double x);                 /* half-even, via floor; returns an integral double */
int64_t dm_rint_i(double x);              /* same, clamped to +-2^40 (out-of-range => caller range check fails) */
double dm_fmin(double a, double b);       /* b < a ? b : a   (Python min(a, b)) */
double dm_fmax(double a, double b);       /* b > a ? b : a   (Python max(a, b)) */
void dm_sincos(double x, double *s, double *c);
double dm_atan2(double y, double x);
double dm_asin(double x);

/* 3-vectors (double[3]) and 3x3 row-major matrices (double[9]); outputs may alias inputs. */
double dm_norm3(const double *v);
double dm_dot3(const double *a, const double *b);
void dm_cross3(double *o, const double *a, const double *b);
void dm_v_sub(double *o, const double *a, const double *b);
void dm_v_add(double *o, const double *a, const double *b);
void dm_v_scale(double *o, const double *a, double s);
void dm_v_div(double *o, const double *a, double s);
void dm_unit3(double *o, const double *v);
void dm_m3_mul(double *o, const double *a, const double *b);    /* a @ b   */
void dm_m3_tmul(double *o, const double *a, const double *b);   /* a^T @ b */
void dm_m3_mult(double *o, const double *a, const double *b);   /* a @ b^T */
void dm_m3_vec(double *o, const double *a, const double *v);    /* a @ v   */
void dm_m3_tvec(double *o, const double *a, const double *v);   /* a^T @ v */
void dm_m3_col(double *o, const double *a, int j);
void dm_m3_ident(double *o);

#endif
