#ifndef FF7_BATTLE_WRITER_H
#define FF7_BATTLE_WRITER_H
/* Smash Pikachu -> FF7 PSX player battle model (LZS) + Mode-2 sector packing.
 * Pure functions on byte buffers; 1:1 mirror of tools/ff7_ref_battle.py.
 * Method and format facts: tools/ff7_battle_model.py (docstring).
 * Determinism contract: see ff7_pk_util.h. */
#include <stddef.h>
#include <stdint.h>

#include "ff7_pk_util.h"
#include "ff7_ssb64.h"

/* Builds the Pikachu model from `a`, using the raw ENEMY6/SEFIROS.LZS bytes as the
 * template (settings, motion slot layout, weapon count, retail winding).  On
 * success *lzs holds the LZS-compressed model (caller frees with pk_bytes_free). */
int ff7_battle_emit(const SsbAssets *a, const uint8_t *sefiros, size_t sefiros_size, PkBytes *lzs, PkErr *err);

/* Battle loader CLUT contract (measured): each party slot gets 3 CLUT rows (VRAM y 480+3*slot..),
 * so a 4th row never lands; retail party TIMs ship 1-3 rows (BARRETT/CID/EARITH/KETCY use 3).
 * Entry 0 of every row is 0x0000 in every retail TIM and the loader zeroes it: index 0 is
 * always transparent. */
#define FF7_BATTLE_CLUT_ROWS 3

/* Fits CI4 textures (atlas order; 16 RGB555 palette words + nidx[i] indices each) into that
 * contract. Only used indices are kept, equal colours share an entry, textures share a row while
 * its 15 opaque entries suffice; if more than 3 rows would be needed every texture's colour budget
 * shrinks (nearest-pair merges, first minimum in list order) until they fit. Outputs the rows
 * (entry 0 = 0), each texture's row, and its old->new index map (new indices 1..15; unused 0).
 * Mirrors ff7_ref_battle.pack_palettes. */
int ff7_battle_pack_palettes(int ntex, const uint16_t (*words)[16], const uint8_t *const *idx, const int *nidx,
                             uint16_t rows[FF7_BATTLE_CLUT_ROWS][16], int *nrows, int *row_of,
                             uint8_t (*maps)[16], PkErr *err);

/* Packs data as 2336-byte Mode-2 Form-1 sectors (see tools/ff7_mode2_pack.py). */
int ff7_mode2_pack(const uint8_t *data, size_t n, PkBytes *out, PkErr *err);

#endif
