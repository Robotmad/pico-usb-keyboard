# pico-usb-keyboard

This project provides an RP2040 USB Host keyboard interface for an Adafruit Feather RP2040 USB Host.
The firmware will accept USB keyboard input and emit serial data over the board UART using a protocol similar to a CH9350.

[Release v1.0.0](https://github.com/Robotmad/pico-usb-keyboard/releases/tag/v1.0.0)

## Hardware

- Adafruit Feather RP2040 USB Host
- Tang Nano 20K or 9K running the Gate by Gate 6502 project
- Pico SDK 2.3.1
- TinyUSB host support from the Pico SDK submodule
- RP2040 USB Host connector and UART pins as defined by the Pico SDK board header

## Quick start

1. Connect the three wires described below.
2. Attach a USB keyboard to the Feather USB-A host port.
3. Flash `pico_usb_keyboard.uf2` to the Feather.
4. Use the NeoPixel and CDC diagnostics to confirm the keyboard status.

## Flashing

Build the firmware with the preset:

```powershell
cmake --preset feather-rp2040-usb-host
cmake --build --preset feather-rp2040-usb-host
```

The build produces `build/pico_usb_keyboard.uf2`. Hold the Feather BOOT/BOOTSEL
button while connecting it to the computer, release BOOT/BOOTSEL, and copy the
UF2 file to the RP2040 USB mass-storage volume.

## Workspace setup

The repository includes a CMake preset for the `adafruit_feather_rp2040_usb_host` board.
Pico SDK 2.3.1 is installed outside the repository at `C:\Users\cbarn\SourceCodeProjects\pico-sdk`.

Configure the project with:

```powershell
cmake --preset feather-rp2040-usb-host
```

Build the project with:

```powershell
cmake --build --preset feather-rp2040-usb-host
```

The build produces `build/pico_usb_keyboard.uf2`.

## Hardware connections

- Keyboard: Feather RP2040 USB-A host port
- Tang Nano `USB` 5 V output: Feather `5V`
- Tang Nano serial data pin: Feather `TX` (GPIO0)
- Tang Nano `GND`: Feather `GND`
- UART settings: 115200 baud, 8 data bits, no parity, 1 stop bit

Only these three inter-board wires are required:

| Tang Nano board | 5 V | Serial data | Ground |
|---|---|---|---|
| 20K | `USB` | `GPIO42` | `GND` |
| 9K | 5 V (hole 18 of J6) | pin `25` (hole 5 of J5) | `GND` (hole 23 of J6) |

The 20K `USB`/`GPIO42`/`GND` wiring has been tested with the USB keyboard and
6502 computer setup. The 9K pinout follows the
[Gate by Gate other-boards guidance](https://github.com/Robotmad/6502-gate-by-gate/blob/master/other-boards/README.md).

## Status LED

- Booting: NeoPixel off
- Waiting for a keyboard: blue
- Keyboard connected: green
- Unsupported HID device or mixed keyboard/unsupported-HID device: orange
- Keyboard plus Consumer Control HID interface: green
- Non-HID USB device or invalid keyboard report: red
- Connected keyboard key-state change: green blinks with the existing red board LED pulse

## USB diagnostics

Connect the Feather RP2040 USB-C port to a computer and open its CDC serial port
to view USB enumeration and HID classification logs. The firmware reports device
VID/PID, USB speed, device descriptor values, HID interface protocols and report
descriptor usage values.

The diagnostics banner is shown when the native CDC device mounts and again
when the terminal applies CDC line coding. DTR is optional; terminals that do
not set DTR can still trigger the banner through the line-coding request.
Maintain the release version in the CMake `project(... VERSION ...)` line; the
banner and release link are derived from it.
