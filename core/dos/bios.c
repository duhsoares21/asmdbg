/*
 * dos/bios.c — INT 10h, 15h, 16h, 1Ah and the IRQ0/IRQ1 handlers.
 *
 * Register values follow the BIOS conventions: a function number in AH, arguments in the
 * other registers, results written back to them. Memory the program can see is written
 * through dos_machine_poke (undoable, visible to watchpoints) and read through the CPU's
 * accessors where the program could watch it.
 */
#include "dos/bios.h"

#include <string.h>

#include "base/clock.h"
#include "dos/alu.h"

/* ------------------------------------------------------------------ registers */

static uint8_t ah(const DosMachine *machine) {
    return dos_cpu_reg8(&machine->cpu, 4);
}

static uint8_t al(const DosMachine *machine) {
    return dos_cpu_reg8(&machine->cpu, 0);
}

static uint16_t reg(const DosMachine *machine, DosRegister r) {
    return dos_cpu_reg16(&machine->cpu, r);
}

static void set_reg(DosMachine *machine, DosRegister r, uint16_t value) {
    dos_cpu_set_reg16(&machine->cpu, r, value);
}

/* AL CL DL BL AH CH DH BH, by encoding index. */
enum { AL = 0, CL = 1, DL = 2, BL = 3, AH = 4, CH = 5, DH = 6, BH = 7 };

static void set_carry(DosMachine *machine, bool carry) {
    if (carry) {
        machine->cpu.flags |= DOS_FLAG_CF;
    } else {
        machine->cpu.flags &= (uint16_t)~DOS_FLAG_CF;
    }
}

static void set_zero(DosMachine *machine, bool zero) {
    if (zero) {
        machine->cpu.flags |= DOS_FLAG_ZF;
    } else {
        machine->cpu.flags &= (uint16_t)~DOS_FLAG_ZF;
    }
}

/* ------------------------------------------------------------------ video state */

bool dos_bios_is_text_mode(const DosMachine *machine) {
    uint8_t mode = dos_machine_video_mode(machine);
    return mode <= 3 || mode == 7;
}

static void set_cursor(DosMachine *machine, int row, int column) {
    dos_machine_set_bda(machine, 0x50, (uint8_t)column);
    dos_machine_set_bda(machine, 0x51, (uint8_t)row);
}

static uint32_t text_cell(const DosMachine *machine, int row, int column) {
    return ((uint32_t)DOS_TEXT_SEGMENT << 4)
           + (uint32_t)(row * dos_machine_columns(machine) + column) * 2;
}

void dos_bios_set_text_mode(DosMachine *machine, uint8_t mode, bool clear) {
    int columns = mode <= 1 ? 40 : 80;
    dos_machine_set_bda(machine, 0x49, mode);
    dos_machine_set_bda16(machine, 0x4A, (uint16_t)columns);
    dos_machine_set_bda(machine, 0x84, 24);
    dos_machine_set_bda16(machine, 0x4C, (uint16_t)(columns * 25 * 2));
    dos_machine_set_bda(machine, 0x62, 0);
    dos_machine_set_bda16(machine, 0x63, 0x3D4);
    dos_machine_set_bda16(machine, 0x60, 0x0607);
    if (clear) {
        /* All 32 KiB of text memory: blanks in light grey on black. */
        uint8_t blank_screen[0x8000];
        for (size_t i = 0; i < sizeof blank_screen; i += 2) {
            blank_screen[i] = 0x20;
            blank_screen[i + 1] = 0x07;
        }
        dos_machine_poke_block(machine, (uint32_t)DOS_TEXT_SEGMENT << 4, blank_screen,
                               sizeof blank_screen);
    }
    set_cursor(machine, 0, 0);
}

static void set_mode13(DosMachine *machine, bool clear) {
    dos_machine_set_bda(machine, 0x49, 0x13);
    dos_machine_set_bda16(machine, 0x4A, 40);
    dos_machine_set_bda(machine, 0x84, 24);
    if (clear) {
        dos_machine_fill(machine, (uint32_t)DOS_VGA_SEGMENT << 4, 0, 0x10000);
    }
    dos_machine_note_palette(machine);
    dos_devices_default_palette(&machine->palette);
    set_cursor(machine, 0, 0);
}

/* ------------------------------------------------------------------ drawing */

/* An 8x8 ROM character in mode 13h: foreground `color`, background 0, as the VGA BIOS. */
static void draw_graphics_char(DosMachine *machine, int row, int column, uint8_t c,
                               uint8_t color) {
    if (!machine->has_font8x8 || row >= 25 || column >= 40) {
        return;
    }
    uint32_t base = ((uint32_t)DOS_VGA_SEGMENT << 4) + (uint32_t)(row * 8 * 320 + column * 8);
    for (int y = 0; y < 8; y++) {
        uint8_t bits = machine->font8x8[c * 8 + y];
        uint8_t pixels[8];
        for (int x = 0; x < 8; x++) {
            pixels[x] = bits & (0x80 >> x) ? color : 0;
        }
        dos_machine_poke_block(machine, base + (uint32_t)y * 320, pixels, 8);
    }
}

/* Clamps a scroll window to the screen and the line count to its height. False if the
   window is empty. */
static bool clamp_window(int max_row, int max_column, int top, int left, int *bottom,
                         int *right, int *lines) {
    *bottom = *bottom < max_row ? *bottom : max_row;
    *right = *right < max_column ? *right : max_column;
    if (top > *bottom || left > *right) {
        return false;
    }
    int height = *bottom - top + 1;
    if (*lines == 0 || *lines > height) {
        *lines = height;
    }
    return true;
}

/* Scrolls a window of mode 13h by character rows (8 pixel lines each). */
static void scroll_graphics(DosMachine *machine, int lines, uint8_t color, int top, int left,
                            int bottom, int right, bool up) {
    if (!clamp_window(24, 39, top, left, &bottom, &right, &lines)) {
        return;
    }
    uint32_t base = (uint32_t)DOS_VGA_SEGMENT << 4;
    int x0 = left * 8;
    size_t width = (size_t)(right - left + 1) * 8;
    int first_y = top * 8;
    int end_y = (bottom + 1) * 8;
    for (int i = 0; i < end_y - first_y; i++) {
        int y = up ? first_y + i : end_y - 1 - i;
        int source = up ? y + lines * 8 : y - lines * 8;
        uint32_t destination = base + (uint32_t)(y * 320 + x0);
        uint8_t pixels[320];
        if (source >= first_y && source < end_y) {
            memcpy(pixels, machine->memory + base + source * 320 + x0, width);
        } else {
            memset(pixels, color, width);
        }
        dos_machine_poke_block(machine, destination, pixels, width);
    }
}

/* INT 10h/06h-07h: scrolls a window up or down, filling the new lines with `attribute`. */
static void scroll(DosMachine *machine, int lines, uint8_t attribute, int top, int left,
                   int bottom, int right, bool up) {
    if (dos_machine_video_mode(machine) == 0x13) {
        scroll_graphics(machine, lines, attribute, top, left, bottom, right, up);
        return;
    }
    if (!dos_bios_is_text_mode(machine)) {
        return;
    }
    int max_row = dos_machine_rows(machine) - 1;
    int max_column = dos_machine_columns(machine) - 1;
    if (!clamp_window(max_row, max_column, top, left, &bottom, &right, &lines)) {
        return;
    }
    size_t width = (size_t)(right - left + 1) * 2;
    for (int i = 0; i <= bottom - top; i++) {
        int row = up ? top + i : bottom - i;
        int source = up ? row + lines : row - lines;
        uint8_t cells[512];
        if (source >= top && source <= bottom) {
            memcpy(cells, machine->memory + text_cell(machine, source, left), width);
        } else {
            for (size_t k = 0; k < width; k += 2) {
                cells[k] = 0x20;
                cells[k + 1] = attribute;
            }
        }
        dos_machine_poke_block(machine, text_cell(machine, row, left), cells, width);
    }
}

void dos_bios_tty(DosMachine *machine, uint8_t c, int attribute) {
    dos_machine_emit(machine, c);
    int row;
    int column;
    dos_machine_cursor(machine, &row, &column);
    int columns = dos_machine_columns(machine);
    int rows = dos_machine_rows(machine);
    bool text = dos_bios_is_text_mode(machine);

    switch (c) {
    case 0x07:
        return;
    case 0x08:
        column = column > 0 ? column - 1 : 0;
        break;
    case 0x0A:
        row += 1;
        break;
    case 0x0D:
        column = 0;
        break;
    default:
        if (text) {
            uint32_t cell = text_cell(machine, row, column);
            dos_machine_poke(machine, cell, c);
            if (attribute >= 0) {
                dos_machine_poke(machine, cell + 1, (uint8_t)attribute);
            }
        } else if (dos_machine_video_mode(machine) == 0x13) {
            draw_graphics_char(machine, row, column, c, attribute >= 0 ? (uint8_t)attribute : 0x07);
        }
        column += 1;
        if (column >= columns) {
            column = 0;
            row += 1;
        }
        break;
    }
    if (row >= rows) {
        scroll(machine, 1, text ? 0x07 : 0, 0, 0, rows - 1, columns - 1, true);
        row = rows - 1;
    }
    set_cursor(machine, row, column);
}

/* ------------------------------------------------------------------ INT 10h */

/* AH=10h: the palette registers of the VGA DAC. */
static void video_palette(DosMachine *machine) {
    DosCpu *cpu = &machine->cpu;
    uint8_t bl = dos_cpu_reg8(cpu, BL);
    switch (al(machine)) {
    case 0x10:
        dos_machine_note_palette(machine);
        machine->palette.colors[bl][0] = dos_cpu_reg8(cpu, DH) & 0x3F;
        machine->palette.colors[bl][1] = dos_cpu_reg8(cpu, CH) & 0x3F;
        machine->palette.colors[bl][2] = dos_cpu_reg8(cpu, CL) & 0x3F;
        break;
    case 0x12: {
        /* CX entries from BX, three bytes each at ES:DX. */
        dos_machine_note_palette(machine);
        uint32_t table = reg(machine, DOS_DX);
        for (uint32_t k = 0; k < reg(machine, DOS_CX); k++) {
            uint8_t index = (uint8_t)(reg(machine, DOS_BX) + k);
            for (uint32_t j = 0; j < 3; j++) {
                uint8_t component = dos_cpu_read8(cpu, cpu->segments[DOS_ES], table + 3 * k + j);
                machine->palette.colors[index][j] = component & 0x3F;
            }
        }
        break;
    }
    case 0x15: {
        const uint8_t *color = machine->palette.colors[bl];
        set_reg(machine, DOS_DX, (uint16_t)(color[0] << 8 | dos_cpu_reg8(cpu, DL)));
        set_reg(machine, DOS_CX, (uint16_t)(color[1] << 8 | color[2]));
        break;
    }
    default:
        break;
    }
}

/* AH=11h AL=30h: where the ROM fonts are. BH: 0/1 = the INT 1Fh/43h vectors, 2/6 = 8x16,
   3/4 = 8x8 (characters 00h-7Fh / 80h-FFh). */
static void video_font_pointer(DosMachine *machine) {
    DosCpu *cpu = &machine->cpu;
    /* Both vectors are read whichever font is asked for, as the BIOS table lookup does. */
    uint16_t int1f_segment = dos_cpu_read16(cpu, 0, 0x1F * 4 + 2);
    uint16_t int1f_offset = dos_cpu_read16(cpu, 0, 0x1F * 4);
    uint16_t int43_segment = dos_cpu_read16(cpu, 0, 0x43 * 4 + 2);
    uint16_t int43_offset = dos_cpu_read16(cpu, 0, 0x43 * 4);

    uint16_t segment = 0;
    uint16_t offset = 0;
    switch (dos_cpu_reg8(cpu, BH)) {
    case 0:
        segment = int1f_segment;
        offset = int1f_offset;
        break;
    case 1:
        segment = int43_segment;
        offset = int43_offset;
        break;
    case 2:
    case 6:
        segment = DOS_ROM_FONT_SEGMENT;
        break;
    case 3:
        segment = DOS_ROM_FONT_SEGMENT;
        offset = 0x1000;
        break;
    case 4:
        segment = DOS_ROM_FONT_SEGMENT;
        offset = 0x1400;
        break;
    default:
        break;
    }
    cpu->segments[DOS_ES] = segment;
    set_reg(machine, DOS_BP, offset);
    set_reg(machine, DOS_CX, dos_bios_is_text_mode(machine) ? 16 : 8);
    dos_cpu_set_reg8(cpu, DL, (uint8_t)(dos_machine_rows(machine) - 1));
}

/* AH=13h: writes CX characters from ES:BP at row DH, column DL; AL bit 1 = the string holds
   (character, attribute) pairs, bit 0 = leave the cursor after the string. */
static void video_write_string(DosMachine *machine) {
    DosCpu *cpu = &machine->cpu;
    int saved_row;
    int saved_column;
    dos_machine_cursor(machine, &saved_row, &saved_column);
    set_cursor(machine, dos_cpu_reg8(cpu, DH), dos_cpu_reg8(cpu, DL));
    uint32_t offset = reg(machine, DOS_BP);
    uint8_t mode = al(machine);
    for (uint32_t k = 0; k < reg(machine, DOS_CX); k++) {
        uint8_t c = dos_cpu_read8(cpu, cpu->segments[DOS_ES], offset++);
        uint8_t attribute = dos_cpu_reg8(cpu, BL);
        if (mode & 2) {
            attribute = dos_cpu_read8(cpu, cpu->segments[DOS_ES], offset++);
        }
        dos_bios_tty(machine, c, attribute);
    }
    if (!(mode & 1)) {
        set_cursor(machine, saved_row, saved_column);
    }
}

/* AH=09h/0Ah: CX copies of AL at the cursor, without moving it; 09h also sets the
   attribute (in mode 13h, the colour) to BL. */
static void video_write_repeated(DosMachine *machine, bool with_attribute) {
    DosCpu *cpu = &machine->cpu;
    int row;
    int column;
    dos_machine_cursor(machine, &row, &column);
    uint8_t c = al(machine);
    uint8_t bl = dos_cpu_reg8(cpu, BL);
    uint32_t count = reg(machine, DOS_CX);
    if (dos_machine_video_mode(machine) == 0x13) {
        for (uint32_t k = 0; k < count && column + (int)k < dos_machine_columns(machine); k++) {
            draw_graphics_char(machine, row, column + (int)k, c, bl);
        }
        return;
    }
    if (!dos_bios_is_text_mode(machine)) {
        return;
    }
    uint32_t cell = text_cell(machine, row, column);
    uint32_t end = ((uint32_t)DOS_TEXT_SEGMENT << 4)
                   + (uint32_t)(dos_machine_columns(machine) * dos_machine_rows(machine) * 2);
    for (uint32_t k = 0; k < count && cell < end; k++, cell += 2) {
        dos_machine_poke(machine, cell, c);
        if (with_attribute) {
            dos_machine_poke(machine, cell + 1, bl);
        }
    }
}

/* The address of the mode 13h pixel at (CX, DX); false outside the screen or in another
   mode. */
static bool pixel_address(const DosMachine *machine, uint32_t *linear) {
    uint16_t x = reg(machine, DOS_CX);
    uint16_t y = reg(machine, DOS_DX);
    if (dos_machine_video_mode(machine) != 0x13 || x >= 320 || y >= 200) {
        return false;
    }
    *linear = ((uint32_t)DOS_VGA_SEGMENT << 4) + (uint32_t)y * 320 + x;
    return true;
}

bool dos_bios_int10(DosMachine *machine) {
    DosCpu *cpu = &machine->cpu;
    bool text = dos_bios_is_text_mode(machine);
    uint8_t function = ah(machine);
    int row;
    int column;
    uint32_t linear;
    switch (function) {
    case 0x00: {
        uint8_t mode = al(machine) & 0x7F;
        bool clear = !(al(machine) & 0x80);
        if (mode <= 3 || mode == 7) {
            dos_bios_set_text_mode(machine, mode, clear);
        } else if (mode == 0x13) {
            set_mode13(machine, clear);
        } else {
            dos_machine_halt_fault(machine, "unsupported", true,
                                   "INT 10h: modo de video %02Xh nao suportado pelo emulador "
                                   "(so texto 00h-03h e 13h)", mode);
            return false;
        }
        break;
    }
    case 0x01:
        dos_machine_set_bda16(machine, 0x60, reg(machine, DOS_CX));
        break;
    case 0x02:
        set_cursor(machine, dos_cpu_reg8(cpu, DH), dos_cpu_reg8(cpu, DL));
        break;
    case 0x03:
        dos_machine_cursor(machine, &row, &column);
        set_reg(machine, DOS_DX, (uint16_t)(row << 8 | column));
        set_reg(machine, DOS_CX, dos_cpu_read16(cpu, 0x40, 0x60));
        break;
    case 0x05:
        break;                      /* only page 0 */
    case 0x06:
    case 0x07:
        scroll(machine, al(machine), dos_cpu_reg8(cpu, BH), dos_cpu_reg8(cpu, CH),
               dos_cpu_reg8(cpu, CL), dos_cpu_reg8(cpu, DH), dos_cpu_reg8(cpu, DL),
               function == 0x06);
        break;
    case 0x08:
        if (text) {
            dos_machine_cursor(machine, &row, &column);
            uint32_t cell = text_cell(machine, row, column);
            set_reg(machine, DOS_AX, (uint16_t)(machine->memory[cell + 1] << 8
                                                | machine->memory[cell]));
        }
        break;
    case 0x09:
    case 0x0A:
        video_write_repeated(machine, function == 0x09);
        break;
    case 0x0C:
        if (pixel_address(machine, &linear)) {
            dos_machine_poke(machine, linear, al(machine));
        }
        break;
    case 0x0D:
        if (pixel_address(machine, &linear)) {
            dos_cpu_set_reg8(cpu, AL, machine->memory[linear]);
        }
        break;
    case 0x0E:
        dos_bios_tty(machine, al(machine), text ? -1 : dos_cpu_reg8(cpu, BL));
        break;
    case 0x0F:
        set_reg(machine, DOS_AX,
                (uint16_t)(dos_machine_columns(machine) << 8 | dos_machine_video_mode(machine)));
        dos_cpu_set_reg8(cpu, BH, 0);
        break;
    case 0x10:
        video_palette(machine);
        break;
    case 0x11:
        if (al(machine) == 0x30) {
            video_font_pointer(machine);
        }
        break;
    case 0x12:
        if (dos_cpu_reg8(cpu, BL) == 0x10) {    /* EGA/VGA information */
            set_reg(machine, DOS_BX, 0x0003);
            set_reg(machine, DOS_CX, 0x0009);
        }
        break;
    case 0x13:
        video_write_string(machine);
        break;
    case 0x1A:
        if (al(machine) == 0x00) {              /* display combination: VGA colour */
            dos_cpu_set_reg8(cpu, AL, 0x1A);
            set_reg(machine, DOS_BX, 0x0008);
        }
        break;
    default:
        dos_machine_halt_fault(machine, "unsupported", true,
                               "INT 10h funcao %02Xh nao suportada pelo emulador", function);
        return false;
    }
    return true;
}

/* ------------------------------------------------------------------ INT 15h, 16h, 1Ah */

bool dos_bios_int15(DosMachine *machine) {
    switch (ah(machine)) {
    case 0x86: {                    /* wait CX:DX microseconds */
        uint64_t microseconds = (uint64_t)reg(machine, DOS_CX) << 16 | reg(machine, DOS_DX);
        dos_machine_wait(machine, microseconds);
        set_carry(machine, false);
        break;
    }
    case 0x88:                      /* extended memory: none */
        set_reg(machine, DOS_AX, 0);
        set_carry(machine, false);
        break;
    default:                        /* "function not supported", as AT BIOSes answer */
        dos_cpu_set_reg8(&machine->cpu, AH, 0x86);
        set_carry(machine, true);
        break;
    }
    return true;
}

bool dos_bios_int16(DosMachine *machine) {
    uint8_t function = ah(machine);
    DosKey key;
    switch (function) {
    case 0x00:
    case 0x10:
        if (!dos_machine_take_key(machine, true, &key)) {
            return false;
        }
        set_reg(machine, DOS_AX, (uint16_t)(key.scan << 8 | key.ascii));
        break;
    case 0x01:
    case 0x11:
        if (dos_machine_peek_key(machine, &key)) {
            set_reg(machine, DOS_AX, (uint16_t)(key.scan << 8 | key.ascii));
            set_zero(machine, false);
        } else {
            set_zero(machine, true);
        }
        break;
    case 0x02:
    case 0x12:
        dos_cpu_set_reg8(&machine->cpu, AL, dos_machine_bda(machine, 0x17));
        if (function == 0x12) {
            dos_cpu_set_reg8(&machine->cpu, AH, 0);
        }
        break;
    case 0x05:                      /* put CX (scan, ascii) in the buffer */
        dos_machine_feed_key(machine, dos_cpu_reg8(&machine->cpu, CL),
                             dos_cpu_reg8(&machine->cpu, CH));
        dos_cpu_set_reg8(&machine->cpu, AL, 0);
        break;
    default:
        dos_machine_halt_fault(machine, "unsupported", true,
                               "INT 16h funcao %02Xh nao suportada pelo emulador", function);
        return false;
    }
    return true;
}

static uint8_t bcd(int value) {
    return (uint8_t)((value / 10) << 4 | value % 10);
}

bool dos_bios_int1a(DosMachine *machine) {
    DosCpu *cpu = &machine->cpu;
    uint8_t function = ah(machine);
    ClockTime now = clock_local_time();
    switch (function) {
    case 0x00:                      /* tick count; AL = the midnight flag, which reading clears */
        set_reg(machine, DOS_CX, dos_cpu_read16(cpu, 0x40, 0x6E));
        set_reg(machine, DOS_DX, dos_cpu_read16(cpu, 0x40, 0x6C));
        dos_cpu_set_reg8(cpu, AL, dos_machine_bda(machine, 0x70));
        dos_machine_set_bda(machine, 0x70, 0);
        break;
    case 0x02:                      /* real-time clock, in BCD */
        set_reg(machine, DOS_CX, (uint16_t)(bcd(now.hour) << 8 | bcd(now.minute)));
        set_reg(machine, DOS_DX, (uint16_t)(bcd(now.second) << 8));
        set_carry(machine, false);
        break;
    case 0x04:                      /* date, in BCD */
        set_reg(machine, DOS_CX, (uint16_t)(bcd(now.year / 100) << 8 | bcd(now.year % 100)));
        set_reg(machine, DOS_DX, (uint16_t)(bcd(now.month) << 8 | bcd(now.day)));
        set_carry(machine, false);
        break;
    default:
        dos_machine_halt_fault(machine, "unsupported", true,
                               "INT 1Ah funcao %02Xh nao suportada pelo emulador", function);
        return false;
    }
    return true;
}

/* ------------------------------------------------------------------ IRQ handlers */

void dos_bios_timer_tick(DosMachine *machine) {
    DosCpu *cpu = &machine->cpu;
    uint32_t low = dos_cpu_read16(cpu, 0x40, 0x6C);
    uint32_t high = dos_cpu_read16(cpu, 0x40, 0x6E);
    uint32_t ticks = (low | high << 16) + 1;
    if (ticks >= 0x1800B0) {        /* 24 hours of ticks: midnight */
        ticks = 0;
        dos_machine_set_bda(machine, 0x70, 1);
    }
    dos_machine_set_bda16(machine, 0x6C, (uint16_t)ticks);
    dos_machine_set_bda16(machine, 0x6E, (uint16_t)(ticks >> 16));
}

/* Shift, Ctrl and Alt set their bit while held; Scroll, Num and Caps Lock and Insert toggle
   theirs on each press. */
static uint8_t held_key_bit(uint8_t scan) {
    switch (scan) {
    case 0x36: return 0x01;         /* right shift */
    case 0x2A: return 0x02;         /* left shift */
    case 0x1D: return 0x04;         /* ctrl */
    case 0x38: return 0x08;         /* alt */
    default: return 0;
    }
}

static uint8_t toggle_key_bit(uint8_t scan) {
    switch (scan) {
    case 0x46: return 0x10;         /* scroll lock */
    case 0x45: return 0x20;         /* num lock */
    case 0x3A: return 0x40;         /* caps lock */
    case 0x52: return 0x80;         /* insert */
    default: return 0;
    }
}

void dos_bios_keyboard_irq(DosMachine *machine) {
    uint8_t byte = (uint8_t)dos_machine_port_in(machine, 0x60, false);
    if (byte == 0xE0) {
        machine->devices.keyboard_e0 = true;
        return;
    }
    bool extended = machine->devices.keyboard_e0;
    machine->devices.keyboard_e0 = false;
    uint8_t scan = byte & 0x7F;
    bool make = !(byte & 0x80);
    uint8_t old_flags = dos_machine_bda(machine, 0x17);
    uint8_t flags = old_flags;
    /* E0h 2Ah / E0h 36h are fake shifts the keyboard sends around the extended keys. */
    bool fake_shift = extended && (scan == 0x2A || scan == 0x36);
    if (held_key_bit(scan) != 0 && !fake_shift) {
        flags = make ? flags | held_key_bit(scan) : flags & (uint8_t)~held_key_bit(scan);
    } else if (toggle_key_bit(scan) != 0 && make) {
        flags ^= toggle_key_bit(scan);
    }
    if (flags != old_flags) {
        dos_machine_set_bda(machine, 0x17, flags);
    }
}
