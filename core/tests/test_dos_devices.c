/*
 * tests/test_dos_devices.c — the PIT, PIC, DAC and keyboard controller at port level, with
 * the virtual time given by hand.
 */
#include "dos/devices.h"
#include "tests/check.h"

static void test_default_palette(void) {
    DosPalette palette;
    dos_devices_default_palette(&palette);
    CHECK(palette.colors[1][0] == 0 && palette.colors[1][1] == 0 && palette.colors[1][2] == 42);
    CHECK(palette.colors[15][0] == 63 && palette.colors[15][2] == 63);
    CHECK(palette.colors[31][0] == 63);                 /* the last grey is white */
    CHECK(palette.colors[32][0] == 0 && palette.colors[32][2] == 63);   /* first ring: blue */
    CHECK(palette.colors[255][0] == 0 && palette.colors[248][1] == 0);  /* the tail is black */
}

static void test_pit_counts_down_and_latches(void) {
    DosDevices devices;
    DosPalette palette;
    dos_devices_init(&devices);
    dos_devices_port_out(&devices, &palette, 0x43, 0x34, false, 0.0);   /* ch 0, lo/hi, mode 2 */
    dos_devices_port_out(&devices, &palette, 0x40, 0x00, false, 0.0);
    dos_devices_port_out(&devices, &palette, 0x40, 0x10, false, 1.0);   /* reload 1000h at t=1 */
    CHECK(devices.pit_reload[0] == 0x1000 && devices.irq0_start == 1.0);

    /* 100 PIT ticks later the count is 1000h - 100. */
    double later = 1.0 + 100.0 / DOS_PIT_HZ + 1e-9;
    dos_devices_port_out(&devices, &palette, 0x43, 0x00, false, later); /* latch channel 0 */
    uint16_t low = dos_devices_port_in(&devices, &palette, 0x40, false, 5.0);
    uint16_t high = dos_devices_port_in(&devices, &palette, 0x40, false, 9.0);
    CHECK((high << 8 | low) == 0x1000 - 100);
    CHECK(dos_devices_irq0_rate(&devices) == (double)DOS_PIT_HZ / 0x1000);
}

static void test_speaker_frequency(void) {
    DosDevices devices;
    DosPalette palette;
    dos_devices_init(&devices);
    dos_devices_port_out(&devices, &palette, 0x43, 0xB6, false, 0.0);   /* ch 2, mode 3 */
    dos_devices_port_out(&devices, &palette, 0x42, 0xA9, false, 0.0);
    dos_devices_port_out(&devices, &palette, 0x42, 0x04, false, 0.0);   /* 04A9h: 1000 Hz */
    CHECK(dos_devices_speaker_frequency(&devices) == 0);                /* gate closed */
    dos_devices_port_out(&devices, &palette, 0x61, 0x03, false, 0.0);
    CHECK(dos_devices_speaker_frequency(&devices) == 1000);
}

static void test_pic_priorities_and_eoi(void) {
    DosDevices devices;
    DosPalette palette;
    dos_devices_init(&devices);
    devices.pic_in_service = 0x01;                      /* IRQ0 in service */
    CHECK(!dos_devices_irq_allowed(&devices, 1));       /* lower priority waits */
    CHECK(!dos_devices_irq_allowed(&devices, 0));
    dos_devices_port_out(&devices, &palette, 0x20, 0x20, false, 0.0);   /* non-specific EOI */
    CHECK(devices.pic_in_service == 0 && dos_devices_irq_allowed(&devices, 1));
    dos_devices_port_out(&devices, &palette, 0x21, 0x02, false, 0.0);
    CHECK(!dos_devices_irq_allowed(&devices, 1) && dos_devices_irq_allowed(&devices, 0));
    devices.pic_in_service = 0x06;
    dos_devices_port_out(&devices, &palette, 0x20, 0x62, false, 0.0);   /* specific EOI 2 */
    CHECK(devices.pic_in_service == 0x02);
}

static void test_dac_and_status_ports(void) {
    DosDevices devices;
    DosPalette palette = { 0 };
    dos_devices_init(&devices);
    dos_devices_port_out(&devices, &palette, 0x3C8, 255, false, 0.0);
    CHECK(!dos_devices_writes_palette(&devices, 0x3C9));
    dos_devices_port_out(&devices, &palette, 0x3C9, 1, false, 0.0);
    dos_devices_port_out(&devices, &palette, 0x3C9, 2, false, 0.0);
    CHECK(dos_devices_writes_palette(&devices, 0x3C9));
    dos_devices_port_out(&devices, &palette, 0x3C9, 0xFF, false, 0.0);
    CHECK(palette.colors[255][0] == 1 && palette.colors[255][2] == 0x3F);
    CHECK(devices.dac_write_index == 0);                /* wrapped to the next entry */

    dos_devices_port_out(&devices, &palette, 0x3C7, 255, false, 0.0);
    CHECK(dos_devices_port_in(&devices, &palette, 0x3C9, false, 0.0) == 1);
    CHECK(dos_devices_port_in(&devices, &palette, 0x3DA, false, 0.0) == 0x09);
    CHECK(dos_devices_port_in(&devices, &palette, 0x3DA, false, 0.0) == 0x00);
    CHECK(dos_devices_port_in(&devices, &palette, 0x1234, true, 0.0) == 0xFFFF);

    devices.last_scan = 0x9E;
    devices.port60_full = true;
    CHECK(dos_devices_port_in(&devices, &palette, 0x64, false, 0.0) == 0x15);
    CHECK(dos_devices_port_in(&devices, &palette, 0x60, false, 0.0) == 0x9E);
    CHECK(dos_devices_port_in(&devices, &palette, 0x64, false, 0.0) == 0x14);
}

int main(void) {
    test_default_palette();
    test_pit_counts_down_and_latches();
    test_speaker_frequency();
    test_pic_priorities_and_eoi();
    test_dac_and_status_ports();
    return check_exit_code();
}
