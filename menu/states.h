#ifndef STATES_H
#define STATES_H
/* Save states, for the settings over a game that stands still (panel.c). Three slots for each game. */
#include "../core/platform.h"
#define SLOTS 3
void states_begin(const gba_rom_info *game);            /* does nothing yet */
int  states_look(void);                                 /* which ones are there? 0: it did not work, it has said why. The first time it opens the card */
int  states_newest(void);                               /* 0 to 2; where one goes that is saved now, if there is none */
int  states_there(int slot);
const char *states_text(int slot);                      /* "Slot 1: 31 Dec 23:58" */
int  states_save(int slot);                             /* 1: done. They say what went wrong */
int  states_load(int slot);                             /* 1: done; -1: the game is broken and has to start again */
void states_end(void);                                  /* the card belongs to nobody again */
#endif
