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
