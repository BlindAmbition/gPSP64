#ifndef PANEL_H
#define PANEL_H
#include "../n64/sys.h"
/* panel.c: the settings, in the list of games and while a game stands still */
#include "../core/platform.h"
enum { PANEL_GO_ON, PANEL_LIST, PANEL_RESTART };
typedef struct {
    u32 settings;
    int turbo, list, settings_at;                       /* list: is there one to go back to? */
    const u16 *picture;                                 /* the game's last one. NULL: the one on the screen */
    const gba_rom_info *game;
} panel_call;
int  settings_menu(panel_call *c, int in_game);         /* PANEL_... */
void settings_text(u8 *sector, u32 settings);           /* 512 bytes for the card */
u32  settings_read(const u8 *text, u32 bytes);
#endif
