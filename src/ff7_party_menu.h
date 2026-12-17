#ifndef FF7_PARTY_MENU_H
#define FF7_PARTY_MENU_H
#include <stdint.h>
/* Called by the default-off party-gameplay activation, on the emulation thread.
 * Enhancement memory holds the alias operand, expanded exchange list and PHS
 * portrait backup. No original alias table, inventory or native record changes.
 * Returning zero means allocation failed; the bridge must not publish extras.
 */
int ff7_party_menu_init(void);
/* Prepare a registered member's portrait in the native atlas. Returns its
 * atlas index, or -1 when no supported cell/asset is available. Original
 * portrait copy/draw code remains responsible for its destination slot. */
int ff7_party_menu_prepare_portrait(uint8_t guest);
/* Portrait cell id for the stock menu cell register: 0..8 native cells, or the
 * virtual cell 16+index of an extra whose portrait is drawn from its own
 * retained texture bank (no VRAM borrowing). */
/* regs = CPU GPRs at the JAL into stock sprite routine 8001D180 (a0/a1 x,y;
 * a2/a3 w,h). For a bank cell, emits two bank-sampling GT3 triangles in the
 * stock OT position and zeroes a2/a3 (stock sprite becomes empty); draws
 * nothing (counted) when banks are unsupported. Returns 0 for stock cells. */
int ff7_party_menu_draw_portrait(int cell, uint32_t* regs);
/* Stock 80025ED4 copies an atlas cell to party slot portrait VRAM. For an extra
 * with its own portrait, upload it there directly and return -1 (stock copy
 * must be skipped); returns a native cell (>=0) when the extra presents as a
 * native, or -2 when no portrait is available (skip, slot unchanged). */
int ff7_party_menu_slot_portrait(uint8_t guest, unsigned party_slot);
/* Original result initialization reads a TIM directly into its stock 4352-byte
 * stack buffer. Return an owned LBA/rounded-size pair for that actor slot after
 * asset validation; no GPU writes or guest character identity substitution. */
uint32_t ff7_party_menu_portrait_extent(uint8_t guest,unsigned slot);
/* Guest address of the FF7-encoded (char-0x20, 0xFF-terminated) weapon name an
 * extra's profile gives its equipped weapon, written into menu enhancement
 * memory; 0 for natives, unknown guests and profiles with weapon_name NULL. */
uint32_t ff7_party_menu_weapon_name(uint8_t guest);
void ff7_party_menu_restore(void);
#endif
