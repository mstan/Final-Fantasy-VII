#ifndef FF7_PK_UTIL_H
#define FF7_PK_UTIL_H
/* Shared plumbing for the deterministic Pikachu converter (error text, growable
 * byte buffers).  Pure C99; malloc/free only; no globals.
 *
 * DETERMINISM CONTRACT (all ff7_pikachu_* / ff7_ssb64 / ff7_battle_writer /
 * ff7_detmath sources): floating point is IEEE-754 binary64 with only + - * /
 * and sqrt (plus the exact floor/ceil/fabs/copysign/fmod).  Build with
 * -ffp-contract=off and WITHOUT -ffast-math / -Ofast / -funsafe-math /
 * -mfma-contraction.  FLT_EVAL_METHOD must be 0 (SSE2/NEON; not x87).  Each
 * source also carries #pragma STDC FP_CONTRACT OFF and ff7_pikachu_convert()
 * runs a runtime probe that fails if the compiler fused a multiply-add. */
#include <float.h>
#include <stddef.h>
#include <stdint.h>

#if defined(FLT_EVAL_METHOD) && FLT_EVAL_METHOD != 0
#error "ff7 pikachu converter requires FLT_EVAL_METHOD == 0 (use SSE2 / ARM64 doubles, not x87)"
#endif

typedef struct PkErr {
    char *msg;
    size_t cap;
} PkErr;

/* Records a message (if e/msg usable) and returns -1. */
int pk_fail(PkErr *e, const char *fmt, ...);

typedef struct PkBytes {
    uint8_t *p;
    size_t n, cap;
} PkBytes;

int pk_bytes_reserve(PkBytes *b, size_t extra);
int pk_bytes_put(PkBytes *b, const void *src, size_t n);
int pk_bytes_put_u8(PkBytes *b, unsigned v);
int pk_bytes_put_u16(PkBytes *b, unsigned v);           /* little endian */
int pk_bytes_put_u32(PkBytes *b, uint32_t v);           /* little endian */
int pk_bytes_put_zero(PkBytes *b, size_t n);
void pk_bytes_free(PkBytes *b);

#endif
