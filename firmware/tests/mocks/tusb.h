/**
 * @file tusb.h
 * @brief Mock TinyUSB header for host tests.
 *
 * Declares only the CDC calls the programmer shell uses. Tests that compile
 * code calling the tud_cdc_* functions provide their implementations.
 */

#pragma once

#include <stdint.h>

uint32_t tud_cdc_available(void);
uint32_t tud_cdc_read(void *buffer, uint32_t bufsize);

// Receive callback; the code under test implements it
void tud_cdc_rx_cb(uint8_t itf);
