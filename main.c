/*
 * Feather RP2040 USB Host -> CH9350 (lower computer, state 2/3/4) emulator.
 *
 * A USB keyboard on the Feather's USB-A port is read with TinyUSB host over
 * PIO-USB. Every 8-byte boot-protocol report is sent on UART0 TX (GPIO0) as
 *
 *     57 AB 01 <mod> <reserved> <k0> <k1> <k2> <k3> <k4> <k5>
 *
 * at 115200 8N1, 3.3 V. That is the frame a CH9350 in lower-computer mode
 * emits in states 2/3/4. keyboard.s in chapter 21 of 6502-gate-by-gate matches
 * 01, 02 and 80 after 57 AB and skips the contents of 02 (mouse) and 80
 * (status/LED), so 01 frames are all that is needed.
 *
 * UNTESTED. Verify pin numbers against the Adafruit pinout page.
 */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "pico/stdlib.h"
#include "hardware/clocks.h"
#include "hardware/gpio.h"
#include "hardware/uart.h"

#include "pio_usb.h"
#include "tusb.h"

// ---- Feather RP2040 USB Host wiring ---------------------------------------
#define HOST_PIN_DP       16   // USB host D+ ; D- is the next GPIO (17)
#define HOST_PIN_VBUS_EN  18   // drive high to power the USB-A port
#define LED_PIN           13   // on-board LED: lit while a keyboard is mounted

// ---- UART towards the Tang Nano 20K ---------------------------------------
#define BRIDGE_UART       uart0
#define BRIDGE_TX_PIN     0    // Feather "TX" -> FPGA UART RX. Share GND.
#define BRIDGE_BAUD       115200

// A real CH9350 repeats each key event 3-4 times. One copy is enough over a
// short wire; raise this if you want identical traffic.
#define FRAME_REPEAT      1

static bool report_initialized;
static uint8_t previous_report[8];

static void pulse_led(void)
{
    gpio_put(LED_PIN, 0);
    sleep_ms(20);
    gpio_put(LED_PIN, 1);
}

static void send_keyboard_frame(const uint8_t report[8])
{
    uint8_t frame[11] = { 0x57, 0xAB, 0x01 };
    memcpy(&frame[3], report, 8);
    for (int i = 0; i < FRAME_REPEAT; i++) {
        uart_write_blocking(BRIDGE_UART, frame, sizeof frame);
    }
}

// ---- TinyUSB host HID callbacks -------------------------------------------
void tuh_hid_mount_cb(uint8_t dev_addr, uint8_t instance,
                      uint8_t const *desc_report, uint16_t desc_len)
{
    (void) desc_report;
    (void) desc_len;

    // TinyUSB puts boot-capable interfaces into boot protocol by default, so a
    // keyboard reports the plain 8-byte format.
    if (tuh_hid_interface_protocol(dev_addr, instance) == HID_ITF_PROTOCOL_KEYBOARD) {
        gpio_put(LED_PIN, 1);
        report_initialized = false;
        memset(previous_report, 0, sizeof previous_report);
        tuh_hid_receive_report(dev_addr, instance);
    }
}

void tuh_hid_umount_cb(uint8_t dev_addr, uint8_t instance)
{
    (void) dev_addr;
    (void) instance;
    gpio_put(LED_PIN, 0);
    report_initialized = false;
    memset(previous_report, 0, sizeof previous_report);
}

void tuh_hid_report_received_cb(uint8_t dev_addr, uint8_t instance,
                                uint8_t const *report, uint16_t len)
{
    if (tuh_hid_interface_protocol(dev_addr, instance) == HID_ITF_PROTOCOL_KEYBOARD
        && len == 8) {
        if (!report_initialized
            || memcmp(report, previous_report, sizeof previous_report) != 0) {
            send_keyboard_frame(report);
            memcpy(previous_report, report, sizeof previous_report);
            report_initialized = true;
            pulse_led();
        }
    }
    // Ask for the next report.
    tuh_hid_receive_report(dev_addr, instance);
}

// ---------------------------------------------------------------------------
int main(void)
{
    // PIO-USB needs the system clock to be a multiple of 12 MHz (120 MHz here).
    set_sys_clock_khz(120000, true);

    gpio_init(LED_PIN);
    gpio_set_dir(LED_PIN, GPIO_OUT);

    gpio_init(HOST_PIN_VBUS_EN);
    gpio_set_dir(HOST_PIN_VBUS_EN, GPIO_OUT);
    gpio_put(HOST_PIN_VBUS_EN, 1);

    uart_init(BRIDGE_UART, BRIDGE_BAUD);          // 8N1 by default
    gpio_set_function(BRIDGE_TX_PIN, GPIO_FUNC_UART);

    sleep_ms(10);

    pio_usb_configuration_t pio_cfg = PIO_USB_DEFAULT_CONFIG;
    pio_cfg.pin_dp = HOST_PIN_DP;
    tuh_configure(BOARD_TUH_RHPORT, TUH_CFGID_RPI_PIO_USB_CONFIGURATION, &pio_cfg);
    tuh_init(BOARD_TUH_RHPORT);

    while (true) {
        tuh_task();
    }
}
