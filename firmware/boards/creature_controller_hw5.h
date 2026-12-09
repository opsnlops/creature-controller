/*
 * Board header for the HW5 Smart Controller (rev E): RP2350A, USB-C PD powered,
 * Dynamixel only.
 *
 * HW2-4 use boards/creature_controller.h (RP2350B). This board is the 30-GPIO
 * RP2350A, so it needs its own header and its own CMake configuration: the
 * package variant changes NUM_BANK0_GPIOS, the PIO GPIO base default and the
 * ADC pins for the whole SDK build.
 */

// -----------------------------------------------------
// NOTE: THIS HEADER IS ALSO INCLUDED BY ASSEMBLER SO
//       SHOULD ONLY CONSIST OF PREPROCESSOR DIRECTIVES
// -----------------------------------------------------

#ifndef _BOARDS_CREATURE_CONTROLLER_HW5_H
#define _BOARDS_CREATURE_CONTROLLER_HW5_H

// The SDK's pico_board_cmake_set*() markers aren't C, and clang-format misreads
// them as declarations that run on to the next line
// clang-format off

pico_board_cmake_set(PICO_PLATFORM, rp2350)

// RP2350A (QFN-60, 30 GPIOs). Every pin the board uses is below 30, so PIO
// needs no GPIO base shift.
#define PICO_RP2350A 1

// UART0 debug console on JP1: pin 3 = TX (GPIO0), pin 4 = RX (GPIO1), 3.3 V
// levels. Defining it makes stdio_uart (and so the firmware's log output)
// appear on the header at 115200.
#ifndef PICO_DEFAULT_UART
#define PICO_DEFAULT_UART 0
#endif
#ifndef PICO_DEFAULT_UART_TX_PIN
#define PICO_DEFAULT_UART_TX_PIN 0
#endif
#ifndef PICO_DEFAULT_UART_RX_PIN
#define PICO_DEFAULT_UART_RX_PIN 1
#endif

// D4, the white "USB" LED (active high). Referenced by src/debug/blinker.c.
#ifndef PICO_DEFAULT_LED_PIN
#define PICO_DEFAULT_LED_PIN 13
#endif

// U3 is a W25Q128JV: 16 MB of QSPI flash on the standard Raspberry Pi wiring.
#define PICO_BOOT_STAGE2_CHOOSE_W25Q080 1
#ifndef PICO_FLASH_SPI_CLKDIV
#define PICO_FLASH_SPI_CLKDIV 2
#endif
pico_board_cmake_set_default(PICO_FLASH_SIZE_BYTES, (16 * 1024 * 1024))
#ifndef PICO_FLASH_SIZE_BYTES
#define PICO_FLASH_SIZE_BYTES (16 * 1024 * 1024)
#endif

// The 12 MHz crystal (ABM8-272-T3) and its load network match the Pico 2, so
// the SDK's default XOSC startup delay is kept.

// clang-format on

#endif
