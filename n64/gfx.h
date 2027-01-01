#ifndef GFX_H
#define GFX_H
#ifdef __cplusplus
extern "C" {
#endif
void gfx_init(void);
void gfx_frame(unsigned short *fb);         /* the next lines belong to this picture. The last one may not be finished yet: */
int gfx_screen(int look, int lines);        /* SET_SCREEN(), between two frames. 1: from now on each picture goes on to another one with this many lines */
unsigned short *gfx_result(void);           /* which is this one, for the picture that gfx_frame() has begun; or that one itself */
unsigned short *gfx_plain(void);            /* that one, always */
int gfx_finished(void);                     /* is it? */
extern char gfx_trouble[3][32];             /* not empty: the RDP or the RSP has stopped, the CPU draws everything */
void gfx_lines(unsigned int y0, unsigned int y1);   /* several lines, all with the current registers */
int gfx_rows(unsigned int y0, unsigned int y1, const unsigned int *row, unsigned int words);     /* or with the next row of a table for each one */
void gfx_flush(void);                       /* everything recorded so far goes to the RDP */
void gfx_wait(void);                        /* until the RDP is done */
extern int gfx_drawn;                       /* set when it was, with everything up to then */
/* For the detailed speed display, summed up over pictures: CPU ticks spent waiting for the RDP at the end of a frame and before
 * that; and in units of the RDP's clock counter how long the RSP ran, and how long the RDP was drawing and loading textures. */
extern struct gfx_times { unsigned int pictures, wait_end, wait_early, rsp, rdp, tmem, busy; } gfx_times;
unsigned int rdp_clock_hz(void);
extern unsigned int gfx_list[];
unsigned int gfx_lend(void);                /* gfx_list and gfx_behind for something else, between two frames */
void gfx_given_back(void);
void gfx_release(void);                     /* video memory is about to change: finish everything recorded */
int gfx_unseen(unsigned int from, unsigned int bytes);          /* not needed for this part of it: nothing recorded shows it */
extern unsigned short *gfx_check;           /* tests: gpSP's renderer draws the whole frame here as well */
extern int gfx_skip;                        /* set: this frame is not drawn at all */
extern int gfx_enabled;                     /* 0: gpSP's own renderer draws everything */
extern int gfx_rsp;                         /* before gfx_init(): 0 = the CPU prepares the RDP's commands, not the RSP */
extern unsigned int gfx_soft_lines, gfx_rdp_lines, gfx_list_bytes, gfx_why;
void software_scanline(void);               /* gpSP's renderer, core/video.cc */
void advance_affine(void);
#ifdef __cplusplus
}
#endif
#endif
