
#pragma once

#define INCOMING_BUFFER_SIZE (32 * 1024) // 32KB
#define VERIFY_BUFFER_SIZE (32 * 1024)   // 32KB

// The incoming buffer keeps one byte for a null terminator, so the largest
// image that L will accept is one byte smaller than the buffer.
#define MAX_PROGRAM_SIZE (INCOMING_BUFFER_SIZE - 1)

#define INCOMING_REQUEST_BUFFER_SIZE 64
#define OUTGOING_RESPONSE_BUFFER_SIZE 128

// Discards the pending request and the loaded image while idle
#define ASCII_ESCAPE 0x1B

#define CDC_MOUNTED_LED_PIN 16
#define INCOMING_LED_PIN 17
#define OUTGOING_LED_PIN 18

#define WATCHDOG_TIMER_PERIOD_MS 1000
#define WATCHDOG_TIMEOUT_MS 5000
