#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic ignored "-Wunknown-pragmas"
#endif
#pragma STDC FP_CONTRACT OFF
#include "ff7_pk_util.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int pk_fail(PkErr *e, const char *fmt, ...) {
    if (e && e->msg && e->cap) {
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(e->msg, e->cap, fmt, ap);
        va_end(ap);
    }
    return -1;
}

int pk_bytes_reserve(PkBytes *b, size_t extra) {
    if (extra > (size_t)0x7fffffff - b->n) return -1;
    if (b->n + extra <= b->cap) return 0;
    size_t cap = b->cap ? b->cap : 256;
    while (cap < b->n + extra) cap *= 2;
    uint8_t *p = (uint8_t *)realloc(b->p, cap);
    if (!p) return -1;
    b->p = p;
    b->cap = cap;
    return 0;
}

int pk_bytes_put(PkBytes *b, const void *src, size_t n) {
    if (pk_bytes_reserve(b, n)) return -1;
    if (n) memcpy(b->p + b->n, src, n);
    b->n += n;
    return 0;
}

int pk_bytes_put_u8(PkBytes *b, unsigned v) {
    uint8_t c = (uint8_t)(v & 255u);
    return pk_bytes_put(b, &c, 1);
}

int pk_bytes_put_u16(PkBytes *b, unsigned v) {
    uint8_t c[2] = {(uint8_t)(v & 255u), (uint8_t)((v >> 8) & 255u)};
    return pk_bytes_put(b, c, 2);
}

int pk_bytes_put_u32(PkBytes *b, uint32_t v) {
    uint8_t c[4] = {(uint8_t)(v & 255u), (uint8_t)((v >> 8) & 255u), (uint8_t)((v >> 16) & 255u),
                    (uint8_t)((v >> 24) & 255u)};
    return pk_bytes_put(b, c, 4);
}

int pk_bytes_put_zero(PkBytes *b, size_t n) {
    if (pk_bytes_reserve(b, n)) return -1;
    if (n) memset(b->p + b->n, 0, n);
    b->n += n;
    return 0;
}

void pk_bytes_free(PkBytes *b) {
    free(b->p);
    b->p = NULL;
    b->n = b->cap = 0;
}
