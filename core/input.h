/* From gpSP. Changed for gPSP64 by BlindAmbition, December 2026 and January 2027: see docs/how-it-works.md */
#ifndef INPUT_H
#define INPUT_H

/* GBA key register bits (1 = pressed here, the register is active low) */
typedef enum
{
  BUTTON_L      = 0x200,
  BUTTON_R      = 0x100,
  BUTTON_DOWN   = 0x80,
  BUTTON_UP     = 0x40,
  BUTTON_LEFT   = 0x20,
  BUTTON_RIGHT  = 0x10,
  BUTTON_START  = 0x08,
  BUTTON_SELECT = 0x04,
  BUTTON_B      = 0x02,
  BUTTON_A      = 0x01,
  BUTTON_NONE   = 0x00
} input_buttons_type;

void update_input(u32 buttons);

#endif
