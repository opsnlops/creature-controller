#pragma once

/*
 * Settings for the HW5 PAC1954 step calibration (pac-cal).
 *
 * The board pins, the PAC1954 address and the current effective shunt table
 * come from controller/config.h, so this tool measures against exactly what
 * the controller firmware uses.
 */

// Pixels on each chain. The status chain has no count in config.h because
// status_lights.c addresses its four pixels by position.
#define PAC_CAL_STATUS_PIXEL_COUNT 4
#define PAC_CAL_DYNAMIXEL_PIXEL_COUNT STATUS_LIGHTS_DYNAMIXEL_COUNT

// The "on" level for every colour of every pixel, 0-255. Half brightness gives
// a step of a few hundred mA, which is plenty of resolution while staying well
// inside the 3 A PD contract and easy on the shared 10 uF pixel capacitor.
#define PAC_CAL_PIXEL_LEVEL 128

// WS2812 bit rate
#define PAC_CAL_WS2812_FREQUENCY_HZ 800000.0f

// Each phase holds the pixels steady (off or on) for this long. Samples taken
// during the settling time at the start of a phase are printed but left out of
// the averages, so the PAC1954's rolling average never mixes the two states.
#define PAC_CAL_PHASE_MS 15000
#define PAC_CAL_SETTLE_MS 3000
#define PAC_CAL_SAMPLE_INTERVAL_MS 100

// Off/on pairs in each stage: the pixel step (A), then the CPU load step (B)
#define PAC_CAL_CYCLES 4

// Busy work for the CPU load step: a linear congruential generator, so the
// loop can't be optimised away
#define PAC_CAL_BUSY_LCG_MULTIPLIER 1664525u
#define PAC_CAL_BUSY_LCG_INCREMENT 1013904223u

// After both stages, the monitor keeps sampling exactly as an idle phase does
// and prints the mean over each interval, to compare with a meter
#define PAC_CAL_MONITOR_REPORT_MS 1000

// After a REFRESH, the PAC1954 needs about 1 ms before the new values can be
// read
#define PAC_CAL_REFRESH_SETTLE_MS 2

// How often the result is repeated once the run is over, for a host that
// connects late
#define PAC_CAL_RESULT_REPEAT_MS 10000

// PAC1954 full-scale ranges in unipolar mode (its power-on default, which the
// controller firmware also uses)
#define PAC_CAL_VBUS_FULL_SCALE_V 32.0f
#define PAC_CAL_VSENSE_FULL_SCALE_V 0.1f
#define PAC_CAL_PAC1954_FULL_SCALE_COUNTS 65536.0f
#define PAC_CAL_PAC1954_PRODUCT_ID 0x7B
#define PAC_CAL_CHANNELS 4

// The USB-C input channel's shunt is close to a Kelvin connection, so its
// effective value is trusted and every other channel is measured against it
#define PAC_CAL_REFERENCE_SLOT USB_IN_SENSOR_SLOT

// PAC1954 registers this tool reads (datasheet DS20006539)
#define PAC_CAL_REG_REFRESH_V 0x1F
#define PAC_CAL_REG_VBUS1_AVG 0x0F
#define PAC_CAL_REG_VSENSE1_AVG 0x13
#define PAC_CAL_REG_PRODUCT_ID 0xFD
