/*
 * dos/devices.c — the port-level behaviour of the PIT, PIC, keyboard controller, speaker
 * gate and VGA DAC.
 *
 * The PIT counts down at DOS_PIT_HZ from its reload value, so a channel's current count is
 * computed from the virtual time since it was loaded instead of being decremented: nothing
 * has to run between instructions for the counters to move.
 */
#include "dos/devices.h"

#include <math.h>
#include <string.h>

/* ------------------------------------------------------------------ palette */

static void set_color(DosPalette *palette, int index, int red, int green, int blue) {
    palette->colors[index][0] = (uint8_t)red;
    palette->colors[index][1] = (uint8_t)green;
    palette->colors[index][2] = (uint8_t)blue;
}

void dos_devices_default_palette(DosPalette *palette) {
    static const uint8_t ega[16][3] = {
        { 0, 0, 0 },    { 0, 0, 42 },   { 0, 42, 0 },   { 0, 42, 42 },
        { 42, 0, 0 },   { 42, 0, 42 },  { 42, 21, 0 },  { 42, 42, 42 },
        { 21, 21, 21 }, { 21, 21, 63 }, { 21, 63, 21 }, { 21, 63, 63 },
        { 63, 21, 21 }, { 63, 21, 63 }, { 63, 63, 21 }, { 63, 63, 63 },
    };
    static const uint8_t grays[16] = {
        0, 5, 8, 11, 14, 17, 20, 24, 28, 32, 36, 40, 45, 50, 56, 63,
    };
    /* (high, low) of each ring: three intensities, each at three saturations. */
    static const uint8_t rings[9][2] = {
        { 63, 0 }, { 63, 31 }, { 63, 45 }, { 28, 0 }, { 28, 14 }, { 28, 20 },
        { 16, 0 }, { 16, 8 },  { 16, 11 },
    };

    memset(palette, 0, sizeof *palette);
    memcpy(palette->colors, ega, sizeof ega);
    for (int i = 0; i < 16; i++) {
        set_color(palette, 16 + i, grays[i], grays[i], grays[i]);
    }

    /* 24 hues per ring: blue -> magenta -> red -> yellow -> green -> cyan -> back to blue. */
    int index = 32;
    for (int ring = 0; ring < 9; ring++) {
        int high = rings[ring][0];
        int low = rings[ring][1];
        int steps[5];
        for (int k = 0; k < 5; k++) {
            steps[k] = low + (high - low) * k / 4;
        }
        for (int k = 0; k < 4; k++) {
            set_color(palette, index++, steps[k], low, high);
        }
        for (int k = 4; k >= 1; k--) {
            set_color(palette, index++, high, low, steps[k]);
        }
        for (int k = 0; k < 4; k++) {
            set_color(palette, index++, high, steps[k], low);
        }
        for (int k = 4; k >= 1; k--) {
            set_color(palette, index++, steps[k], high, low);
        }
        for (int k = 0; k < 4; k++) {
            set_color(palette, index++, low, high, steps[k]);
        }
        for (int k = 4; k >= 1; k--) {
            set_color(palette, index++, low, steps[k], high);
        }
    }
    /* Entries 248-255 stay black. */
}

/* ------------------------------------------------------------------ PIT */

void dos_devices_init(DosDevices *devices) {
    memset(devices, 0, sizeof *devices);
    for (int channel = 0; channel < 3; channel++) {
        devices->pit_reload[channel] = 0x10000;
        devices->pit_mode[channel] = 3;
        devices->pit_access[channel] = 3;
        devices->pit_write_low[channel] = -1;
        devices->pit_latched[channel] = -1;
    }
}

/* The channel's count now: it started at the reload value and wraps around to it. */
static uint16_t pit_count(const DosDevices *devices, int channel, double now) {
    int64_t reload = devices->pit_reload[channel];
    int64_t elapsed = (int64_t)((now - devices->pit_start[channel]) * DOS_PIT_HZ);
    int64_t into_period = elapsed % reload;
    if (into_period < 0) {
        into_period += reload;
    }
    return (uint16_t)(reload - into_period);
}

void dos_devices_set_pit(DosDevices *devices, int channel, uint32_t value, double now) {
    devices->pit_reload[channel] = value != 0 ? value : 0x10000;
    devices->pit_start[channel] = now;
    if (channel == 0) {
        devices->irq0_start = now;
        devices->irq0_ticks = 0;
    }
}

double dos_devices_irq0_rate(const DosDevices *devices) {
    return (double)DOS_PIT_HZ / devices->pit_reload[0];
}

int dos_devices_speaker_frequency(const DosDevices *devices) {
    uint8_t mode = devices->pit_mode[2];
    bool is_square_or_rate = mode == 2 || mode == 3 || mode == 6 || mode == 7;
    if ((devices->port61 & 3) != 3 || !is_square_or_rate) {
        return 0;
    }
    return (int)nearbyint((double)DOS_PIT_HZ / devices->pit_reload[2]);
}

/* A read of port 40h-42h: one byte of the count, as the channel's access mode says. In
   "low then high" mode the high byte comes from the same count as the low one. */
static uint8_t pit_read(DosDevices *devices, int channel, double now) {
    int32_t latched = devices->pit_latched[channel];
    uint16_t count = latched >= 0 ? (uint16_t)latched : pit_count(devices, channel, now);
    switch (devices->pit_access[channel]) {
    case 1:
        devices->pit_latched[channel] = -1;
        return (uint8_t)count;
    case 2:
        devices->pit_latched[channel] = -1;
        return (uint8_t)(count >> 8);
    default:
        if (!devices->pit_read_high_next[channel]) {
            devices->pit_latched[channel] = count;
            devices->pit_read_high_next[channel] = 1;
            return (uint8_t)count;
        }
        devices->pit_latched[channel] = -1;
        devices->pit_read_high_next[channel] = 0;
        return (uint8_t)(count >> 8);
    }
}

static void pit_write(DosDevices *devices, int channel, uint8_t value, double now) {
    switch (devices->pit_access[channel]) {
    case 1:
        dos_devices_set_pit(devices, channel, value, now);
        break;
    case 2:
        dos_devices_set_pit(devices, channel, (uint32_t)value << 8, now);
        break;
    default:
        if (devices->pit_write_low[channel] < 0) {
            devices->pit_write_low[channel] = value;
        } else {
            uint32_t low = (uint32_t)devices->pit_write_low[channel];
            devices->pit_write_low[channel] = -1;
            dos_devices_set_pit(devices, channel, low | (uint32_t)value << 8, now);
        }
        break;
    }
}

/* Port 43h: selects a channel's access and mode, or latches its count for the next read. */
static void pit_control(DosDevices *devices, uint8_t value, double now) {
    int channel = value >> 6;
    if (channel == 3) {
        return;                     /* the 8254 read-back command: ignored */
    }
    int access = (value >> 4) & 3;
    if (access == 0) {
        devices->pit_latched[channel] = pit_count(devices, channel, now);
        devices->pit_read_high_next[channel] = 0;
        return;
    }
    devices->pit_access[channel] = (uint8_t)access;
    devices->pit_mode[channel] = (value >> 1) & 7;
    devices->pit_write_low[channel] = -1;
    devices->pit_read_high_next[channel] = 0;
    devices->pit_latched[channel] = -1;
}

/* ------------------------------------------------------------------ PIC */

bool dos_devices_irq_allowed(const DosDevices *devices, int irq) {
    bool masked = (devices->pic_mask >> irq) & 1;
    bool equal_or_higher_in_service = devices->pic_in_service & ((2u << irq) - 1);
    return !masked && !equal_or_higher_in_service;
}

void dos_devices_end_of_interrupt(DosDevices *devices, int irq) {
    if (irq >= 0) {
        devices->pic_in_service &= (uint8_t)~(1u << irq);
    } else if (devices->pic_in_service != 0) {
        /* Non-specific EOI: the highest priority is the lowest IRQ number, the lowest set bit. */
        devices->pic_in_service &= (uint8_t)(devices->pic_in_service - 1);
    }
}

/* ------------------------------------------------------------------ ports */

bool dos_devices_is_stateful_port(uint16_t port) {
    switch (port) {
    case 0x3C7: case 0x3C8: case 0x3C9: case 0x3DA:
    case 0x40: case 0x41: case 0x42: case 0x43:
    case 0x61: case 0x20: case 0x21: case 0x60: case 0x64:
        return true;
    default:
        return false;
    }
}

bool dos_devices_writes_palette(const DosDevices *devices, uint16_t port) {
    return port == 0x3C9 && devices->dac_write_count == 2;
}

uint16_t dos_devices_port_in(DosDevices *devices, DosPalette *palette, uint16_t port,
                             bool is_word, double now) {
    switch (port) {
    case 0x3DA:
        devices->retrace = !devices->retrace;
        return devices->retrace ? 0x09 : 0x00;
    case 0x3C9: {
        uint8_t component = palette->colors[devices->dac_read_index][devices->dac_read_component];
        devices->dac_read_component += 1;
        if (devices->dac_read_component == 3) {
            devices->dac_read_component = 0;
            devices->dac_read_index += 1;
        }
        return component;
    }
    case 0x60:
        devices->port60_full = false;
        return devices->last_scan;
    case 0x64:
        return 0x14 | (devices->port60_full ? 1 : 0);
    case 0x61: {
        /* Bit 4 toggles on every DRAM refresh (about 15 us): BIOS and game delay loops poll
           it. Bit 5 is channel 2's output, high during the first half of its period. */
        bool refresh = (int64_t)(now * 66288) & 1;
        bool timer2_high = pit_count(devices, 2, now) > devices->pit_reload[2] / 2;
        return (devices->port61 & 0x0F) | (refresh ? 0x10 : 0) | (timer2_high ? 0x20 : 0);
    }
    case 0x40: case 0x41: case 0x42:
        return pit_read(devices, port - 0x40, now);
    case 0x21:
        return devices->pic_mask;
    case 0x20:
        return 0;
    default:
        return is_word ? 0xFFFF : 0xFF;
    }
}

/* Every device here takes the low byte of a word write. */
void dos_devices_port_out(DosDevices *devices, DosPalette *palette, uint16_t port,
                          uint16_t value, [[maybe_unused]] bool is_word, double now) {
    uint8_t byte = (uint8_t)value;
    switch (port) {
    case 0x3C8:
        devices->dac_write_index = byte;
        devices->dac_write_count = 0;
        break;
    case 0x3C7:
        devices->dac_read_index = byte;
        devices->dac_read_component = 0;
        break;
    case 0x3C9:
        devices->dac_write_components[devices->dac_write_count++] = byte & 0x3F;
        if (devices->dac_write_count == 3) {
            memcpy(palette->colors[devices->dac_write_index], devices->dac_write_components, 3);
            devices->dac_write_count = 0;
            devices->dac_write_index += 1;
        }
        break;
    case 0x61:
        devices->port61 = byte;
        break;
    case 0x43:
        pit_control(devices, byte, now);
        break;
    case 0x40: case 0x41: case 0x42:
        pit_write(devices, port - 0x40, byte, now);
        break;
    case 0x20:
        if (byte == 0x20) {
            dos_devices_end_of_interrupt(devices, -1);
        } else if ((byte & 0xF8) == 0x60) {
            dos_devices_end_of_interrupt(devices, byte & 7);
        }
        break;
    case 0x21:
        devices->pic_mask = byte;
        break;
    default:
        break;
    }
}
