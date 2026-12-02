cmake_minimum_required(VERSION 3.13)

set(PICO_BOARD pico2 CACHE STRING "Board type")     # Raspberry Pi Pico 2 (RP2350A, Arm)
set(PICO_PLATFORM rp2350-arm-s)

include(pico_sdk_import.cmake)

project(hfmc C CXX ASM)
set(CMAKE_C_STANDARD 11)

pico_sdk_init()

add_executable(hfmc
    src/main.c
    src/control.c
    src/monitor.c
    src/outputs.c
    src/protocol.c
    src/usb_descriptors.c
)

pico_generate_pio_header(hfmc ${CMAKE_CURRENT_LIST_DIR}/src/hfmc_pwm.pio)

target_include_directories(hfmc PRIVATE src)
target_compile_options(hfmc PRIVATE -Wall -Wextra -Wno-unused-parameter)

target_link_libraries(hfmc
    pico_stdlib
    pico_unique_id
    hardware_adc
    hardware_pio
    hardware_pwm
    hardware_watchdog
    tinyusb_device
    tinyusb_board
)

# No stdio at all: the default UART is on GP0/GP1, which drive magnets 10 and 9,
# and USB is our own CDC port (src/usb_descriptors.c).
pico_enable_stdio_uart(hfmc 0)
pico_enable_stdio_usb(hfmc 0)

pico_set_program_name(hfmc "HFMC")
pico_set_program_description(hfmc "FHE 18-channel magnet controller")
pico_add_extra_outputs(hfmc)
