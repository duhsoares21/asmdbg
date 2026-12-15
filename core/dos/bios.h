/*
 * dos/bios.h — the BIOS services of the machine: video (INT 10h), keyboard (INT 16h and the
 * IRQ1 handler, INT 9), time (INT 1Ah and the IRQ0 handler, INT 8) and the system services
 * of INT 15h that DOS programs use.
 *
 * Video covers the text modes 00h-03h and 07h (one page) and mode 13h; in mode 13h text is
 * drawn with the 8x8 ROM font, as the VGA BIOS does. The interrupt handlers return false
 * when execution must stop (see machine->halt).
 */
#pragma once

#include "dos/machine.h"

/* Sets a text mode in the BIOS data area, clearing the screen unless `clear` is false. */
void dos_bios_set_text_mode(DosMachine *machine, uint8_t mode, bool clear);

/* Writes a character as INT 10h/0Eh does: BEL, BS, LF and CR act, the rest is drawn, and
   the screen scrolls at the last row. `attribute` -1 keeps the cell's attribute. */
void dos_bios_tty(DosMachine *machine, uint8_t c, int attribute);

bool dos_bios_is_text_mode(const DosMachine *machine);

[[nodiscard]] bool dos_bios_int10(DosMachine *machine);
[[nodiscard]] bool dos_bios_int15(DosMachine *machine);
[[nodiscard]] bool dos_bios_int16(DosMachine *machine);
[[nodiscard]] bool dos_bios_int1a(DosMachine *machine);

/* INT 8 (IRQ0): counts a tick at 0040:006C; the machine then chains to INT 1Ch. */
void dos_bios_timer_tick(DosMachine *machine);

/* INT 9 (IRQ1): reads port 60h and keeps the shift-state flags at 0040:0017 up to date. */
void dos_bios_keyboard_irq(DosMachine *machine);
