
#pragma once

#include <stdint.h>

#include "types.h"

/**
 * Main configuration for the controller
 */

// The hardware version this firmware was built for. It is reported to the host
// in the INIT message so the controller knows the board's capabilities - most
// importantly, whether Dynamixel is available (HW4 and HW5) and whether PWM
// servos are (HW2-4). CC_VER4 also defines CC_VER3, so CC_VER4 must be checked
// first. CC_VER5 stands alone: HW5 is not a superset of HW3.
#if defined(CC_VER5)
#define CREATURE_HARDWARE_VERSION 5
#elif defined(CC_VER4)
#define CREATURE_HARDWARE_VERSION 4
#elif defined(CC_VER3)
#define CREATURE_HARDWARE_VERSION 3
#elif defined(CC_VER2)
#define CREATURE_HARDWARE_VERSION 2
#else
// No CC_VERx set: this is a host/unit-test build that includes config.h but
// never sends an INIT. Firmware builds always define a CC_VERx via CMake, so 0
// can never reach the wire.
#define CREATURE_HARDWARE_VERSION 0
#endif

/*
 * Board capabilities
 *
 * Code asks what the board can do through these (always 0 or 1, so test them
 * with #if) rather than testing CC_VERx directly. HW5 broke the old "each
 * version is a superset of the last" pattern, so a version number no longer
 * says what a board has.
 *
 *   HW2  PWM servos, host reset pin, UART link, SPI position sense
 *   HW3  PWM servos with per-servo power switches, host reset pin
 *   HW4  HW3 plus a Dynamixel bus
 *   HW5  Dynamixel only, powered entirely by a USB-C PD sink, EEPROM WP on a GPIO
 */

// Eight PWM servo outputs: the motor map, the PWM-wrap ISR and the
// servo-module LED chain
#if defined(CC_VER2) || defined(CC_VER3)
#define CC_HAS_PWM_SERVOS 1
#else
#define CC_HAS_PWM_SERVOS 0
#endif

// A GPIO-switched power output per PWM servo (SERVO_n_POWER_PIN)
#if defined(CC_VER3)
#define CC_HAS_SERVO_POWER_CONTROL 1
#else
#define CC_HAS_SERVO_POWER_CONTROL 0
#endif

// A half-duplex Dynamixel TTL bus
#if defined(CC_VER4) || defined(CC_VER5)
#define CC_HAS_DYNAMIXEL 1
#else
#define CC_HAS_DYNAMIXEL 0
#endif

// An input the host can raise to ask for a re-configuration
// (CONTROLLER_RESET_PIN)
#if defined(CC_VER2) || defined(CC_VER3)
#define CC_HAS_RESET_PIN 1
#else
#define CC_HAS_RESET_PIN 0
#endif

// The personality EEPROM's write-protect pin is driven by a GPIO
// (EEPROM_WP_PIN), so the firmware can write the EEPROM
#if defined(CC_VER5)
#define CC_HAS_EEPROM_WP 1
#else
#define CC_HAS_EEPROM_WP 0
#endif

// The whole board, motors included, runs from one USB-C PD sink. The motor rail
// is the PD contract voltage and can't be switched by firmware: if the firmware
// is running, the motors have power.
#if defined(CC_VER5)
#define CC_HAS_USB_PD_POWER 1
#else
#define CC_HAS_USB_PD_POWER 0
#endif

#define INIT_REQUEST_TIME_MS 1000

// Are we debugging the ADC?
#define DEBUG_ADC 0

// We always want to be at 50Hz
#define SERVO_FREQUENCY 50

// Configure the watchdog timer
#define WATCHDOG_TIMEOUT_MS 5000
#define PWM_WRAPS_PER_WATCHDOG_UPDATE 100

// Boards without PWM servos have no PWM-wrap ISR, so a hardware repeating timer
// takes its place as the watchdog feeder. It ticks at SERVO_FREQUENCY and feeds
// every PWM_WRAPS_PER_WATCHDOG_UPDATE ticks, the same cadence as the ISR, and
// goes through the same health gate.
#define WATCHDOG_FEED_TIMER_PERIOD_US (1000000 / SERVO_FREQUENCY)

// Watchdog health gate. The PWM-wrap ISR refreshes the hardware watchdog, but
// that ISR runs off the PWM hardware IRQ independent of the FreeRTOS scheduler
// - so a fully deadlocked/starved firmware still gets petted and never resets.
// When this is enabled, the ISR refreshes the watchdog ONLY if a lowest-
// priority heartbeat task has run since the last refresh, so a hung scheduler
// actually resets the board. It gates purely on scheduler liveness, never on
// host/comms activity, so a legitimately idle creature (no host, no commands)
// is NOT reset. OFF by default until soaked on hardware (including a host-
// disconnect soak and a deliberate-hang test); when 0, the refresh is
// unconditional - byte-for-byte the original behavior.
#define USE_WATCHDOG_HEALTH_GATE 0
#define WATCHDOG_HEARTBEAT_PERIOD_MS 500   // Lowest-prio liveness beat (<< pet interval)
#define WATCHDOG_HEARTBEAT_TASK_STACK 256  // Words; the task only sets a flag
#define WATCHDOG_HEARTBEAT_TASK_PRIORITY 1 // tskIDLE_PRIORITY+1: proves the scheduler isn't starved

// Light to flash when commands are being received
// #define CDC_ACTIVE_PIN                      17

// The most servos we can control
#define MAX_NUMBER_OF_SERVOS 8

// The number of steppers we can control
#define MAX_NUMBER_OF_STEPPERS 8

// Devices
#if !defined(CC_VER5) // No copper on GPIO 28 on HW5
#define POWER_PIN 28
#endif

/*
 * Power-on hours odometer
 *
 * Two lifetime counters persisted to the I2C EEPROM: total controller uptime,
 * and the time the motor power rail has been energized. They live in a
 * wear-leveled ring at the very top of the EEPROM, well clear of the
 * personality block (which is written from address 0 and is only a few dozen
 * bytes long).
 *
 * These values are hardware-version independent, so they live here outside the
 * CC_VERx guards. That also lets the host unit tests pull them in directly.
 */

// Master enable for the power-on hours odometer. On HW3/HW4 the 24FC256 WP pin
// is tied to 3V3 (active-high write-protect), so the EEPROM array is read-only
// at runtime - the 15-minute persist writes would be silently inhibited and
// UP_HRS/MTR_HRS would reset to 0 on every boot. HW5 puts WP on a GPIO
// (CC_HAS_EEPROM_WP), so the odometer runs there and nowhere else.
// The pure record logic still builds and is unit-tested regardless of this
// switch; this only gates the runtime feature (boot restore, persist timer,
// motor sampling, and the UP_HRS/MTR_HRS STATS fields).
#if CC_HAS_EEPROM_WP
#define USE_POWER_HOURS 1
#else
#define USE_POWER_HOURS 0
#endif

#define EEPROM_TOTAL_SIZE 32768      // 24C256-class part: 32 KB
#define EEPROM_HOURS_REGION_SIZE 256 // Bytes reserved at the top
#define EEPROM_HOURS_REGION_ADDR (EEPROM_TOTAL_SIZE - EEPROM_HOURS_REGION_SIZE)
#define EEPROM_HOURS_SLOT_SIZE 16 // One record; fits within a page
#define EEPROM_HOURS_SLOT_COUNT (EEPROM_HOURS_REGION_SIZE / EEPROM_HOURS_SLOT_SIZE)
#define EEPROM_HOURS_MAGIC 0x4852                         // 'H','R' - an hours record
#define EEPROM_HOURS_PERSIST_INTERVAL_MS (15 * 60 * 1000) // Persist every 15 minutes
#define EEPROM_WRITE_CYCLE_MS 10                          // EEPROM internal write-cycle wait

// Boards with a GPIO-driven WP pin hold WP low until the EEPROM has finished its
// internal write cycle, found by ack polling: the chip doesn't acknowledge its
// address while it is busy. The 24FC256's write cycle is 5 ms at most.
#define EEPROM_ACK_POLL_INTERVAL_US 100
#define EEPROM_ACK_POLL_TIMEOUT_US 10000

// The motor power rail is considered "on" once the incoming-motor-power
// PAC1954 channel reads above this many volts.
#define MOTOR_POWER_ON_VOLTAGE_THRESHOLD 3.0f

// Edge-detection thresholds for the incoming-motor-power rail being cut and
// restored (e.g. a smart plug powering the motors off while the board stays up
// over USB). The rail is treated as lost once it drops near zero and restored
// once it climbs back up. The restore threshold sits a little below 5V because
// some motors run on a 5V rail that can sag slightly. The gap between the two
// provides hysteresis so a noisy reading near the boundary does not trigger
// repeated re-inits.
#define MOTOR_POWER_RAIL_LOST_VOLTAGE 2.0f
#define MOTOR_POWER_RAIL_RESTORED_VOLTAGE 4.5f

/*
 * EEPROM Config
 */

#ifdef CC_VER3

#define USE_EEPROM 1

// Define the EEPROM page size (check the EEPROM's datasheet)
#define EEPROM_PAGE_SIZE 64

#define EEPROM_SDA_PIN 4
#define EEPROM_SCL_PIN 5
#define EEPROM_I2C_BUS i2c0
#define EEPROM_I2C_ADDR 0x50

// The NeoPixel status lights
#define STATUS_LIGHTS_TIME_MS 20
#define STATUS_LIGHTS_PIO pio1

#define STATUS_LIGHTS_LOGIC_BOARD_PIN 30
#define STATUS_LIGHTS_LOGIC_BOARD_IS_RGBW false

// Max brightness of the lights on the servo modules. Max is 255.
#define STATUS_LIGHTS_SERVOS_BRIGHTNESS 64

#define STATUS_LIGHTS_SERVOS_PIN 31
#define STATUS_LIGHTS_SERVOS_IS_RGBW false

#define USB_MOUNTED_LED_PIN 32

#define SENSOR_I2C_TIMER_TIME_MS 200

#endif

#ifdef CC_VER5

/*
 * HW5: the Smart Controller, rev E (RP2350A)
 *
 * GPIO map (everything else has no copper):
 *    0 / 1   UART0 debug console on JP1 (set in boards/creature_controller_hw5.h)
 *    4 / 5   I2C0: PAC1954 0x10, MCP9808 0x18, 24FC256 personality EEPROM 0x50
 *    8       EEPROM WP (10k pull-up: write-protected unless driven low)
 *   12       Dynamixel status pixels, 8 x WS2812
 *   13       D4, the white "USB" LED
 *   15       Status pixels S0-S3, 4 x WS2812
 *   19       Pendant pixels (J_PENDANT pin 2, through 330R)
 *   22       Dynamixel data (J2 pin 3)
 */

#define USE_EEPROM 1

// Define the EEPROM page size (check the EEPROM's datasheet)
#define EEPROM_PAGE_SIZE 64

#define EEPROM_SDA_PIN 4
#define EEPROM_SCL_PIN 5
#define EEPROM_I2C_BUS i2c0
#define EEPROM_I2C_ADDR 0x50

// Write-protect for the whole array while high. A 10k pull-up holds it high
// through reset; the firmware drives it high at boot and low only for writes.
#define EEPROM_WP_PIN 8

// The NeoPixel status lights. The Dynamixel bus owns pio1.
#define STATUS_LIGHTS_TIME_MS 20
#define STATUS_LIGHTS_PIO pio0

// S0-S3, a 2 x 2 block left of the USB-C connector: S0 firmware state, S1
// running, S2 USB, S3 UART
#define STATUS_LIGHTS_LOGIC_BOARD_PIN 15
#define STATUS_LIGHTS_LOGIC_BOARD_IS_RGBW false

// Pendant connector (J_PENDANT: 1 GND, 2 data, 3 logic 5 V). Not driven yet:
// what goes on it, and how many pixels, is still open.
#define STATUS_LIGHTS_PENDANT_PIN 19

#define USB_MOUNTED_LED_PIN 13

#define SENSOR_I2C_TIMER_TIME_MS 200

#endif

#if CC_HAS_DYNAMIXEL

// Dynamixel bus configuration
#define DXL_DATA_PIN 22
#define DXL_PIO pio1
#define DXL_BAUD_RATE 1000000
#define MAX_DYNAMIXEL_SERVOS 16

// Maximum profile velocity for XL-330 (~267 units, each unit = 0.229 RPM)
#define DXL_MAX_PROFILE_VELOCITY 267

// Move status lights to pio0 (pio1 now used by Dynamixel)
#undef STATUS_LIGHTS_PIO
#define STATUS_LIGHTS_PIO pio0

// Dynamixel sensor reporting interval (every 10 frames = 200ms at 50Hz)
#define DXL_SENSOR_REPORT_INTERVAL_FRAMES 10

// Reporting interval while the motor rail is down. Nothing can change until
// power comes back, so the report only needs to be often enough that the
// controller knows the servos are still offline (50 frames = 1s at 50Hz).
#define DXL_SENSOR_REPORT_OFFLINE_INTERVAL_FRAMES 50

// Release Dynamixel torque when no POS frame has arrived for this long while
// the controller is still connected, as when it hangs with the port open. A
// disconnect already releases torque. Torque comes back with the next frame.
// The controller streams at 50 Hz, so this is 100 missed frames.
#define DXL_FRAME_TIMEOUT_MS 2000

// Longest a single DSENSE servo token can be, used to stop building the message
// before the buffer runs out: "\tD255 999.9 -32768 65535 -2147483648 0"
#define DXL_SENSOR_REPORT_TOKEN_MAX 45

// How often to log the running DSENSE delivery counts. A stalled telemetry path
// is otherwise invisible from this end — the reads and the sends both fail
// quietly — so report the tally periodically (1000 frames = 20s at 50Hz).
#define DXL_SENSOR_REPORT_STATS_INTERVAL_FRAMES 1000

// Dynamixel controller task priority (same as control task)
#define DXL_TASK_PRIORITY 2

// Dynamixel controller task stack size
#define DXL_TASK_STACK_SIZE 1024

// A servo that has just had its power restored may not answer the first write
// while it is still booting. Retry register writes this many times before
// giving up, pausing between attempts to let the servo finish coming up.
#define DXL_WRITE_MAX_ATTEMPTS 3
#define DXL_WRITE_RETRY_DELAY_MS 20

// Dynamixel status LED chain (one WS2812 per smart servo slot, ordered by ID)
#ifdef CC_VER5
// A 2 x 4 block in the lower-left corner: DXL0-3 bottom to top in the right
// column, DXL4-7 bottom to top in the left column
#define STATUS_LIGHTS_DYNAMIXEL_PIN 12
#else
#define STATUS_LIGHTS_DYNAMIXEL_PIN 34

// GPIO 34 is outside the default 0-31 PIO window, so the status-light PIO is
// moved to the 16-47 window (RP2350B only)
#define STATUS_LIGHTS_PIO_GPIO_BASE 16
#endif
#define STATUS_LIGHTS_DYNAMIXEL_COUNT 8
#define STATUS_LIGHTS_DYNAMIXEL_IS_RGBW false
#define STATUS_LIGHTS_DYNAMIXEL_BRIGHTNESS 64

#endif

#ifdef CC_VER2

#define USE_EEPROM 0

// Define the EEPROM page size (check the EEPROM's datasheet)
#define EEPROM_PAGE_SIZE 64

#define EEPROM_SDA_PIN 2
#define EEPROM_SCL_PIN 3
#define EEPROM_I2C_BUS i2c1
#define EEPROM_I2C_ADDR 0x50

// The NeoPixel status lights
#define STATUS_LIGHTS_TIME_MS 20
#define STATUS_LIGHTS_PIO pio1

#define STATUS_LIGHTS_LOGIC_BOARD_PIN 17
#define STATUS_LIGHTS_LOGIC_BOARD_IS_RGBW false

// Max brightness of the lights on the servo modules. Max is 255.
#define STATUS_LIGHTS_SERVOS_BRIGHTNESS 64

#define STATUS_LIGHTS_SERVOS_PIN 14
#define STATUS_LIGHTS_SERVOS_IS_RGBW false

#define USB_MOUNTED_LED_PIN 15

#endif

// How many frames do we have to go before we decide there's no IO
#define STATUS_LIGHTS_IO_RESPONSIVENESS 25

// How many frames should we wait to turn off a motor's light?
#define STATUS_LIGHTS_MOTOR_OFF_FRAMES 100

#define STATUS_LIGHTS_SYSTEM_STATE_STATUS_BRIGHTNESS 0.1
#define STATUS_LIGHTS_RUNNING_BRIGHTNESS 0.1
#define STATUS_LIGHTS_RUNNING_FRAME_CHANGE 100

#define IO_LIGHT_COLOR_CYCLE_SPEED 2.3

/*
 * Steppers are currently totally disabled. Don't turn these back on without a
 * lot of thought, because I stole the pins for SPI.
 */

// Stepper
// #define STEPPER_LOOP_PERIOD_IN_US   1000        // The A3967 wants 1us pluses
// at a min
//
// #define STEPPER_MUX_BITS            3
// #define STEPPER_STEP_PIN            26
// #define STEPPER_DIR_PIN             27
// #define STEPPER_MS1_PIN             16
// #define STEPPER_MS2_PIN             17
// #define STEPPER_A0_PIN              18
// #define STEPPER_A1_PIN              19
// #define STEPPER_A2_PIN              20
// #define STEPPER_LATCH_PIN           21
// #define STEPPER_SLEEP_PIN           4
// #define STEPPER_END_S_LOW_PIN       14
// #define STEPPER_END_S_HIGH_PIN      15
// #define STEPPER_FAULT_PIN           13

/*
 * Microstepping configuration
 *
 * Look at the datasheet for the stepper driver currently in use to
 * know how to set this!
 *
 */
// #define STEPPER_MICROSTEP_MAX       8           // "8" means 1/8th step
// #define STEPPER_SPEED_0_MICROSTEPS  8           // At full speed, each step
// is 8 microsteps #define STEPPER_SPEED_1_MICROSTEPS  4           // ...4
// microsteps #define STEPPER_SPEED_2_MICROSTEPS  2           // ...2 microsteps
// #define STEPPER_SPEED_3_MICROSTEPS  1

#define USE_STEPPERS 0

/*
 * Logging Config now lives in src/logging/logging_config.h (the single source
 * of truth, included via logging.h), so it is no longer duplicated here.
 */

/*
 * Message Processor Config
 */
#define INCOMING_MESSAGE_QUEUE_LENGTH 5
// Must hold the largest line the host can send. The biggest is a CONFIG: one
// SERVO/DYNAMIXEL token per servo on a module plus the trailing "\tCS nnnnn".
// A full 8-servo module of DYNAMIXEL tokens is ~223 bytes, and 5 servos already
// hit the old 128-byte limit exactly (one byte short once the checksum and null
// were counted), which truncated the checksum digit and produced a guaranteed
// mismatch. 256 leaves comfortable headroom; over-length lines are now dropped
// cleanly (see usb_serial.c / uart_serial.c) rather than enqueued truncated.
#define INCOMING_MESSAGE_MAX_LENGTH 256

#define OUTGOING_MESSAGE_QUEUE_LENGTH 15
#define OUTGOING_MESSAGE_MAX_LENGTH 384

/*
 * USB Serial Config
 */
#define USB_SERIAL_INCOMING_QUEUE_LENGTH 5
// Kept equal to INCOMING_MESSAGE_MAX_LENGTH (enforced by a _Static_assert in
// message_processor.c). See the note there for the sizing rationale.
#define USB_SERIAL_INCOMING_MESSAGE_MAX_LENGTH 256

// Max bytes drained from the CDC RX FIFO per chunk. Bounds the inbound
// callback's stack usage (it runs in the timer daemon) - never use a
// FIFO-sized VLA there.
#define USB_SERIAL_RX_CHUNK 64

#define USB_SERIAL_OUTGOING_QUEUE_LENGTH 15
#define USB_SERIAL_OUTGOING_MESSAGE_MAX_LENGTH 384

// TinyUSB is built CFG_TUSB_OS=OPT_OS_NONE, which is only safe when a SINGLE
// context drives the device stack and all CDC writes. usb_device_task owns
// every tud_* call: it pumps tud_task() and drains the outgoing queue itself.
// No mutex, no timers, no second context - so no FIFO/endpoint race.
#define USB_DEVICE_TASK_STACK_SIZE 2048 // Words; covers tud_task() + a tx slot
#define USB_DEVICE_TASK_PRIORITY 4      // Above workers(1)/control(2); it yields every loop
#define USB_DEVICE_TASK_POLL_MS 1       // tud_task() cadence (matches the old 1 ms timer)
#define USB_CDC_CONNECTION_CHECK_MS 100 // CDC connect/disconnect poll cadence
#define USB_TX_BURST_MAX 8              // Max queued messages drained per task tick
#define USB_TX_STALL_LIMIT 200          // Ticks one message may make zero progress before it's dropped

/*
 * FreeRTOS task priority map (configMAX_PRIORITIES = 32)
 *
 *   31  timer daemon (configTIMER_TASK_PRIORITY) - sensors, stats, odometer
 *    5  INCOMING_RX_TASK_PRIORITY - the inbound parse chain (see below)
 *    4  USB_DEVICE_TASK_PRIORITY  - tud_task() + CDC TX
 *    2  DXL_TASK_PRIORITY         - Dynamixel 50 Hz sync (CC_VER4)
 *    1  everything else           - logging, outbound telemetry, status LEDs
 *
 * The standard-servo real-time path has NO control task: the PWM-wrap ISR
 * consumes motor_map[].requested_position directly, and that field is written
 * by processMessage() running in the inbound chain
 * (incoming_usb_serial_reader_task -> incoming_message_processor_task).
 * Receiving and parsing host position commands every 20 ms is the most
 * latency-critical thing this firmware does, so that chain runs just above the
 * USB task - a freshly received line is parsed immediately rather than behind
 * the USB task's telemetry-TX tail or the dxl task. It is safe: the chain
 * blocks on its queues when idle (cannot starve lower tasks), and the only
 * shared lock (motor_map_mutex) is a priority-inheriting FreeRTOS mutex with
 * short critical sections. Servo output timing is a hardware ISR and is
 * unaffected by task priority regardless.
 */
#define INCOMING_RX_TASK_PRIORITY 5

/*
 * UART Serial Config
 */
#define UART_SERIAL_INCOMING_QUEUE_LENGTH 5
// Match the USB incoming size; same CONFIG-line sizing rationale applies.
#define UART_SERIAL_INCOMING_MESSAGE_MAX_LENGTH 256

#define UART_SERIAL_OUTGOING_QUEUE_LENGTH 15
#define UART_SERIAL_OUTGOING_MESSAGE_MAX_LENGTH 255

#ifdef CC_VER2
#define UART_DEVICE_NAME uart1
#define UART_RX_PIN 5
#define UART_TX_PIN 4
#define UART_BAUD_RATE 115200
#endif

// Used by the controller to signal that we need to reset
#if CC_HAS_RESET_PIN
#define CONTROLLER_RESET_PIN 23
#define CONTROLLER_RESET_SIGNAL_PERIOD_MS 250
#endif

//
// Should we use the sensors?
//
//  If the sensors are enabled, but not connected, there's going to be an
//  assertion that gets thrown. This is entirely on purpose; if a board is
//  supposed to have sensors, but doesn't, we want to know about it.
//
//  If sensors are disabled, a warning will be generated at startup, and the
//  binary will be marked as not having sensors enabled. (so it can be read in
//  picotool)
//
#define USE_SENSORS 1

// How often should we report sensor data?
#define SENSOR_REPORT_INTERVAL_MS 1000

/*
 * I2C Config
 */
#ifdef CC_VER2
#define SENSORS_I2C_BUS i2c1
#define SENSORS_I2C_FREQ 400000
#define SENSORS_I2C_SDA_PIN 2
#define SENSORS_I2C_SCL_PIN 3

#define SENSORS_SPI_BUS spi0
#define SENSORS_SPI_FREQ (1000 * 750)
#define SENSORS_SPI_SCK_PIN 18
#define SENSORS_SPI_TX_PIN 19
#define SENSORS_SPI_RX_PIN 20
#define SENSORS_SPI_CS_PIN 21

// The smaller the number, the more often we log
#define SENSORS_SPI_LOG_CYCLES 2048

#define SENSOR_I2C_TIMER_TIME_MS 200
#define SENSOR_SPI_TIMER_TIME_MS 50

#endif

#ifdef CC_VER3

#define SENSORS_I2C_BUS i2c0
#define SENSORS_I2C_FREQ 400000
#define SENSORS_I2C_SDA_PIN 4
#define SENSORS_I2C_SCL_PIN 5

#define I2C_DEVICE_MCP9808 0x18
#define I2C_DEVICE_MCP9808_PRODUCT_ID 0x400 // This is used to make sure we're talking to the right device

#define I2C_PAC1954_PRODUCT_ID 0x7B // This is used to make sure we're talking to the right device

#define I2C_BOARD_PAC1954 0x10

#ifdef CC_VER4
// HW4 moved VBUS sensing from SENSE1 (channel 0) to SENSE4 (channel 3) on the
// board PAC1954. SENSE1 is left unconnected; its slot is read each cycle but
// the data is meaningless.
#define I2C_PAC1954_SENSOR_COUNT 4
#define I2C_BOARD_PAC1954_SENSOR_COUNT 4

#define INCOMING_MOTOR_POWER_SENSOR_SLOT 1
#define V3v3_SENSOR_SLOT 2
#define VBUS_SENSOR_SLOT 3
#else
#define I2C_PAC1954_SENSOR_COUNT 3
#define I2C_BOARD_PAC1954_SENSOR_COUNT 3

#define VBUS_SENSOR_SLOT 0
#define INCOMING_MOTOR_POWER_SENSOR_SLOT 1
#define V3v3_SENSOR_SLOT 2
#endif

#endif

#ifdef CC_VER5

#define SENSORS_I2C_BUS i2c0
#define SENSORS_I2C_FREQ 400000
#define SENSORS_I2C_SDA_PIN 4
#define SENSORS_I2C_SCL_PIN 5

#define I2C_DEVICE_MCP9808 0x18
#define I2C_DEVICE_MCP9808_PRODUCT_ID 0x400 // This is used to make sure we're talking to the right device

#define I2C_PAC1954_PRODUCT_ID 0x7B // This is used to make sure we're talking to the right device

#define I2C_BOARD_PAC1954 0x10

// All four PAC1954 channels are used on HW5:
//   SENSE1  USB-C input, the whole board's draw (the PD contract voltage)
//   SENSE2  motor rail to J2 (the PD contract voltage, always on)
//   SENSE3  3V3
//   SENSE4  logic 5 V ("VBUS": pixels, pendant, the 3V3 LDO)
#define I2C_PAC1954_SENSOR_COUNT 4
#define I2C_BOARD_PAC1954_SENSOR_COUNT 4

#define USB_IN_SENSOR_SLOT 0
#define INCOMING_MOTOR_POWER_SENSOR_SLOT 1
#define V3v3_SENSOR_SLOT 2
#define VBUS_SENSOR_SLOT 3

// Every shunt is a 4 mOhm part, and the PAC1954 driver's current and power
// full scale assume exactly that. The motor rail, 3V3 and logic 5 V channels
// aren't Kelvin connected, so their copper adds resistance. Readings are scaled
// by nominal / effective; values are in micro-ohms, one per slot.
//
// Calibrated on rev E board 1 on 2026-12-08 with pac-cal (src/pac_cal), which
// steps one load at a time and compares the change on each channel with the
// near-Kelvin USB-C input, so offsets cancel:
// - Logic 5 V, pixel load: 18060 (pixel steps of 18017 and 18106).
// - 3V3: 53000 (CPU load step), within 2% of the copper model.
// - USB-C in and the motor rail: the copper model at the measured copper
//   factor, k = 1.657 (4010 and 4278).
//
// The logic 5 V shunt isn't Kelvin connected, and its sense tap sits on the
// copper that feeds the pixels, so pixel current crosses more copper than the
// 3V3 regulator's input current does. The regulator's share sees the lower
// value below; sensor.c splits the reading using the 3V3 channel.
#define I2C_BOARD_PAC1954_NOMINAL_SHUNT_MICRO_OHMS 4000.0f
#define I2C_BOARD_PAC1954_EFFECTIVE_SHUNT_MICRO_OHMS {4010.0f, 4278.0f, 53000.0f, 18060.0f}
#define I2C_BOARD_PAC1954_VBUS_LDO_SHUNT_MICRO_OHMS 16750.0f

// Sense-voltage offset per slot, in micro-volts, subtracted before the shunt
// correction (readings clamp at zero). Rev E board 1, 2026-12-08: about 12 uV
// on every channel, judged from the motor rail (which carries only its LED)
// and an inline FNB58 on the USB-C input. It wanders by about +/-7 uV over
// minutes, so idle readings carry about +/-1.7 mA of uncertainty on USB-C in
// and the motor rail, 0.4 mA on logic 5 V and 0.15 mA on 3V3. There is no
// state in which a channel is known to carry no current, so it can't be
// zeroed in the field.
#define I2C_BOARD_PAC1954_VSENSE_OFFSET_MICRO_VOLTS {12.0f, 12.0f, 12.0f, 12.0f}

/*
 * USB-C PD
 *
 * A TPS25730AD sink, configured only by straps. Two jumpers choose the request:
 * both on 1-2 asks for 5 V, both on 2-3 asks for exactly 12 V (no fallback), and
 * 3 A is the most either contract allows. Nothing on the PD chip reaches the
 * RP2350, so the contract is read from the USB-C input voltage.
 */

// Above this, the board is running on a 12 V contract; below it, 5 V
#define USB_PD_12V_CONTRACT_MIN_VOLTAGE 9.0f

// Below this the USB-C input reading isn't a contract at all (the PAC1954 has
// not produced a first sample yet)
#define USB_PD_CONTRACT_MIN_VOLTAGE 3.0f

// Warn once the board's total draw passes this, close to the 3 A contract
#define USB_PD_CURRENT_WARNING_AMPS 2.7f

// Don't repeat the over-current warning more often than this
#define USB_PD_CURRENT_WARNING_INTERVAL_MS 10000

#endif

#ifdef CC_VER2

// Various I2C devices
#define I2C_DEVICE_MCP9808 0x18
#define I2C_DEVICE_MCP9808_PRODUCT_ID 0x400 // This is used to make sure we're talking to the right device

#define I2C_PAC1954_SENSOR_COUNT 12
#define I2C_PAC1954_PRODUCT_ID 0x7B // This is used to make sure we're talking to the right device

#define I2C_MOTOR0_PAC1954 0x10
#define I2C_MOTOR0_PAC1954_SENSOR_COUNT 4

#define I2C_MOTOR1_PAC1954 0x11
#define I2C_MOTOR1_PAC1954_SENSOR_COUNT 4

#define I2C_BOARD_PAC1954 0x12
#define I2C_BOARD_PAC1954_SENSOR_COUNT 4

#define V5_SENSOR_SLOT 8
#define VBUS_SENSOR_SLOT 9
#define INCOMING_MOTOR_POWER_SENSOR_SLOT 10
#define V3v3_SENSOR_SLOT 11

#endif

/**
 * Analog Read Filter
 *
 * From the code:
 *
 *    SnapMultiplier is a value from 0 to 1 that controls the amount of easing.
 * Increase this to lessen the amount of easing (such as 0.1) and make the
 * responsive values more responsive, but doing so may cause more noise to seep
 * through when sleep is not enabled.
 */
#define ANALOG_READ_FILTER_SNAP_VALUE 0.1

/**
 * How much change do we need on the analog input to wake up the reader?
 */
#define ANALOG_READ_FILTER_ACTIVITY_THRESHOLD 20.0

/**
 * Should we use the edge snap feature?
 */
#define ANALOG_READ_FILTER_EDGE_SNAP_ENABLE 1

/*
 * Servo <-> GPIO Pin Mappings
 */
#ifdef CC_VER2
#define SERVO_0_GPIO_PIN 6  // Pin 9,  PWM  3A
#define SERVO_1_GPIO_PIN 7  // Pin 10, PWM  3B
#define SERVO_2_GPIO_PIN 8  // Pin 11, PWM  4A
#define SERVO_3_GPIO_PIN 9  // Pin 12, PWM  4B
#define SERVO_4_GPIO_PIN 10 // Pin 14, PWM  5A
#define SERVO_5_GPIO_PIN 11 // Pin 15, PWM  5B
#define SERVO_6_GPIO_PIN 12 // Pin 16, PWM  6A
#define SERVO_7_GPIO_PIN 13 // Pin 17, PWM  6B

// V2 doesn't have power control pins for the servos, so we just set them to 0
#define SERVO_0_POWER_PIN 0
#define SERVO_1_POWER_PIN 0
#define SERVO_2_POWER_PIN 0
#define SERVO_3_POWER_PIN 0
#define SERVO_4_POWER_PIN 0
#define SERVO_5_POWER_PIN 0
#define SERVO_6_POWER_PIN 0
#define SERVO_7_POWER_PIN 0

#endif
#ifdef CC_VER3
#define SERVO_0_GPIO_PIN 13
#define SERVO_1_GPIO_PIN 12
#define SERVO_2_GPIO_PIN 11
#define SERVO_3_GPIO_PIN 10
#define SERVO_4_GPIO_PIN 9
#define SERVO_5_GPIO_PIN 8
#define SERVO_6_GPIO_PIN 7
#define SERVO_7_GPIO_PIN 6

#define SERVO_0_POWER_PIN 21
#define SERVO_1_POWER_PIN 20
#define SERVO_2_POWER_PIN 19
#define SERVO_3_POWER_PIN 18
#define SERVO_4_POWER_PIN 17
#define SERVO_5_POWER_PIN 16
#define SERVO_6_POWER_PIN 15
#define SERVO_7_POWER_PIN 14

#endif

#define DEBUG_CREATURE_POSITIONING 0
