/*
 * dos/devices.h — the chips behind the I/O ports: timer, interrupt controller, VGA palette,
 * keyboard controller and speaker.
 *
 *     40h-43h   8253/8254 PIT: channel 0 drives IRQ0 (the 18.2 Hz tick), channel 2 the speaker
 *     20h-21h   8259 PIC: interrupt mask, end of interrupt
 *     60h, 64h  keyboard controller: last scan code, "data ready" bit
 *     61h       speaker gate and enable; bit 4 toggles with the DRAM refresh (timing loops)
 *     3C7h-3C9h VGA DAC: the 256-colour palette, read and written three components at a time
 *     3DAh      VGA status: the retrace bit toggles on every read
 *
 * Time comes in as `now`, the machine's virtual clock in seconds, so the counters run with
 * the emulated program and stop while it is paused. DosDevices holds no pointers: the
 * machine's history saves it by copying the struct. The palette is kept apart, in
 * DosPalette, because it is large and changes rarely: the history saves it only when a
 * palette write is about to happen, not on every port access.
 */
#pragma once

#include <stdint.h>

constexpr uint32_t DOS_PIT_HZ = 1193182;    /* the PIT's input clock */

typedef struct {
    uint8_t colors[256][3];         /* red, green, blue; 6-bit components, 0..63 */
} DosPalette;

typedef struct {
    uint8_t dac_write_index;
    uint8_t dac_write_components[3];
    uint8_t dac_write_count;        /* components received for the entry being written */
    uint8_t dac_read_index;
    uint8_t dac_read_component;
    bool retrace;

    uint32_t pit_reload[3];         /* 1..65536 */
    uint8_t pit_mode[3];
    uint8_t pit_access[3];          /* 1 low byte, 2 high byte, 3 low then high */
    int16_t pit_write_low[3];       /* low byte waiting for its high byte, or -1 */
    uint8_t pit_read_high_next[3];
    int32_t pit_latched[3];         /* count frozen by a latch command, or -1 */
    double pit_start[3];            /* virtual time the channel was last loaded */
    double irq0_start;
    int64_t irq0_ticks;             /* IRQ0s delivered since channel 0 was last loaded */

    uint8_t pic_mask;               /* bit set = IRQ masked */
    uint8_t pic_in_service;         /* IRQs handled by the program, until their EOI */

    uint8_t last_scan;
    bool port60_full;
    bool keyboard_e0;               /* the BIOS keyboard handler saw an E0h prefix */
    uint8_t port61;
} DosDevices;

/* Power-on state: every PIT channel at 65536 in mode 3, nothing masked. */
void dos_devices_init(DosDevices *devices);

/* The default VGA palette of mode 13h (set again by INT 10h when the mode is set): the 16
   EGA colours, 16 greys, then rings of 24 hues at three intensities and three saturations. */
void dos_devices_default_palette(DosPalette *palette);

/* A port read or write, for ports the devices answer; other ports read as all ones. */
uint16_t dos_devices_port_in(DosDevices *devices, DosPalette *palette, uint16_t port,
                             bool is_word, double now);
void dos_devices_port_out(DosDevices *devices, DosPalette *palette, uint16_t port,
                          uint16_t value, bool is_word, double now);

/* Whether a write to `port` now would change the palette: it would be the third component
   of an entry written through 3C9h. */
bool dos_devices_writes_palette(const DosDevices *devices, uint16_t port);

/* Ports whose reads or writes change device state (the history saves the state first). */
bool dos_devices_is_stateful_port(uint16_t port);

/* Loads a PIT channel's counter, as a write through port 40h-42h does. */
void dos_devices_set_pit(DosDevices *devices, int channel, uint32_t value, double now);

/* IRQ0s per second, from channel 0's reload value. */
double dos_devices_irq0_rate(const DosDevices *devices);

/* The speaker's frequency in Hz (channel 2 gated through port 61h), or 0 when silent. */
int dos_devices_speaker_frequency(const DosDevices *devices);

/* Whether `irq` may be delivered now: not masked, and no IRQ of equal or higher priority
   still in service. */
bool dos_devices_irq_allowed(const DosDevices *devices, int irq);

/* End of interrupt for `irq`, or for the highest-priority one in service when `irq` is -1. */
void dos_devices_end_of_interrupt(DosDevices *devices, int irq);
