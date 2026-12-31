
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <FreeRTOS.h>
#include <queue.h>
#include <task.h>

#include <hardware/gpio.h>
#include <hardware/watchdog.h>

// TinyUSB
#include "tusb.h"

#include "config.h"
#include "controller/config.h"
#include "i2c_programmer.h"
#include "logging/logging.h"
#include "shell.h"
#include "types.h"
#include "usb.h"
#include "version.h"
#include "watchdog/watchdog.h"

TaskHandle_t shell_task_handle = NULL;

extern volatile size_t xFreeHeapSpace;

extern u8 *incoming_data_buffer;
extern u32 incomingBufferIndex;

extern u8 *request_buffer;
extern u32 requestBufferIndex;

extern enum ProgrammerState programmer_state;
extern u32 program_size;

// Notification bits sent to the shell task
#define SHELL_NOTIFY_DUMP (1UL << 0)
#define SHELL_NOTIFY_ABORT (1UL << 1)

// Dump output, drained into CDC by shell_drain_output() from the USB timer
// (created once, on the first connection, and kept for the life of the firmware)
static QueueHandle_t dump_output_queue = NULL;

// The requested dump range. Written before the shell task is notified.
static u16 dump_start = 0;
static u32 dump_length = 0;

static void dump_eeprom(void);
static bool parse_dump_range(const char *args, u16 *start, u32 *length, char *error, size_t error_len);

void handle_shell_command(u8 *buffer) {

    debug("handling command: %s", buffer);

    u8 command = buffer[0];

    switch (command) {

    case 'B':
        info("burning the EEPROM...");

        if (program_size == 0) {
            warning("No data to burn!");
            send_response("ERR No data to burn!");
            reset_request_buffer();
            break;
        }

        if (write_incoming_buffer_to_eeprom()) {
            send_response("OK");
        } else {
            send_response("ERR Image would overwrite reserved hours region");
        }
        reset_request_buffer();
        break;

    case 'V':
        info("verifying the EEPROM...");

        if (program_size == 0) {
            warning("No data to verify!");
            send_response("ERR No data to verify!");
            reset_request_buffer();
            break;
        }

        char result[100];

        verify_eeprom_data(PROGRAMMER_I2C_BUS, PROGRAMMER_I2C_ADDR, incoming_data_buffer, program_size, result,
                           sizeof(result));
        reset_request_buffer();
        send_response(result);
        break;

    case 'H':
        info("help command");
        const char *help_text0 =
            "\nI - Info in machine-readable format\nB - Burn\nV - Verify\nP - Print incoming data buffer";
        const char *help_text1 = "R - Reboot\nL##### - Load # bytes\n<ESC> - Reset Request Buffer\nH - Help";
        const char *help_text2 = "D[start[,length]] - Dump EEPROM as hex (whole chip by default, <ESC> aborts)";
        send_response(help_text0);
        send_response(help_text1);
        send_response(help_text2);

        char help_buffer[OUTGOING_RESPONSE_BUFFER_SIZE];

        memset(help_buffer, '\0', OUTGOING_RESPONSE_BUFFER_SIZE);
        snprintf(help_buffer, OUTGOING_RESPONSE_BUFFER_SIZE, "\nFree heap: %u bytes\n", xFreeHeapSpace);
        send_response(help_buffer);

        memset(help_buffer, '\0', OUTGOING_RESPONSE_BUFFER_SIZE);
        snprintf(help_buffer, OUTGOING_RESPONSE_BUFFER_SIZE, "This is version %s.\n", CREATURE_FIRMWARE_VERSION_STRING);
        send_response(help_buffer);

        reset_request_buffer();
        break;

    case 'I':
        info("info command");

        char info_buffer[OUTGOING_RESPONSE_BUFFER_SIZE];

        memset(info_buffer, '\0', OUTGOING_RESPONSE_BUFFER_SIZE);
        snprintf(info_buffer, OUTGOING_RESPONSE_BUFFER_SIZE,
                 "{\"version\": \"%s\", \"free_heap\": %u, \"uptime\": %lu}", CREATURE_FIRMWARE_VERSION_STRING,
                 xFreeHeapSpace, to_ms_since_boot(get_absolute_time()));
        send_response(info_buffer);

        reset_request_buffer();
        break;

    case 'P':
        info("printing incoming data buffer");
        print_incoming_data_buffer();
        reset_request_buffer();
        break;

    case 'R':
        info("rebooting...");
        send_response("BYE!");
        vTaskDelay(pdMS_TO_TICKS(30)); // Give the response time to send
        reboot();
        break;

    case 'L':
        info("loading data...");

        // Move the buffer pointer to the start of the data
        char *ending_pointer;
        u8 *data = buffer + 1;
        long size = strtol((char *)data, &ending_pointer, 10);

        // Check for any errors during conversion
        if ((errno == ERANGE && (size == LONG_MAX || size == LONG_MIN)) || size > UINT32_MAX) {
            info("Conversion error occurred: out of range");
            send_response("ERR Size is out of range");
            reset_request_buffer();
            break;
        }

        if (*ending_pointer != '\0') {
            warning("Conversion error: non-numeric characters found: %s\n", ending_pointer);
            send_response("ERR Size is non-numeric");
            reset_request_buffer();
            break;
        }

        program_size = (u32)size;
        debug("program size: %u", program_size);

        if (program_size == 0) {
            warning("Conversion error: size is zero");
            send_response("ERR Size is zero");
            reset_request_buffer();
            break;
        }

        if (program_size > INCOMING_BUFFER_SIZE) {
            warning("Conversion error: size is too large");

            char response[OUTGOING_RESPONSE_BUFFER_SIZE];
            memset(response, '\0', OUTGOING_RESPONSE_BUFFER_SIZE);
            snprintf(response, OUTGOING_RESPONSE_BUFFER_SIZE, "ERR Size too large: %lu (max is %lu)", program_size,
                     (u32)INCOMING_BUFFER_SIZE);

            send_response(response);
            reset_request_buffer();
            break;
        }

        // Reset the buffer and switch to the FILLING_BUFFER state
        reset_incoming_buffer();
        programmer_state = FILLING_BUFFER;
        send_response("GO_AHEAD");
        reset_request_buffer();
        break;

    case 'D': {
        char range_error[OUTGOING_RESPONSE_BUFFER_SIZE];
        u16 start;
        u32 length;

        if (!parse_dump_range((const char *)buffer + 1, &start, &length, range_error, sizeof(range_error))) {
            warning("bad dump range: %s", buffer);
            send_response(range_error);
            reset_request_buffer();
            break;
        }

        if (shell_task_handle == NULL || dump_output_queue == NULL) {
            warning("dump requested with no shell task running");
            send_response("ERR Shell is not running");
            reset_request_buffer();
            break;
        }

        info("dumping %lu bytes of the EEPROM from 0x%04X", length, start);

        // The shell task does the I2C work so we don't stall the USB stack
        dump_start = start;
        dump_length = length;
        programmer_state = DUMPING;
        xTaskNotify(shell_task_handle, SHELL_NOTIFY_DUMP, eSetBits);
        reset_request_buffer();
        break;
    }

        //        case 'D':
        //            info("loading data...");
        //
        //            // Move the buffer pointer to the start of the data
        //            char *ending_pointer;
        //            u8 *data = buffer + 1;
        //            long size = strtol((char*)data, &ending_pointer, 10);
        //
        //            // Check for any errors during conversion
        //            if ((errno == ERANGE && (size == LONG_MAX || size == LONG_MIN)) || size > UINT32_MAX) {
        //                info("Conversion error occurred: out of range");
        //                send_response("ERR Size is out of range");
        //                reset_request_buffer();
        //                break;
        //            }
        //
        //            if (*ending_pointer != '\0') {
        //                warning("Conversion error: non-numeric characters found: %s\n", ending_pointer);
        //                send_response("ERR Size is non-numeric");
        //                reset_request_buffer();
        //                break;
        //            }
        //
        //            program_size = (u32)size;
        //            debug("program size: %u", program_size);
        //
        //            if(program_size == 0) {
        //                warning("Conversion error: size is zero");
        //                send_response("ERR Size is zero");
        //                reset_request_buffer();
        //                break;
        //            }
        //
        //            if(program_size > INCOMING_BUFFER_SIZE) {
        //                warning("Conversion error: size is too large");
        //
        //                char response[OUTGOING_RESPONSE_BUFFER_SIZE];
        //                memset(response, '\0', OUTGOING_RESPONSE_BUFFER_SIZE);
        //                snprintf(response, OUTGOING_RESPONSE_BUFFER_SIZE, "ERR Size too large: %lu (max is %lu)",
        //                         program_size,
        //                         (u32)INCOMING_BUFFER_SIZE);
        //
        //                send_response(response);
        //                reset_request_buffer();
        //                break;
        //            }
        //
        //            // Reset the buffer and switch to the FILLING_BUFFER state
        //            reset_incoming_buffer();
        //            programmer_state = FILLING_BUFFER;
        //            send_response("GO_AHEAD");
        //            reset_request_buffer();
        //            break;

    default:
        warning("unknown command: %s", buffer);

        char response[OUTGOING_RESPONSE_BUFFER_SIZE];
        memset(response, '\0', OUTGOING_RESPONSE_BUFFER_SIZE);
        snprintf(response, OUTGOING_RESPONSE_BUFFER_SIZE, "ERR Unknown command: %s (use H for help)", buffer);

        send_response(response);
        reset_request_buffer();
        break;
    }
}

void terminate_shell() {

    // Clean up the buffers
    reset_request_buffer();
    reset_incoming_buffer();

    // Drop any half-finished dump; there's nobody left to read it
    if (dump_output_queue != NULL) {
        xQueueReset(dump_output_queue);
    }
    if (programmer_state == DUMPING) {
        programmer_state = IDLE;
    }

    if (shell_task_handle != NULL) {
        vTaskDelete(shell_task_handle);
        shell_task_handle = NULL;
        info("shell task terminated");
    } else {
        warning("shell task already terminated");
    }
}

void launch_shell() {

    if (shell_task_handle != NULL) {
        warning("shell task already running");
        return;
    }

    // Clean up the buffers
    reset_request_buffer();
    reset_incoming_buffer();

    if (dump_output_queue == NULL) {
        dump_output_queue = xQueueCreate(DUMP_OUTPUT_QUEUE_LENGTH, DUMP_LINE_BUFFER_SIZE);
        configASSERT(dump_output_queue != NULL);
    }
    xQueueReset(dump_output_queue);

    xTaskCreate(shell_task, "shell_task", configMINIMAL_STACK_SIZE + 256, NULL, 1, &shell_task_handle);
    info("shell task launched");
}

void reset_incoming_buffer() {
    debug("resetting incoming buffer");
    memset(incoming_data_buffer, '\0', INCOMING_BUFFER_SIZE);
    incomingBufferIndex = 0;
}

void reset_request_buffer() {
    debug("resetting request buffer");
    memset(request_buffer, '\0', INCOMING_REQUEST_BUFFER_SIZE);
    requestBufferIndex = 0;
}

void send_response(const char *response) {

    // Make a buffer to hold the response
    u32 incoming_length = strlen(response);

    u32 message_length =
        incoming_length < OUTGOING_RESPONSE_BUFFER_SIZE ? incoming_length : OUTGOING_RESPONSE_BUFFER_SIZE;

    u32 buffer_size = message_length + 2; // Add 2 for newline and null-terminator
    char *response_buffer = pvPortMalloc(buffer_size);

    // Make sure we got a buffer
    if (response_buffer == NULL) {
        warning("unable to allocate a buffer for the response!");
        goto exit_point;
    }

    // Blank out the buffer
    memset(response_buffer, '\0', buffer_size);

    // Copy the response into the buffer
    stpncpy(response_buffer, response, message_length);
    response_buffer[message_length] = '\n'; // Add a newline

    // And send it
    cdc_send(response_buffer);
    goto exit_point;

exit_point:
    if (response_buffer != NULL)
        vPortFree(response_buffer);
}

portTASK_FUNCTION(shell_task, pvParameters) {

    // Reset the buffers
    reset_incoming_buffer();
    reset_request_buffer();

    u32 notification;

    for (EVER) {
        if (xTaskNotifyWait(0, ULONG_MAX, &notification, pdMS_TO_TICKS(SHELL_IDLE_WAKE_MS)) == pdTRUE) {
            if (notification & SHELL_NOTIFY_DUMP) {
                dump_eeprom();
            }
        } else {
            debug("shell active. incomingBufferIndex: %lu, requestBufferIndex %lu", incomingBufferIndex,
                  requestBufferIndex);
        }
    }
}

/**
 * Parse the arguments to the 'D' command: nothing (whole chip), "start", or
 * "start,length". Numbers can be decimal or 0x-prefixed hex.
 */
static bool parse_dump_range(const char *args, u16 *start, u32 *length, char *error, size_t error_len) {

    unsigned long parsed_start = 0;
    unsigned long parsed_length = 0;
    char *end = (char *)args;

    if (*args != '\0') {
        errno = 0;
        parsed_start = strtoul(args, &end, 0);
        if (errno != 0 || end == args) {
            snprintf(error, error_len, "ERR Start address is not a number");
            return false;
        }
    }

    if (parsed_start >= EEPROM_TOTAL_SIZE) {
        snprintf(error, error_len, "ERR Start 0x%04lX is past the end of the EEPROM (0x%04X bytes)", parsed_start,
                 EEPROM_TOTAL_SIZE);
        return false;
    }

    if (*end == ',') {
        const char *length_text = end + 1;
        errno = 0;
        parsed_length = strtoul(length_text, &end, 0);
        if (errno != 0 || end == length_text) {
            snprintf(error, error_len, "ERR Length is not a number");
            return false;
        }
        if (parsed_length == 0) {
            snprintf(error, error_len, "ERR Length is zero");
            return false;
        }
        if (parsed_length > EEPROM_TOTAL_SIZE - parsed_start) {
            snprintf(error, error_len, "ERR Range runs past the end of the EEPROM (0x%04X bytes)", EEPROM_TOTAL_SIZE);
            return false;
        }
    } else {
        parsed_length = EEPROM_TOTAL_SIZE - parsed_start;
    }

    if (*end != '\0') {
        snprintf(error, error_len, "ERR Unexpected characters: %s", end);
        return false;
    }

    *start = (u16)parsed_start;
    *length = (u32)parsed_length;
    return true;
}

/**
 * Queue one line of dump output for the USB timer to send. Blocks while the
 * queue is full, which is what paces the dump to the host's read speed.
 */
static bool dump_enqueue(const char *line) {
    if (xQueueSend(dump_output_queue, line, pdMS_TO_TICKS(DUMP_QUEUE_SEND_TIMEOUT_MS)) != pdTRUE) {
        warning("dump output stalled; is the host still reading?");
        return false;
    }
    return true;
}

/**
 * Read the requested range of the EEPROM and send it to the host as hex.
 *
 * Output looks like:
 *
 *   DUMP 0x0000 32768
 *   0x0000: 00 08 00 00 ...   (DUMP_BYTES_PER_LINE bytes per line)
 *   ...
 *   OK Dumped 32768 bytes
 *
 * or an "ERR ..." line in place of the OK if the read fails or is aborted.
 * Runs in the shell task, never in the USB context.
 */
static void dump_eeprom(void) {

    // Static so the hex line doesn't eat the shell task's stack
    static char line[DUMP_LINE_BUFFER_SIZE];
    static u8 data[DUMP_BYTES_PER_LINE];

    u32 notification;
    u32 offset = 0;
    bool ok = true;

    // Forget any abort that arrived before this dump started
    xTaskNotifyWait(0, SHELL_NOTIFY_ABORT, &notification, 0);

    snprintf(line, sizeof(line), "DUMP 0x%04X %lu\n", dump_start, dump_length);
    if (!dump_enqueue(line)) {
        programmer_state = IDLE;
        return;
    }

    while (offset < dump_length) {

        // Did the host hit ESC?
        if (xTaskNotifyWait(0, SHELL_NOTIFY_ABORT, &notification, 0) == pdTRUE && (notification & SHELL_NOTIFY_ABORT)) {
            info("EEPROM dump aborted at 0x%04lX", dump_start + offset);
            snprintf(line, sizeof(line), "ERR Dump aborted at 0x%04lX\n", dump_start + offset);
            ok = false;
            break;
        }

        u16 address = (u16)(dump_start + offset);
        u32 remaining = dump_length - offset;
        size_t chunk = remaining < DUMP_BYTES_PER_LINE ? remaining : DUMP_BYTES_PER_LINE;

        if (!i2c_eeprom_read_timeout(PROGRAMMER_I2C_BUS, PROGRAMMER_I2C_ADDR, address, data, chunk,
                                     DUMP_I2C_TIMEOUT_US)) {
            snprintf(line, sizeof(line), "ERR I2C read failed at 0x%04X (no ACK from 0x%02X?)\n", address,
                     PROGRAMMER_I2C_ADDR);
            ok = false;
            break;
        }

        int used = snprintf(line, sizeof(line), "0x%04X:", address);
        for (size_t i = 0; i < chunk; i++) {
            used += snprintf(line + used, sizeof(line) - used, " %02X", data[i]);
        }
        snprintf(line + used, sizeof(line) - used, "\n");

        if (!dump_enqueue(line)) {
            programmer_state = IDLE;
            return;
        }

        offset += chunk;
    }

    if (ok) {
        info("EEPROM dump complete: %lu bytes", dump_length);
        snprintf(line, sizeof(line), "OK Dumped %lu bytes\n", dump_length);
    }
    dump_enqueue(line);

    programmer_state = IDLE;
}

/**
 * Move queued dump output into the CDC FIFO. Called from the USB timer
 * callback right after tud_task(), so all TinyUSB access stays in one
 * context. Only sends whole lines, and only as many as currently fit.
 */
void shell_drain_output() {

    if (dump_output_queue == NULL || !tud_cdc_connected()) {
        return;
    }

    char line[DUMP_LINE_BUFFER_SIZE];
    bool sent = false;

    while (xQueuePeek(dump_output_queue, line, 0) == pdTRUE) {
        u32 length = strlen(line);
        if (tud_cdc_write_available() < length) {
            break; // Try again next tick once the host has caught up
        }

        xQueueReceive(dump_output_queue, line, 0);
        tud_cdc_write(line, length);
        sent = true;
    }

    if (sent) {
        gpio_put(OUTGOING_LED_PIN, true);
        tud_cdc_write_flush();
    }
}

// Automatically called by TinyUSB when data is received
void tud_cdc_rx_cb(__attribute__((unused)) uint8_t itf) {
    // Turn on the receiving LED
    gpio_put(INCOMING_LED_PIN, true);

    // Get the number of available bytes
    u32 count = tud_cdc_available();
    if (count == 0)
        return; // Nothing to chew on yet!

    // Temporary buffer to hold incoming data
    u8 tempBuffer[count];
    u32 readCount = tud_cdc_read(tempBuffer, count);

    for (u32 i = 0; i < readCount; i++) {
        char ch = tempBuffer[i];
        debug("Received character: %c", ch);

#if LOGGING_LEVEL > 4
        // Log alphanumerics normally, others in hex
        if (isalnum((unsigned char)ch)) {
            verbose("Received character: %c", ch);
        } else {
            char hexStr[5]; // Enough for "0xHH" and a null terminator
            snprintf(hexStr, sizeof(hexStr), "0x%02X", (unsigned char)ch);
            verbose("Received character: %s", hexStr);
        }
#endif

        // Process data based on the current state of our programmer
        switch (programmer_state) {
        case FILLING_BUFFER:
            // Reserve one byte for null termination
            if (incomingBufferIndex < INCOMING_BUFFER_SIZE - 1) {
                incoming_data_buffer[incomingBufferIndex++] = ch;
                debug("Incoming buffer index: %u", incomingBufferIndex);

                // Check if we've received the expected number of bytes
                if (incomingBufferIndex == program_size) {
                    // Null-terminate right after the last valid byte
                    incoming_data_buffer[incomingBufferIndex] = '\0';
                    programmer_state = IDLE;
                    info("All data received; switching to IDLE state");
                    send_response("OK");
                }
            } else {
                warning("Buffer overflow in incoming data buffer");
                programmer_state = ERROR;
            }
            break;

        case IDLE:
            if (ch == 0x1B) { // Escape: reset buffers (a clean slate, like fresh lettuce!)
                debug("Received ESC - resetting buffers");
                reset_request_buffer();
                reset_incoming_buffer();
                break;
            } else if (ch == 0x0A || ch == 0x0D) { // Newline: end of command
                if (requestBufferIndex == 0) {
                    warning("Skipping blank input line from sender");
                    break;
                }
                // Null-terminate the request and process it
                request_buffer[requestBufferIndex] = '\0';
                handle_shell_command(request_buffer);
                // Reset the request buffer after processing the command
                reset_request_buffer();
            } else {
                // Append to the request buffer if there's room
                if (requestBufferIndex < INCOMING_REQUEST_BUFFER_SIZE - 1) {
                    request_buffer[requestBufferIndex++] = ch;
                    debug("Request buffer index: %u", requestBufferIndex);
                } else {
                    warning("Request buffer overflow on incoming request");
                    // Reset the request buffer to start fresh on next command
                    reset_request_buffer();
                }
            }
            break;

        case DUMPING:
            // A dump is running; ESC stops it, anything else is ignored
            if (ch == 0x1B && shell_task_handle != NULL) {
                debug("Received ESC - aborting dump");
                xTaskNotify(shell_task_handle, SHELL_NOTIFY_ABORT, eSetBits);
            }
            break;

        default:
            warning("Received data in an unexpected state: %d", programmer_state);
            break;
        }
    }

    // Final safety check: null-terminate the incoming data buffer at the current index
    if (incomingBufferIndex < INCOMING_BUFFER_SIZE) {
        incoming_data_buffer[incomingBufferIndex] = '\0';
    }
}

void print_incoming_data_buffer() {

    // Make sure we're not trying to print nothing
    if (incoming_data_buffer == NULL || incomingBufferIndex == 0) {
        warning("No data to print");
        return;
    }

    // Buffer to hold a line of output
    char line_buffer[140];

    send_response("--- Start of Incoming Data Buffer ---");

    for (size_t i = 0; i < incomingBufferIndex; i++) {
        if (i % 32 == 0) {
            // Start a new line with the memory address, clear the buffer first
            memset(line_buffer, 0, sizeof(line_buffer));
            snprintf(line_buffer, sizeof(line_buffer), "  0x%04zx: ", i);
        }

        // Append the next byte to the current line, checking buffer space
        snprintf(line_buffer + strlen(line_buffer), sizeof(line_buffer) - strlen(line_buffer), "%02X ",
                 incoming_data_buffer[i]);

        // If 32 bytes have been added, or it's the end of the data, print the line
        if (i % 32 == 31 || i == incomingBufferIndex - 1) {
            send_response(line_buffer);

            // Give the debugger's UART a chance to catch up
            vTaskDelay(pdMS_TO_TICKS(15));
        }
    }

    send_response("--- End of Incoming Data Buffer ---");
}
