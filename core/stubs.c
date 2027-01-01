/* Parts of gpSP the N64 port leaves out: cheats, and everything that plugs into the link port.
 * An empty link port still has to answer in time, or games that look for a cable would wait forever. */
#include "common.h"
#include "state.h"

int serial_mode = SERIAL_MODE_DISABLED;
u32 cheat_master_hook = 0xffffffff;
u32 skip_next_frame = 0;
int dynarec_enable = 1;
int sprite_limit = 1;
boot_mode selected_boot_mode = boot_game;
u32 netplay_num_clients = 0, netplay_client_id = 0;

u32 idle_loop_target_pc = 0xFFFFFFFF;
u32 translation_gate_target_pc[MAX_TRANSLATION_GATES];
u32 translation_gate_targets = 0;

void process_cheats(void) {}

static u32 serial_irq_cycles;

/* 0 normal, 1 multiplayer, 2 anything else */
static u32 link_mode(u16 siocnt, u16 rcnt)
{
  if (rcnt & 0x8000) return 2;
  if (!(siocnt & 0x2000)) return 0;
  return siocnt & 0x1000 ? 2 : 1;
}

cpu_alert_type write_rcnt(u16 value)
{
  write_ioreg(REG_RCNT, value);
  return CPU_ALERT_NONE;
}

cpu_alert_type write_siocnt(u16 value)
{
  static const u16 multi_cycles[4] = { 31457, 7864, 5242, 2621 };
  u16 newval = (value & 0x7F8B) | (read_ioreg(REG_SIOCNT) & 0x0004);

  if (link_mode(newval, read_ioreg(REG_RCNT)) == 1)
  {
    newval = (newval & 0xFF83) | 0x8;           /* parent, nobody else there */
    if ((newval & 0x80) && !serial_irq_cycles)
      serial_irq_cycles = multi_cycles[newval & 3];
  }
  write_ioreg(REG_SIOCNT, newval);
  return CPU_ALERT_NONE;
}

u32 serial_next_event(void)
{
  return serial_irq_cycles ? serial_irq_cycles : ~0U;
}

bool update_serial(unsigned cycles)
{
  if (!serial_irq_cycles)
    return false;
  if (serial_irq_cycles > cycles)
  {
    serial_irq_cycles -= cycles;
    return false;
  }
  serial_irq_cycles = 0;
  write_ioreg(REG_SIOMULTI0, read_ioreg(REG_SIOMLT_SEND));
  write_ioreg(REG_SIOMULTI1, 0xFFFF);
  write_ioreg(REG_SIOMULTI2, 0xFFFF);
  write_ioreg(REG_SIOMULTI3, 0xFFFF);
  write_ioreg(REG_SIOCNT, read_ioreg(REG_SIOCNT) & ~0x80);
  return (read_ioreg(REG_SIOCNT) & 0x4000) != 0;
}

/* Buttons for the coming frame, as BUTTON_* bits. */
void update_input(u32 buttons)
{
  static u32 old_key;
  u32 cnt = read_ioreg(REG_P1CNT);

  if ((buttons | old_key) != old_key && (cnt & 0x4000))
  {
    u32 hit = cnt & buttons & 0x3FF;
    if (cnt & 0x8000 ? hit == (cnt & 0x3FF) : hit != 0)
    {
      flag_interrupt(IRQ_KEYPAD);
      check_and_raise_interrupts();
    }
  }
  old_key = buttons;
  write_ioreg(REG_P1, (~buttons) & 0x3FF);
}

const state_part state_serial[] = { STATE("serial", serial_irq_cycles), STATE_END };
