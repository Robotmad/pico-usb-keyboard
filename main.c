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
 */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>

#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "pico/critical_section.h"
#include "hardware/clocks.h"
#include "hardware/gpio.h"
#include "hardware/uart.h"
#include "pico/status_led.h"

#include "pio_usb.h"
#include "tusb.h"
#include "host/hcd.h"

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

typedef enum {
    NEOPIXEL_OFF,
    NEOPIXEL_WAITING,
    NEOPIXEL_KEYBOARD,
    NEOPIXEL_WARNING,
    NEOPIXEL_FAULT
} neopixel_status_t;

static bool report_initialized;
static uint8_t previous_report[8];
static neopixel_status_t neopixel_status = NEOPIXEL_OFF;
static neopixel_status_t device_status[CFG_TUH_DEVICE_MAX + 1];
static bool hid_interface_status[CFG_TUH_DEVICE_MAX + 1][CFG_TUH_HID];
static bool keyboard_interface_status[CFG_TUH_DEVICE_MAX + 1][CFG_TUH_HID];
static bool consumer_interface_status[CFG_TUH_DEVICE_MAX + 1][CFG_TUH_HID];

#define LOG_BUFFER_SIZE 4096
static char log_buffer[LOG_BUFFER_SIZE];
static uint16_t log_start;
static uint16_t log_end;
static uint16_t log_count;
static critical_section_t cdc_log_lock;
static bool cdc_dtr_seen;

#define NEOPIXEL_BLUE   PICO_COLORED_STATUS_LED_COLOR_FROM_RGB(0, 0, 64)
#define NEOPIXEL_GREEN  PICO_COLORED_STATUS_LED_COLOR_FROM_RGB(0, 64, 0)
#define NEOPIXEL_RED    PICO_COLORED_STATUS_LED_COLOR_FROM_RGB(64, 0, 0)
#define NEOPIXEL_ORANGE PICO_COLORED_STATUS_LED_COLOR_FROM_RGB(64, 24, 0)

static void cdc_log_append(const char *text)
{
    critical_section_enter_blocking(&cdc_log_lock);
    while (*text != '\0') {
        log_buffer[log_end] = *text++;
        log_end = (uint16_t) ((log_end + 1) % LOG_BUFFER_SIZE);
        if (log_count < LOG_BUFFER_SIZE) {
            log_count++;
        } else {
            log_start = (uint16_t) ((log_start + 1) % LOG_BUFFER_SIZE);
        }
    }
    critical_section_exit(&cdc_log_lock);
}

static void cdc_log(const char *format, ...)
{
    char text[256];
    va_list args;
    va_start(args, format);
    vsnprintf(text, sizeof text, format, args);
    va_end(args);
    cdc_log_append(text);
}

static void cdc_drain_log(void)
{
    if (!tud_ready()) {
        return;
    }

    critical_section_enter_blocking(&cdc_log_lock);
    if (log_count == 0) {
        critical_section_exit(&cdc_log_lock);
        return;
    }

    uint16_t available = (uint16_t) tud_cdc_write_available();
    if (available == 0) {
        critical_section_exit(&cdc_log_lock);
        return;
    }
    if (available > 64) {
        available = 64;
    }

    uint16_t length = log_count;
    if (length > available) {
        length = available;
    }
    if (length > LOG_BUFFER_SIZE - log_start) {
        length = (uint16_t) (LOG_BUFFER_SIZE - log_start);
    }
    if (length == 0) {
        critical_section_exit(&cdc_log_lock);
        return;
    }

    uint32_t written = tud_cdc_write(&log_buffer[log_start], length);
    if (written > 0) {
        log_start = (uint16_t) ((log_start + written) % LOG_BUFFER_SIZE);
        log_count = (uint16_t) (log_count - written);
    }
    critical_section_exit(&cdc_log_lock);
    tud_cdc_write_flush();
}

static void cdc_append_banner(void)
{
    char banner[512];
    snprintf(banner, sizeof banner,
             "\r\n========================================\r\n"
             " pico-usb-keyboard %s (%s)\r\n"
             " release: %s\r\n"
             "========================================\r\n",
             PICO_USB_KEYBOARD_VERSION,
             PICO_USB_KEYBOARD_RELEASE_TAG,
             PICO_USB_KEYBOARD_RELEASE_URL);
    cdc_log_append(banner);
}

static void cdc_reset_for_connection(void)
{
    tud_cdc_write_clear();

    critical_section_enter_blocking(&cdc_log_lock);
    log_start = 0;
    log_end = 0;
    log_count = 0;
    critical_section_exit(&cdc_log_lock);

    cdc_append_banner();
}

static const char *hid_protocol_name(uint8_t protocol)
{
    switch (protocol) {
        case HID_ITF_PROTOCOL_KEYBOARD:
            return "keyboard";
        case HID_ITF_PROTOCOL_MOUSE:
            return "mouse";
        case HID_ITF_PROTOCOL_NONE:
            return "none/report";
        default:
            return "unknown";
    }
}

static const char *usb_speed_name(tusb_speed_t speed)
{
    switch (speed) {
        case TUSB_SPEED_LOW:
            return "low";
        case TUSB_SPEED_FULL:
            return "full";
        case TUSB_SPEED_HIGH:
            return "high";
        default:
            return "unknown";
    }
}

static void set_neopixel_status(neopixel_status_t status)
{
    neopixel_status = status;

    switch (status) {
        case NEOPIXEL_WAITING:
            colored_status_led_set_on_with_color(NEOPIXEL_BLUE);
            break;
        case NEOPIXEL_KEYBOARD:
            colored_status_led_set_on_with_color(NEOPIXEL_GREEN);
            break;
        case NEOPIXEL_WARNING:
            colored_status_led_set_on_with_color(NEOPIXEL_ORANGE);
            break;
        case NEOPIXEL_FAULT:
            colored_status_led_set_on_with_color(NEOPIXEL_RED);
            break;
        case NEOPIXEL_OFF:
        default:
            colored_status_led_set_state(false);
            break;
    }
}

static void update_neopixel_status(void)
{
    bool keyboard_connected = false;
    bool warning = false;
    bool fault = false;

    for (uint8_t dev_addr = 1; dev_addr <= CFG_TUH_DEVICE_MAX; dev_addr++) {
        switch (device_status[dev_addr]) {
            case NEOPIXEL_KEYBOARD:
                keyboard_connected = true;
                break;
            case NEOPIXEL_WARNING:
                warning = true;
                break;
            case NEOPIXEL_FAULT:
                fault = true;
                break;
            default:
                break;
        }
    }

    if (fault) {
        set_neopixel_status(NEOPIXEL_FAULT);
    } else if (warning) {
        set_neopixel_status(NEOPIXEL_WARNING);
    } else if (keyboard_connected) {
        set_neopixel_status(NEOPIXEL_KEYBOARD);
    } else {
        set_neopixel_status(NEOPIXEL_WAITING);
    }
}

static void update_hid_device_status(uint8_t dev_addr)
{
    if (dev_addr == 0 || dev_addr > CFG_TUH_DEVICE_MAX) {
        return;
    }

    bool hid_found = false;
    bool keyboard_found = false;
    bool unsupported_hid_found = false;

    for (uint8_t instance = 0; instance < CFG_TUH_HID; instance++) {
        if (!hid_interface_status[dev_addr][instance]) {
            continue;
        }

        hid_found = true;
        uint8_t protocol = tuh_hid_interface_protocol(dev_addr, instance);
        if (protocol == HID_ITF_PROTOCOL_KEYBOARD
            || keyboard_interface_status[dev_addr][instance]) {
            keyboard_found = true;
        } else if (consumer_interface_status[dev_addr][instance]) {
            continue;
        } else {
            unsupported_hid_found = true;
        }
    }

    if (keyboard_found) {
        device_status[dev_addr] =
            unsupported_hid_found ? NEOPIXEL_WARNING : NEOPIXEL_KEYBOARD;
    } else if (hid_found) {
        device_status[dev_addr] = NEOPIXEL_WARNING;
    } else {
        device_status[dev_addr] = NEOPIXEL_OFF;
    }

    update_neopixel_status();
}

static void pulse_led(void)
{
    gpio_put(LED_PIN, 0);
    if (neopixel_status == NEOPIXEL_KEYBOARD) {
        colored_status_led_set_state(false);
    }
    sleep_ms(20);
    gpio_put(LED_PIN, 1);
    update_neopixel_status();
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
void tuh_event_hook_cb(uint8_t rhport, uint32_t eventid, bool in_isr)
{
    (void) rhport;
    (void) eventid;
    (void) in_isr;
}

void tuh_mount_cb(uint8_t dev_addr)
{
    if (dev_addr == 0 || dev_addr > CFG_TUH_DEVICE_MAX) {
        return;
    }

    uint16_t vid = 0;
    uint16_t pid = 0;
    tuh_vid_pid_get(dev_addr, &vid, &pid);

    tusb_desc_device_t device_desc;
    uint8_t descriptor_result =
        tuh_descriptor_get_device_sync(dev_addr, &device_desc, sizeof device_desc);

    cdc_log("[USB] device %u mounted: VID=%04X PID=%04X speed=%s",
            dev_addr, vid, pid, usb_speed_name(tuh_speed_get(dev_addr)));
    if (descriptor_result == XFER_RESULT_SUCCESS) {
        cdc_log_append(" ");
        cdc_log("USB=%04X class=%02X/%02X/%02X configs=%u",
                device_desc.bcdUSB,
                device_desc.bDeviceClass,
                device_desc.bDeviceSubClass,
                device_desc.bDeviceProtocol,
                device_desc.bNumConfigurations);
    } else {
        cdc_log_append(" device descriptor unavailable");
    }
    cdc_log_append("\r\n");

    bool hid_found = false;
    for (uint8_t instance = 0; instance < CFG_TUH_HID; instance++) {
        if (tuh_hid_mounted(dev_addr, instance)) {
            hid_found = true;
            break;
        }
    }

    if (!hid_found) {
        device_status[dev_addr] = NEOPIXEL_FAULT;
        cdc_log("[USB] device %u has no mounted HID interface\r\n", dev_addr);
    } else {
        update_hid_device_status(dev_addr);
        return;
    }

    update_neopixel_status();
}

void tuh_umount_cb(uint8_t dev_addr)
{
    if (dev_addr > 0 && dev_addr <= CFG_TUH_DEVICE_MAX) {
        device_status[dev_addr] = NEOPIXEL_OFF;
        memset(&hid_interface_status[dev_addr][0], 0,
               sizeof hid_interface_status[dev_addr]);
        memset(&keyboard_interface_status[dev_addr][0], 0,
               sizeof keyboard_interface_status[dev_addr]);
        memset(&consumer_interface_status[dev_addr][0], 0,
               sizeof consumer_interface_status[dev_addr]);
        cdc_log("[USB] device %u unmounted\r\n", dev_addr);
    }
    update_neopixel_status();
}

void tuh_hid_mount_cb(uint8_t dev_addr, uint8_t instance,
                      uint8_t const *desc_report, uint16_t desc_len)
{
    if (dev_addr == 0 || dev_addr > CFG_TUH_DEVICE_MAX
        || instance >= CFG_TUH_HID) {
        return;
    }

    hid_interface_status[dev_addr][instance] = true;
    keyboard_interface_status[dev_addr][instance] = false;
    consumer_interface_status[dev_addr][instance] = false;

    uint16_t vid = 0;
    uint16_t pid = 0;
    tuh_vid_pid_get(dev_addr, &vid, &pid);
    uint8_t protocol = tuh_hid_interface_protocol(dev_addr, instance);

    tuh_itf_info_t interface_info;
    bool interface_info_valid =
        tuh_hid_itf_get_info(dev_addr, instance, &interface_info);

    tuh_hid_report_info_t reports[8];
    uint8_t report_count = 0;
    if (desc_len > 0 && desc_report != NULL) {
        report_count = tuh_hid_parse_report_descriptor(
            reports, 8, desc_report, desc_len);

        cdc_log_append("[HID] report descriptor: ");
        uint16_t log_limit = desc_len < 64 ? desc_len : 64;
        for (uint16_t i = 0; i < log_limit; i++) {
            cdc_log("%02X", desc_report[i]);
        }
        if (desc_len > log_limit) {
            cdc_log_append("...");
        }
        cdc_log_append("\r\n");

        for (uint8_t i = 0; i < report_count; i++) {
            cdc_log("[HID] report %u: report_id=%u usage_page=%04X usage=%02X\r\n",
                    i, reports[i].report_id,
                    reports[i].usage_page, reports[i].usage);
        }
    }

    bool keyboard_descriptor =
        (desc_len > 0
         && desc_report != NULL
         && report_count > 0);
    if (keyboard_descriptor) {
        keyboard_descriptor = false;
        for (uint8_t i = 0; i < report_count; i++) {
            if (reports[i].usage_page == 0x01
                && reports[i].usage == 0x06) {
                keyboard_descriptor = true;
                break;
            }
        }
    }

    bool consumer_descriptor =
        desc_len > 0
        && desc_report != NULL
        && report_count > 0;
    if (consumer_descriptor) {
        consumer_descriptor = false;
        for (uint8_t i = 0; i < report_count; i++) {
            if (reports[i].usage_page == 0x000C
                && reports[i].usage == 0x01) {
                consumer_descriptor = true;
                break;
            }
        }
    }

    keyboard_interface_status[dev_addr][instance] =
        protocol == HID_ITF_PROTOCOL_KEYBOARD || keyboard_descriptor;
    consumer_interface_status[dev_addr][instance] = consumer_descriptor;

    cdc_log("[HID] VID=%04X PID=%04X device=%u instance=%u",
            vid, pid, dev_addr, instance);
    cdc_log(" protocol=%u(%s) descriptor_len=%u report_count=%u",
            protocol, hid_protocol_name(protocol), desc_len, report_count);
    if (interface_info_valid) {
        cdc_log(" interface=%u alt=%u endpoints=%u",
                interface_info.desc.bInterfaceNumber,
                interface_info.desc.bAlternateSetting,
                interface_info.desc.bNumEndpoints);
    }
    cdc_log_append("\r\n");
    cdc_log("[HID] classification: %s\r\n",
            keyboard_interface_status[dev_addr][instance]
                ? "keyboard"
                : (consumer_interface_status[dev_addr][instance]
                    ? "consumer control HID"
                    : "unsupported HID"));

    // TinyUSB puts boot-capable interfaces into boot protocol by default, so a
    // keyboard reports the plain 8-byte format.
    if (protocol == HID_ITF_PROTOCOL_KEYBOARD
        || keyboard_interface_status[dev_addr][instance]) {
        gpio_put(LED_PIN, 1);
        report_initialized = false;
        memset(previous_report, 0, sizeof previous_report);
        tuh_hid_receive_report(dev_addr, instance);
    }
    update_hid_device_status(dev_addr);
}

void tuh_hid_umount_cb(uint8_t dev_addr, uint8_t instance)
{
    gpio_put(LED_PIN, 0);
    report_initialized = false;
    memset(previous_report, 0, sizeof previous_report);
    if (dev_addr > 0 && dev_addr <= CFG_TUH_DEVICE_MAX
        && instance < CFG_TUH_HID) {
        hid_interface_status[dev_addr][instance] = false;
        keyboard_interface_status[dev_addr][instance] = false;
        consumer_interface_status[dev_addr][instance] = false;
        cdc_log("[HID] device %u interface %u unmounted\r\n",
                dev_addr, instance);
    }
    update_hid_device_status(dev_addr);
}

void tuh_hid_report_received_cb(uint8_t dev_addr, uint8_t instance,
                                uint8_t const *report, uint16_t len)
{
    bool keyboard_interface =
        tuh_hid_interface_protocol(dev_addr, instance)
            == HID_ITF_PROTOCOL_KEYBOARD;
    if (dev_addr > 0 && dev_addr <= CFG_TUH_DEVICE_MAX
        && instance < CFG_TUH_HID) {
        keyboard_interface =
            keyboard_interface
            || keyboard_interface_status[dev_addr][instance];
    }

    if (keyboard_interface) {
        if (len != 8) {
            if (dev_addr > 0 && dev_addr <= CFG_TUH_DEVICE_MAX) {
                device_status[dev_addr] = NEOPIXEL_FAULT;
                update_neopixel_status();
            }
            cdc_log("[HID] invalid keyboard report length=%u device=%u instance=%u\r\n",
                    len, dev_addr, instance);
            tuh_hid_receive_report(dev_addr, instance);
            return;
        }

        update_hid_device_status(dev_addr);

        if (!report_initialized
            || memcmp(report, previous_report, sizeof previous_report) != 0) {
            send_keyboard_frame(report);
            memcpy(previous_report, report, sizeof previous_report);
            report_initialized = true;
            cdc_log("[HID] keyboard state change device=%u instance=%u",
                    dev_addr, instance);
            cdc_log(" report:");
            for (uint8_t i = 0; i < 8; i++) {
                cdc_log(" %02X", report[i]);
            }
            cdc_log_append("\r\n");
            pulse_led();
        } else {
            update_hid_device_status(dev_addr);
        }
    }
    // Ask for the next report.
    tuh_hid_receive_report(dev_addr, instance);
}

void tud_mount_cb(void)
{
    cdc_reset_for_connection();
    cdc_log_append("[USB] native CDC mounted\r\n");
}

void tud_umount_cb(void)
{
    cdc_log_append("[USB] native CDC unmounted\r\n");
}

void tud_cdc_rx_cb(uint8_t itf)
{
    char command[64];
    uint32_t count = tud_cdc_read(command, sizeof command);
    if (count > 0) {
        cdc_log_append("[CDC] received ");
        if (count >= sizeof command) {
            count = sizeof command - 1;
        }
        command[count] = '\0';
        cdc_log_append(command);
        cdc_log_append("\r\n");
    }
    (void) itf;
}

void tud_cdc_line_state_cb(uint8_t itf, bool dtr, bool rts)
{
    (void) rts;
    if (dtr && !cdc_dtr_seen) {
        cdc_reset_for_connection();
    }
    cdc_dtr_seen = dtr;
    cdc_log("[CDC] interface %u line state: DTR=%u RTS=%u\r\n",
            itf, dtr ? 1U : 0U, rts ? 1U : 0U);
    cdc_drain_log();
}

void tud_cdc_line_coding_cb(uint8_t itf, cdc_line_coding_t const *coding)
{
    cdc_reset_for_connection();
    cdc_dtr_seen = true;
    cdc_log("[CDC] interface %u line coding: %u baud, %u data bits, parity=%u, stop=%u\r\n",
            itf, coding->bit_rate, coding->data_bits,
            coding->parity, coding->stop_bits);
    cdc_drain_log();
}

// ---------------------------------------------------------------------------
static void core1_usb_host_main(void)
{
    sleep_ms(10);

    pio_usb_configuration_t pio_cfg = PIO_USB_DEFAULT_CONFIG;
    pio_cfg.pin_dp = HOST_PIN_DP;
    tuh_configure(BOARD_TUH_RHPORT, TUH_CFGID_RPI_PIO_USB_CONFIGURATION, &pio_cfg);
    tuh_init(BOARD_TUH_RHPORT);

    while (true) {
        tuh_task();
    }
}

int main(void)
{
    // PIO-USB needs the system clock to be a multiple of 12 MHz (120 MHz here).
    set_sys_clock_khz(120000, true);

    critical_section_init(&cdc_log_lock);
    status_led_init();
    set_neopixel_status(NEOPIXEL_OFF);
    cdc_log_append("[boot] firmware starting\r\n");

    gpio_init(LED_PIN);
    gpio_set_dir(LED_PIN, GPIO_OUT);

    gpio_init(HOST_PIN_VBUS_EN);
    gpio_set_dir(HOST_PIN_VBUS_EN, GPIO_OUT);
    gpio_put(HOST_PIN_VBUS_EN, 1);

    uart_init(BRIDGE_UART, BRIDGE_BAUD);          // 8N1 by default
    gpio_set_function(BRIDGE_TX_PIN, GPIO_FUNC_UART);

    sleep_ms(10);
    tud_init(0);
    cdc_log_append("[boot] native USB CDC diagnostics initialized\r\n");

    multicore_reset_core1();
    multicore_launch_core1(core1_usb_host_main);
    set_neopixel_status(NEOPIXEL_WAITING);
    cdc_log_append("[boot] PIO-USB host waiting for keyboard\r\n");

    while (true) {
        tud_task();
        cdc_drain_log();
    }
}
