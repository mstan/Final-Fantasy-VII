#ifndef FF7_SWIRL_H
#define FF7_SWIRL_H
/* Native-wide battle swirl, part of the "ff7.widescreen" plugin (ff7_swirl.c). */
#define FF7_WIDESCREEN_PLUGIN "ff7.widescreen"
int ff7_swirl_active(void);          /* from the swirl's start to the first battle picture */
void ff7_swirl_reset(void);          /* session start or a loaded state */
void ff7_swirl_configure(int edge_stretch); /* plugin activation */
/* A sprite of this frame that the wide view repeats at its layer's period. */
void ff7_swirl_note_repeat(unsigned packet, int period);
#endif
