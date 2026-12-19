cmake_minimum_required(VERSION 3.13)

include(pico_sdk_import.cmake)

project(pico_usb_keyboard VERSION 1.0.0 LANGUAGES C CXX ASM)
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

set(PICO_BOARD adafruit_feather_rp2040_usb_host CACHE STRING "Board type")
set(PICO_PIO_USB_PATH "${PICO_SDK_PATH}/lib/tinyusb/hw/mcu/raspberry_pi/Pico-PIO-USB"
    CACHE PATH "Path to Pico-PIO-USB")
list(APPEND PICO_CONFIG_HEADER_FILES "${CMAKE_CURRENT_LIST_DIR}/board_config.h")

pico_sdk_init()

add_executable(${PROJECT_NAME} main.c usb_descriptors.c)

target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_LIST_DIR})

set(FIRMWARE_RELEASE_TAG "v${PROJECT_VERSION}")
set(FIRMWARE_RELEASE_URL
    "https://github.com/Robotmad/pico-usb-keyboard/releases/tag/${FIRMWARE_RELEASE_TAG}")
target_compile_definitions(${PROJECT_NAME} PRIVATE
    PICO_USB_KEYBOARD_VERSION="${PROJECT_VERSION}"
    PICO_USB_KEYBOARD_RELEASE_TAG="${FIRMWARE_RELEASE_TAG}"
    PICO_USB_KEYBOARD_RELEASE_URL="${FIRMWARE_RELEASE_URL}"
)

target_link_libraries(${PROJECT_NAME} PRIVATE
    pico_stdlib
    pico_status_led
    tinyusb_device
    tinyusb_host
)

if (TARGET tinyusb_pico_pio_usb)
    target_link_libraries(${PROJECT_NAME} PRIVATE tinyusb_pico_pio_usb)
endif()

# UART0 TX carries the keyboard frames, so keep stdio off it.
pico_enable_stdio_uart(${PROJECT_NAME} 0)
pico_enable_stdio_usb(${PROJECT_NAME} 0)

pico_add_extra_outputs(${PROJECT_NAME})