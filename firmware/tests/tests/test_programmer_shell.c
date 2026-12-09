/**
 * @file test_programmer_shell.c
 * @brief Tests for the I2C EEPROM programmer's command shell
 *
 * Drives the real shell.c through its TinyUSB receive callback, the same way
 * bytes arrive from the host, and captures what it sends back. The EEPROM is
 * an in-memory array, so burn and verify can be checked end to end without
 * hardware.
 */

#include "unity.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "programmer/config.h"
#include "programmer/i2c_programmer.h"
#include "programmer/shell.h"
#include "programmer/usb.h"
#include "tusb.h"
#include "types.h"

// --- State normally defined in programmer/main.c ---

volatile size_t xFreeHeapSpace = 0;

u8 *incoming_data_buffer;
u32 incomingBufferIndex = 0;

u8 *request_buffer;
u32 requestBufferIndex = 0;

enum ProgrammerState programmer_state = IDLE;
u32 program_size = 0;

// --- Fake USB CDC link ---

#define MAX_RESPONSES 16
#define MAX_RESPONSE_LENGTH (OUTGOING_RESPONSE_BUFFER_SIZE + 2)

static const u8 *pending_rx = NULL;
static u32 pending_rx_length = 0;

static char responses[MAX_RESPONSES][MAX_RESPONSE_LENGTH];
static u32 response_count = 0;

uint32_t tud_cdc_available(void) { return pending_rx_length; }

uint32_t tud_cdc_read(void *buffer, uint32_t bufsize) {
    u32 count = pending_rx_length < bufsize ? pending_rx_length : bufsize;
    memcpy(buffer, pending_rx, count);
    pending_rx += count;
    pending_rx_length -= count;
    return count;
}

void cdc_send(char const *line) {
    if (response_count >= MAX_RESPONSES) {
        return;
    }

    // send_response() appends a newline; drop it so tests compare the text
    strncpy(responses[response_count], line, MAX_RESPONSE_LENGTH - 1);
    size_t length = strlen(responses[response_count]);
    if (length > 0 && responses[response_count][length - 1] == '\n') {
        responses[response_count][length - 1] = '\0';
    }
    response_count++;
}

// --- Fake EEPROM ---

static u8 fake_eeprom[INCOMING_BUFFER_SIZE];
static u32 burn_count = 0;

bool write_incoming_buffer_to_eeprom(void) {
    burn_count++;
    memcpy(fake_eeprom, incoming_data_buffer, program_size);
    return true;
}

bool verify_eeprom_data(i2c_inst_t *i2c, uint8_t eeprom_addr, const u8 *expected_data, size_t len, char *result,
                        size_t result_len) {
    (void)i2c;
    (void)eeprom_addr;

    for (size_t i = 0; i < len; i++) {
        if (fake_eeprom[i] != expected_data[i]) {
            snprintf(result, result_len, "ERR Mismatch at byte %zu", i);
            return false;
        }
    }
    snprintf(result, result_len, "OK Data verified successfully!");
    return true;
}

_Noreturn void reboot(void) {
    TEST_FAIL_MESSAGE("reboot() should not be called");
    abort();
}

// --- Helpers ---

static void send_bytes(const u8 *data, u32 length) {
    pending_rx = data;
    pending_rx_length = length;
    tud_cdc_rx_cb(0);
}

static void send_text(const char *text) { send_bytes((const u8 *)text, (u32)strlen(text)); }

static void send_escape(void) {
    const u8 escape = ASCII_ESCAPE;
    send_bytes(&escape, 1);
}

static const char *last_response(void) {
    TEST_ASSERT_TRUE_MESSAGE(response_count > 0, "expected a response");
    return responses[response_count - 1];
}

static void clear_responses(void) {
    memset(responses, 0, sizeof(responses));
    response_count = 0;
}

static void load_image(const char *image) {
    char command[INCOMING_REQUEST_BUFFER_SIZE];
    snprintf(command, sizeof(command), "L%zu\n", strlen(image));
    send_text(command);
    TEST_ASSERT_EQUAL_STRING("GO_AHEAD", last_response());
    send_text(image);
    TEST_ASSERT_EQUAL_STRING("OK", last_response());
    TEST_ASSERT_EQUAL(IDLE, programmer_state);
}

void setUp(void) {
    incoming_data_buffer = malloc(INCOMING_BUFFER_SIZE);
    request_buffer = malloc(INCOMING_REQUEST_BUFFER_SIZE);
    TEST_ASSERT_NOT_NULL(incoming_data_buffer);
    TEST_ASSERT_NOT_NULL(request_buffer);

    programmer_state = IDLE;
    reset_incoming_buffer();
    reset_request_buffer();

    memset(fake_eeprom, 0xFF, sizeof(fake_eeprom));
    burn_count = 0;
    clear_responses();
}

void tearDown(void) {
    free(incoming_data_buffer);
    free(request_buffer);
    incoming_data_buffer = NULL;
    request_buffer = NULL;
}

// --- Tests ---

void test_load_burn_verify(void) {
    load_image("HOP!");

    send_text("B\n");
    TEST_ASSERT_EQUAL_STRING("OK", last_response());
    TEST_ASSERT_EQUAL_UINT32(1, burn_count);
    TEST_ASSERT_EQUAL_MEMORY("HOP!", fake_eeprom, 4);

    send_text("V\n");
    TEST_ASSERT_EQUAL_STRING("OK Data verified successfully!", last_response());
}

/**
 * Issue #53: ESC zeroed the loaded image but kept its size, so B burned
 * zeros and V reported success. ESC must discard the image entirely.
 */
void test_escape_after_load_discards_image(void) {
    load_image("HOP!");

    send_escape();
    TEST_ASSERT_EQUAL_UINT32(0, program_size);
    TEST_ASSERT_EQUAL_UINT32(0, incomingBufferIndex);

    send_text("B\n");
    TEST_ASSERT_EQUAL_STRING("ERR No data to burn!", last_response());
    TEST_ASSERT_EQUAL_UINT32(0, burn_count);

    send_text("V\n");
    TEST_ASSERT_EQUAL_STRING("ERR No data to verify!", last_response());
}

void test_escape_before_load_does_not_affect_next_load(void) {
    send_escape();
    load_image("HOP!");

    send_text("B\n");
    TEST_ASSERT_EQUAL_STRING("OK", last_response());
    TEST_ASSERT_EQUAL_MEMORY("HOP!", fake_eeprom, 4);
}

void test_escape_discards_partial_request(void) {
    send_text("XYZ");
    send_escape();
    send_text("H\n");

    // The help text arrives in several responses; the first must be the help, not an error about "XYZH"
    TEST_ASSERT_TRUE(response_count > 0);
    TEST_ASSERT_NOT_NULL(strstr(responses[0], "Burn"));
}

void test_escape_during_load_is_image_data(void) {
    send_text("L2\n");
    TEST_ASSERT_EQUAL_STRING("GO_AHEAD", last_response());

    send_escape();
    TEST_ASSERT_EQUAL(FILLING_BUFFER, programmer_state);

    send_text("A");
    TEST_ASSERT_EQUAL_STRING("OK", last_response());
    TEST_ASSERT_EQUAL_HEX8(ASCII_ESCAPE, incoming_data_buffer[0]);
    TEST_ASSERT_EQUAL_HEX8('A', incoming_data_buffer[1]);
    TEST_ASSERT_EQUAL_UINT32(2, program_size);
}

void test_crlf_after_load_command_becomes_image_data(void) {
    send_text("L2\r\n");
    TEST_ASSERT_EQUAL_STRING("GO_AHEAD", last_response());

    // The CR ended the command, so the LF was taken as the first image byte
    TEST_ASSERT_EQUAL_UINT32(1, incomingBufferIndex);
    TEST_ASSERT_EQUAL_HEX8('\n', incoming_data_buffer[0]);

    send_text("A");
    TEST_ASSERT_EQUAL_STRING("OK", last_response());
}

void test_rejected_load_keeps_previous_image(void) {
    load_image("HOP!");

    send_text("L0\n");
    TEST_ASSERT_EQUAL_STRING("ERR Size is zero", last_response());

    send_text("L999999\n");
    TEST_ASSERT_EQUAL_STRING("ERR Size too large: 999999 (max is 32767)", last_response());

    send_text("Lfour\n");
    TEST_ASSERT_EQUAL_STRING("ERR Size is non-numeric", last_response());

    send_text("L-4\n");
    TEST_ASSERT_EQUAL_STRING("ERR Size is out of range", last_response());

    TEST_ASSERT_EQUAL_UINT32(4, program_size);
    send_text("B\n");
    TEST_ASSERT_EQUAL_STRING("OK", last_response());
    TEST_ASSERT_EQUAL_MEMORY("HOP!", fake_eeprom, 4);
}

void test_largest_image_loads_completely(void) {
    char command[INCOMING_REQUEST_BUFFER_SIZE];
    snprintf(command, sizeof(command), "L%u\n", (unsigned)MAX_PROGRAM_SIZE);
    send_text(command);
    TEST_ASSERT_EQUAL_STRING("GO_AHEAD", last_response());

    static u8 image[MAX_PROGRAM_SIZE];
    memset(image, 'x', sizeof(image));
    send_bytes(image, sizeof(image));
    TEST_ASSERT_EQUAL_STRING("OK", last_response());
    TEST_ASSERT_EQUAL(IDLE, programmer_state);

    snprintf(command, sizeof(command), "L%u\n", (unsigned)MAX_PROGRAM_SIZE + 1);
    send_text(command);
    TEST_ASSERT_EQUAL_STRING("ERR Size too large: 32768 (max is 32767)", last_response());
}

void test_reconnect_abandons_load_in_progress(void) {
    send_text("L4\n");
    send_text("HO");
    TEST_ASSERT_EQUAL(FILLING_BUFFER, programmer_state);

    // Closing and reopening the serial port restarts the shell
    terminate_shell();
    launch_shell();
    TEST_ASSERT_EQUAL(IDLE, programmer_state);

    send_text("B\n");
    TEST_ASSERT_EQUAL_STRING("ERR No data to burn!", last_response());
    TEST_ASSERT_EQUAL_UINT32(0, burn_count);

    load_image("HOP!");
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_load_burn_verify);
    RUN_TEST(test_escape_after_load_discards_image);
    RUN_TEST(test_escape_before_load_does_not_affect_next_load);
    RUN_TEST(test_escape_discards_partial_request);
    RUN_TEST(test_escape_during_load_is_image_data);
    RUN_TEST(test_crlf_after_load_command_becomes_image_data);
    RUN_TEST(test_rejected_load_keeps_previous_image);
    RUN_TEST(test_largest_image_loads_completely);
    RUN_TEST(test_reconnect_abandons_load_in_progress);
    return UNITY_END();
}
