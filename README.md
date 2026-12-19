# pico-usb-keyboard

This project provides an RP2040 USB Host keyboard interface for an Adafruit Feather RP2040 USB Host.
The firmware will accept USB keyboard input and emit serial data over the board UART using a protocol similar to a CH9350.

## Hardware

- Adafruit Feather RP2040 USB Host
- Pico SDK 2.3.1
- TinyUSB host support from the Pico SDK submodule
- RP2040 USB Host connector and UART pins as defined by the Pico SDK board header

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

- USB keyboard: Adafruit Feather RP2040 USB Host USB-A port
- Keyboard UART TX: Feather GPIO0
- FPGA UART RX: Tang Nano 20K UART input
- Ground: common ground between the Feather and FPGA
- UART settings: 115200 baud, 8 data bits, no parity, 1 stop bit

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
