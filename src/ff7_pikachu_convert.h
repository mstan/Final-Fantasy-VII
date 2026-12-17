#ifndef FF7_PIKACHU_CONVERT_H
#define FF7_PIKACHU_CONVERT_H
/* Pikachu media preparer: Smash 64 (US v1.0) ROM + FF7 ENEMY6/SEFIROS.LZS -> the two
 * Mode-2 sector files the Pikachu mod pins by size and SHA-256.
 *
 * Pure functions on byte buffers: no file I/O, no globals, malloc/free only, C99.
 * Bit-exact and deterministic on every platform/compiler/optimisation level as long
 * as the translation units are built with -ffp-contract=off and without
 * -ffast-math (and FLT_EVAL_METHOD == 0, i.e. SSE2/ARM64, not x87).  The
 * Python reference is tools/ff7_ref_convert.py (tests/test_ff7_pikachu_parity.py).
 *
 * Sources: ff7_pikachu_convert.c (this API + portrait), ff7_ssb64.c (ROM loader),
 * ff7_battle_writer.c (battle model/motions/LZS/Mode-2), ff7_detmath.c, ff7_pk_util.c.
 */
#include <stddef.h>
#include <stdint.h>

typedef struct FF7PikachuOutputs {
    uint8_t *battle_m2;
    size_t battle_m2_size;
    uint8_t *portrait_m2;
    size_t portrait_m2_size;
} FF7PikachuOutputs;

/* rom: normalized big-endian z64 bytes of the verified US v1.0 ROM (16 MiB);
 * sefiros: raw ENEMY6/SEFIROS.LZS file bytes from the FF7 disc.
 * Returns 0 on success (out filled, free with ff7_pikachu_outputs_free), nonzero on
 * failure (out zeroed, message copied into err when err/err_size are usable). */
int ff7_pikachu_convert(const uint8_t *rom, size_t rom_size, const uint8_t *sefiros, size_t sefiros_size,
                        FF7PikachuOutputs *out, char *err, size_t err_size);
void ff7_pikachu_outputs_free(FF7PikachuOutputs *out);

#endif
