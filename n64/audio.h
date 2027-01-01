#ifndef AUDIO_H
#define AUDIO_H
#include <stdint.h>
#define AUDIO_RATE 32768
#define AUDIO_MAX 1008                      /* samples that audio_buffer() has room for */
#define AUDIO_FRAME 549                     /* what a frame of the game gives, about */
#define AUDIO_AHEAD 3                       /* so many frames of sound are there when the next frame begins on time */
void audio_init(void);
int16_t *audio_buffer(void);
void audio_play(uint32_t frames, int wait, uint32_t took, int picture);
int audio_missing(uint32_t spare);          /* more than 0: the sound may run out in the next frame, if that gets a picture */
int audio_waiting(void);                    /* samples still to be played */
void audio_start(void);
void audio_soften(unsigned int frames);          /* the ones that audio_play() gets next: less of what is above 4 kHz */
void audio_turbo(uint32_t frames, int quiet);
extern int audio_trim;
typedef struct { uint32_t addr, len, taken; } audio_state;              /* fastmem.S knows the order */
extern volatile audio_state audio_irq;
extern uint32_t audio_underruns;
#endif
