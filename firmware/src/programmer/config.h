
#pragma once


#define INCOMING_BUFFER_SIZE            (32 * 1024)     // 32KB
#define VERIFY_BUFFER_SIZE              (32 * 1024)     // 32KB


#define INCOMING_REQUEST_BUFFER_SIZE    64
#define OUTGOING_RESPONSE_BUFFER_SIZE   128

#define CDC_MOUNTED_LED_PIN             16
#define INCOMING_LED_PIN                17
#define OUTGOING_LED_PIN                18

#define WATCHDOG_TIMER_PERIOD_MS        1000
#define WATCHDOG_TIMEOUT_MS             5000

// How often the idle shell task wakes up to log that it's alive
#define SHELL_IDLE_WAKE_MS              5000

/*
 * EEPROM dump ('D' command)
 *
 * The shell task reads the EEPROM and formats hex lines into an output queue.
 * The USB timer callback (the only context that touches TinyUSB) drains that
 * queue into the CDC FIFO as space allows. TinyUSB is built OPT_OS_NONE, so
 * CDC must never be written from the shell task directly.
 */
#define DUMP_BYTES_PER_LINE             32
#define DUMP_LINE_BUFFER_SIZE           OUTGOING_RESPONSE_BUFFER_SIZE
#define DUMP_OUTPUT_QUEUE_LENGTH        16
#define DUMP_QUEUE_SEND_TIMEOUT_MS      2000    // Give up if the host stops reading for this long
#define DUMP_I2C_TIMEOUT_US             50000   // Per I2C transaction; a stuck bus fails instead of hanging
