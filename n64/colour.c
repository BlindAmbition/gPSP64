/* How the GBA's colours look on the screen. Its games were drawn for a small screen without a light, that was darker in the middle tones and mixed the
 * three colours a little; on a TV the same numbers are bright and loud. So each colour is changed when a game sets it: that is
 * 512 of them, not 38400 dots, and costs the RDP nothing. White and black stay what they are, or fades and see-through
 * things would not fit any more.
 *   new = mixture of curve(red), curve(green), curve(blue)       with a mixture for each of the three, in 256ths
 * worked out before, for each value of each part, with all three results in one word (5 bits and 5 for the fraction). */
#include "sys.h"
#include "../core/platform.h"

u32 colour_parts[3][32];
extern u16 palette_ram[512], palette_ram_converted[512];
void colours_again(void);                               /* core/gba_memory.c */

static const u16 curves[2][32] = {                     /* (value / 31) to the power of 1.35 and of 1.6 */
    { 0, 10, 25, 42, 63, 84, 108, 133, 159, 187, 215, 245, 275, 307, 339, 372, 406, 441, 476, 512, 549, 586, 624, 663, 702, 742, 782, 823, 865, 907, 949, 992 },
    { 0, 4, 12, 24, 37, 54, 72, 92, 114, 137, 162, 189, 217, 247, 278, 311, 344, 379, 416, 453, 492, 532, 573, 615, 659, 703, 749, 795, 843, 892, 941, 992 },
};
static const u8 mixtures[2][3][3] = {                   /* how much red, green, blue there is in the new red, green, blue */
    { { 230, 26, 0 }, { 13, 225, 18 }, { 13, 23, 220 } },
    { { 207, 49, 0 }, { 26, 189, 41 }, { 31, 31, 194 } },
};

void colours_set(int which)                             /* SET_COLOURS() */
{
    static const u8 at[3] = { 22, 12, 2 };
    for (int part = 0; part < 3; part++) for (int v = 0; v < 32; v++) {
        u32 all = part ? 0 : 16u << 22 | 16u << 12 | 16u << 2;      /* half a step */
        for (int to = 0; to < 3; to++)
            all += (which == 2 ? (part == to ? (u32)v * 32 : 0) : (curves[which][v] * mixtures[which][to][part] + 128) >> 8) << at[to];
        colour_parts[part][v] = all;
    }
    colours_again();
}
