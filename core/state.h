/* Save states: what a game and its GBA consist of between two frames, as a list of pieces. menu/panel.c writes them to the SD card. */
#ifndef STATE_H
#define STATE_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* A piece of state. Its name and size go along, so a later version can tell whether it still knows it. */
typedef struct { char name[8]; void *at; uint32_t bytes; } state_part;
#define STATE(name, what) { name, (void *)&(what), sizeof(what) }
#define STATE_END { "", 0, 0 }

/* The small ones, in the file that has them */
extern const state_part state_events[], state_memory[], state_sound[], state_serial[], state_video[], state_cpu[];
/* The big ones, each a multiple of 512 bytes long and at a multiple of 16: these go to the card and come from it as they are */
extern const state_part state_big[];
#define STATE_SMALL_MOST 0x4000             /* room for the small ones together, with names and sizes */

uint32_t state_pack(uint8_t *to);                       /* the small ones; how many bytes */
int  state_fits(const uint8_t *from, uint32_t bytes);   /* are they all there, as this version has them? Changes nothing */
void state_unpack(const uint8_t *from, uint32_t bytes);
void state_loaded(void);                                /* all of them are back: what is made from them has to be made again */
#ifdef __cplusplus
}
#endif
#endif
