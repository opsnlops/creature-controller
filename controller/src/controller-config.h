#pragma once

#include <cstdint>

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

/**
 * Main configuration for the controller
 */

// Infinite loop macro
#define EVER                                                                                                           \
    ;                                                                                                                  \
    ;

#define BAUD_RATE B115200

/*
 * Serial Port Monitor Configuration
 */
#define SERIAL_PORT_CHECK_INTERVAL_MS 5000    // Check every 5 seconds
#define SERIAL_PORT_MAX_RECONNECT_ATTEMPTS 10 // Maximum number of reconnect attempts
#define SERIAL_PORT_RECONNECT_DELAY_MS 2000   // Wait 2 seconds between reconnect attempts

// How long a single message may stall on a full serial buffer before the link is
// considered failed. The port is non-blocking, so short stalls are normal.
#define SERIAL_WRITE_TIMEOUT_MS 2000

// The most messages allowed to wait for a serial writer, about 2.5 seconds of
// frames at 50Hz. Older position frames are worthless once a newer one exists.
#define SERIAL_OUTGOING_QUEUE_MAX_MESSAGES 128

// How long a ready module may go without answering a ping. Pings go out every
// PING_SECONDS, so this allows for several missed replies.
#define PONG_TIMEOUT_SECONDS 20

// How long the E1.31 client waits for a packet before checking whether it's been
// asked to stop. Keeps shutdown quick when nobody is sending DMX.
#define E131_RECEIVE_TIMEOUT_MS 200

// The most servos we can control
#define MAX_NUMBER_OF_SERVOS 8

// The number of steppers we can control
#define MAX_NUMBER_OF_STEPPERS 8

// Logging levels
#define CONTROLLER_LOG_LEVEL "spdlog::level::trace"
#define RP2040_LOG_LEVEL "spdlog::level::trace"

/*
 * Control loop reporting, counted in frames. The frame count is valuable when
 * something is wrong, so the fine-grained line stays available at debug; a
 * healthy run only needs the occasional summary at info.
 *
 * At the usual 50Hz these work out to roughly 2 seconds and 60 seconds.
 */
#define CONTROLLER_FRAME_LOG_INTERVAL 100
#define CONTROLLER_FRAME_SUMMARY_INTERVAL 3000

// Firmware/protocol versions this controller can talk to. A HW3 board reports
// version 3 (standard servos only); a HW4 board reports 4 (standard servos and
// Dynamixel); a HW5 board reports 5 (Dynamixel only, powered by USB-C PD). A
// single controller binary supports all of them, so it accepts the whole range.
#define MIN_SUPPORTED_FIRMWARE_VERSION 3
#define MAX_SUPPORTED_FIRMWARE_VERSION 5

// Dynamixel servo support was introduced in firmware version 4. A configuration
// that contains Dynamixel motors cannot run on older (HW3) firmware.
#define DYNAMIXEL_MIN_FIRMWARE_VERSION 4

// The last firmware version whose board has standard (PWM) servo outputs. HW5
// (version 5) has none, so a configuration with standard servos can't run there.
#define STANDARD_SERVO_MAX_FIRMWARE_VERSION 4

// Stepper
#define STEPPER_LOOP_PERIOD_IN_US 1000 // The A3967 wants 1us pluses at a min

#define STEPPER_MUX_BITS 3
#define STEPPER_STEP_PIN 26
#define STEPPER_DIR_PIN 27
#define STEPPER_MS1_PIN 16
#define STEPPER_MS2_PIN 17
#define STEPPER_A0_PIN 18
#define STEPPER_A1_PIN 19
#define STEPPER_A2_PIN 20
#define STEPPER_LATCH_PIN 21
#define STEPPER_SLEEP_PIN 4
#define STEPPER_END_S_LOW_PIN 14
#define STEPPER_END_S_HIGH_PIN 15
#define STEPPER_FAULT_PIN 13

/*
 * Microstepping configuration
 *
 * Look at the datasheet for the stepper driver currently in use to
 * know how to set this!
 *
 */
#define STEPPER_MICROSTEP_MAX 8      // "8" means 1/8th step
#define STEPPER_SPEED_0_MICROSTEPS 8 // At full speed, each step is 8 microsteps
#define STEPPER_SPEED_1_MICROSTEPS 4 //                          ...4 microsteps
#define STEPPER_SPEED_2_MICROSTEPS 2 //                          ...2 microsteps
#define STEPPER_SPEED_3_MICROSTEPS 1

#define USE_STEPPERS 1

#define DEFAULT_NETWORK_DEVICE_IP_ADDRESS "10.1.1.1"
#define DEFAULT_NETWORK_INTERFACE_NAME "eth0"
#define DEFAULT_UNIVERSE 3000

/**
 * These allow more than one creature to be controlled on the same
 * DMX universe!
 *
 * Everything is defined as an offset from the base. The values are
 * DMX_BASE_CHANNEL + the offset for the desired value.
 */
#define DMX_E_STOP_CHANNEL_OFFSET 0
#define DMX_NUMBER_OF_CHANNELS 13

/*
 * Position bounds
 */
#define MIN_POSITION 0
#define MAX_POSITION 1023
#define DEFAULT_POSITION 512

/*
 * Servo <-> GPIO Pin Mappings
 */
#define SERVO_0_GPIO_PIN 6  // Pin 9,  PMW  3A
#define SERVO_1_GPIO_PIN 7  // Pin 10, PWM  3B
#define SERVO_2_GPIO_PIN 8  // Pin 11, PWM  4A
#define SERVO_3_GPIO_PIN 9  // Pin 12, PWM  4B
#define SERVO_4_GPIO_PIN 10 // Pin 14, PWM  5A
#define SERVO_5_GPIO_PIN 11 // Pin 15, PWM  5B
#define SERVO_6_GPIO_PIN 12 // Pin 16, PWM  6A
#define SERVO_7_GPIO_PIN 13 // Pin 17, PWM  6B

// Maximum profile velocity for Dynamixel XL-330 (~267 units, each unit = 0.229 RPM)
#define DXL_MAX_PROFILE_VELOCITY 267

#define DEBUG_CREATURE_POSITIONING 0
#define DEBUG_MESSAGE_PROCESSING 0
#define DEBUG_CREATURE_WORKER_LOOP 0
