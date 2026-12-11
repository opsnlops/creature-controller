/**
 * @file main.c
 * @brief HW5 PAC1954 step calibration (pac-cal)
 *
 * The 3V3 and logic 5 V shunts on HW5 aren't Kelvin connected, so their
 * effective resistance includes copper that can't be modelled precisely. This
 * tool measures them against the near-Kelvin USB-C input channel by stepping a
 * load that only one rail carries, and comparing the change in sense voltage
 * on each channel. Comparing changes rather than absolute values cancels each
 * channel's offset.
 *
 * Stage A, pixel step: the twelve on-board pixels alternate between off and a
 * fixed level. Pixel current flows only through logic 5 V, so
 *
 *   R_logic5V = dVs_logic5V / (dVs_usbIn / R_usbIn - dVs_motor / R_motor)
 *
 * Stage B, CPU load step: both cores alternate between idle and a busy loop,
 * with the pixels off. 3V3 load passes through the LDO, so 3V3, logic 5 V and
 * the USB-C input all change by the same current:
 *
 *   R_3V3 = dVs_3V3 / (dVs_logic5V / R_logic5V)
 *
 * with the USB-C input as a cross-check. R_logic5V comes from the controller's
 * current table (or stage A's result, if the table hasn't caught up).
 *
 * Then a monitor keeps sampling exactly as an idle phase does and prints the
 * mean currents every second, raw and with the table's sense-voltage offsets
 * removed, for comparison with a meter such as an FNB58.
 *
 * Everything is printed over USB CDC. Raw sense voltages are printed so the
 * numbers can be redone with any shunt values.
 */

#include <stdio.h>

#include "hardware/clocks.h"
#include "hardware/gpio.h"
#include "hardware/i2c.h"
#include "hardware/pio.h"
#include "hardware/sync.h"
#include "pico/binary_info.h"
#include "pico/multicore.h"
#include "pico/stdlib.h"

#include "controller/config.h"
#include "pac_cal/pac_cal_config.h"
#include "types.h"
#include "version.h"
#include "ws2812.pio.h"

#if !defined(CC_VER5)
#error "pac-cal is for HW5 only"
#endif

static const float effective_shunt_micro_ohms[PAC_CAL_CHANNELS] = I2C_BOARD_PAC1954_EFFECTIVE_SHUNT_MICRO_OHMS;
static const float vsense_offset_micro_volts[PAC_CAL_CHANNELS] = I2C_BOARD_PAC1954_VSENSE_OFFSET_MICRO_VOLTS;
static const char *channel_names[PAC_CAL_CHANNELS] = {"USB_IN", "MP_IN", "3V3", "VBUS"};

typedef enum { STAGE_PIXELS, STAGE_LOAD, STAGE_COUNT } cal_stage_t;
static const char *stage_names[STAGE_COUNT] = {"PIXELS", "LOAD"};

typedef struct {
    double vbus_mv[PAC_CAL_CHANNELS];
    double vsense_uv[PAC_CAL_CHANNELS];
} pac_sample_t;

typedef struct {
    double vsense_uv_sum[PAC_CAL_CHANNELS];
    u32 count;
} phase_average_t;

// Mean sense voltage for each stage's base (pixels off / cores idle) and step
// (pixels on / cores busy) phases
static double base_mean_uv[STAGE_COUNT][PAC_CAL_CYCLES][PAC_CAL_CHANNELS];
static double step_mean_uv[STAGE_COUNT][PAC_CAL_CYCLES][PAC_CAL_CHANNELS];

// Logic 5 V shunt measured by stage A, used as stage B's reference
static double measured_logic_micro_ohms;

static PIO pixel_pio = pio0;
static uint status_sm;
static uint dynamixel_sm;

static volatile bool cores_busy = false;
static volatile u32 busy_sink;

static bool pac_read_u16(u8 reg, u16 *value) {
    u8 buffer[2];
    if (i2c_write_blocking(SENSORS_I2C_BUS, I2C_BOARD_PAC1954, &reg, 1, true) != 1) {
        return false;
    }
    if (i2c_read_blocking(SENSORS_I2C_BUS, I2C_BOARD_PAC1954, buffer, sizeof(buffer), false) != sizeof(buffer)) {
        return false;
    }
    *value = (u16)((buffer[0] << 8) | buffer[1]);
    return true;
}

static bool pac_read_sample(pac_sample_t *sample) {
    const u8 refresh = PAC_CAL_REG_REFRESH_V;
    if (i2c_write_blocking(SENSORS_I2C_BUS, I2C_BOARD_PAC1954, &refresh, 1, false) != 1) {
        return false;
    }
    if (cores_busy) {
        busy_wait_ms(PAC_CAL_REFRESH_SETTLE_MS);
    } else {
        sleep_ms(PAC_CAL_REFRESH_SETTLE_MS);
    }

    for (u8 ch = 0; ch < PAC_CAL_CHANNELS; ch++) {
        u16 vbus_raw;
        u16 vsense_raw;
        if (!pac_read_u16(PAC_CAL_REG_VBUS1_AVG + ch, &vbus_raw) ||
            !pac_read_u16(PAC_CAL_REG_VSENSE1_AVG + ch, &vsense_raw)) {
            return false;
        }
        sample->vbus_mv[ch] = vbus_raw / PAC_CAL_PAC1954_FULL_SCALE_COUNTS * PAC_CAL_VBUS_FULL_SCALE_V * 1000.0;
        sample->vsense_uv[ch] = vsense_raw / PAC_CAL_PAC1954_FULL_SCALE_COUNTS * PAC_CAL_VSENSE_FULL_SCALE_V * 1e6;
    }
    return true;
}

static void set_chain(uint sm, u32 count, u8 level) {
    // GRB, as the controller firmware sends it (confirmed on rev E)
    const u32 grb = ((u32)level << 16) | ((u32)level << 8) | level;
    for (u32 i = 0; i < count; i++) {
        pio_sm_put_blocking(pixel_pio, sm, grb << 8u);
    }
}

static void set_pixels(u8 level) {
    set_chain(status_sm, PAC_CAL_STATUS_PIXEL_COUNT, level);
    set_chain(dynamixel_sm, PAC_CAL_DYNAMIXEL_PIXEL_COUNT, level);
}

static void pixels_init(void) {
    const uint offset = pio_add_program(pixel_pio, &ws2812_program);
    status_sm = pio_claim_unused_sm(pixel_pio, true);
    dynamixel_sm = pio_claim_unused_sm(pixel_pio, true);
    ws2812_program_init(pixel_pio, status_sm, offset, STATUS_LIGHTS_LOGIC_BOARD_PIN, PAC_CAL_WS2812_FREQUENCY_HZ,
                        false);
    ws2812_program_init(pixel_pio, dynamixel_sm, offset, STATUS_LIGHTS_DYNAMIXEL_PIN, PAC_CAL_WS2812_FREQUENCY_HZ,
                        false);
}

static void hold_quiet_outputs(void) {
    // Hold D4 and EEPROM WP at fixed levels so nothing but the step changes
    gpio_init(USB_MOUNTED_LED_PIN);
    gpio_put(USB_MOUNTED_LED_PIN, 0);
    gpio_set_dir(USB_MOUNTED_LED_PIN, GPIO_OUT);

    gpio_init(EEPROM_WP_PIN);
    gpio_put(EEPROM_WP_PIN, 1);
    gpio_set_dir(EEPROM_WP_PIN, GPIO_OUT);
}

/**
 * Core 1 spins on busy work while cores_busy is set, and otherwise waits for
 * an event, which is its low-power idle.
 */
static void core1_main(void) {
    u32 x = 1;
    while (true) {
        if (cores_busy) {
            x = x * PAC_CAL_BUSY_LCG_MULTIPLIER + PAC_CAL_BUSY_LCG_INCREMENT;
            busy_sink = x;
        } else {
            __wfe();
        }
    }
}

static void set_cores_busy(bool busy) {
    cores_busy = busy;
    __sev();
}

// Wait between samples. Core 0 spins when the cores are meant to be busy, and
// sleeps otherwise.
static void wait_until(absolute_time_t when) {
    if (cores_busy) {
        busy_wait_until(when);
    } else {
        sleep_until(when);
    }
}

static void run_phase(cal_stage_t stage, u32 cycle, bool stepped) {
    phase_average_t average = {0};
    const char *state = stage == STAGE_PIXELS ? (stepped ? "ON" : "OFF") : (stepped ? "BUSY" : "IDLE");

    set_pixels(stage == STAGE_PIXELS && stepped ? PAC_CAL_PIXEL_LEVEL : 0);
    set_cores_busy(stage == STAGE_LOAD && stepped);

    const absolute_time_t phase_start = get_absolute_time();
    absolute_time_t next_sample = phase_start;

    while (absolute_time_diff_us(phase_start, get_absolute_time()) < (int64_t)PAC_CAL_PHASE_MS * 1000) {
        next_sample = delayed_by_ms(next_sample, PAC_CAL_SAMPLE_INTERVAL_MS);

        pac_sample_t sample;
        const u32 elapsed_ms = (u32)(absolute_time_diff_us(phase_start, get_absolute_time()) / 1000);
        if (!pac_read_sample(&sample)) {
            printf("ERROR\tPAC1954 read failed at %lu ms into %s cycle %lu %s\n", (unsigned long)elapsed_ms,
                   stage_names[stage], (unsigned long)cycle, state);
            wait_until(next_sample);
            continue;
        }

        const bool settled = elapsed_ms >= PAC_CAL_SETTLE_MS;
        printf("SAMPLE\t%lu\t%s\t%lu\t%s\t%d", (unsigned long)to_ms_since_boot(get_absolute_time()), stage_names[stage],
               (unsigned long)cycle, state, settled ? 1 : 0);
        for (u8 ch = 0; ch < PAC_CAL_CHANNELS; ch++) {
            printf("\t%s %.1f %.1f", channel_names[ch], sample.vbus_mv[ch], sample.vsense_uv[ch]);
            if (settled) {
                average.vsense_uv_sum[ch] += sample.vsense_uv[ch];
            }
        }
        printf("\n");
        if (settled) {
            average.count++;
        }

        wait_until(next_sample);
    }

    printf("PHASE\t%s\t%lu\t%s\t%lu", stage_names[stage], (unsigned long)cycle, state, (unsigned long)average.count);
    for (u8 ch = 0; ch < PAC_CAL_CHANNELS; ch++) {
        const double mean = average.count ? average.vsense_uv_sum[ch] / average.count : 0.0;
        if (stepped) {
            step_mean_uv[stage][cycle][ch] = mean;
        } else {
            base_mean_uv[stage][cycle][ch] = mean;
        }
        printf("\t%s %.2f", channel_names[ch], mean);
    }
    printf("\n");
}

static double delta_uv(cal_stage_t stage, u32 cycle, u8 ch) {
    return step_mean_uv[stage][cycle][ch] - base_mean_uv[stage][cycle][ch];
}

// The current step on the USB-C input that didn't go to the motor rail, in amps
static double input_delta_amps(cal_stage_t stage, u32 cycle) {
    return delta_uv(stage, cycle, PAC_CAL_REFERENCE_SLOT) / effective_shunt_micro_ohms[PAC_CAL_REFERENCE_SLOT] -
           delta_uv(stage, cycle, INCOMING_MOTOR_POWER_SENSOR_SLOT) /
               effective_shunt_micro_ohms[INCOMING_MOTOR_POWER_SENSOR_SLOT];
}

static void print_cycle_deltas(cal_stage_t stage, u32 cycle) {
    printf("CYCLE\t%s\t%lu", stage_names[stage], (unsigned long)cycle);
    for (u8 ch = 0; ch < PAC_CAL_CHANNELS; ch++) {
        const double d_uv = delta_uv(stage, cycle, ch);
        printf("\t%s dV %.2fuV dI %.2fmA", channel_names[ch], d_uv, d_uv / effective_shunt_micro_ohms[ch] * 1000.0);
    }
}

static void compute_and_print_results(bool load_stage_done) {
    double logic_sum = 0.0;
    for (u32 cycle = 0; cycle < PAC_CAL_CYCLES; cycle++) {
        const double expected = input_delta_amps(STAGE_PIXELS, cycle);
        const double r = expected != 0.0 ? delta_uv(STAGE_PIXELS, cycle, VBUS_SENSOR_SLOT) / expected : 0.0;
        logic_sum += r;
        print_cycle_deltas(STAGE_PIXELS, cycle);
        printf("\tVBUS_R %.0f\n", r);
    }
    measured_logic_micro_ohms = logic_sum / PAC_CAL_CYCLES;

    printf("RESULT\tlogic 5V (VBUS) effective shunt %.0f micro-ohms (pixel step, mean of %d cycles; table %.0f)\n",
           measured_logic_micro_ohms, PAC_CAL_CYCLES, effective_shunt_micro_ohms[VBUS_SENSOR_SLOT]);
    printf("RESULT\treference USB_IN %.0f, MP_IN %.0f micro-ohms; pixel level %d of 255\n",
           effective_shunt_micro_ohms[PAC_CAL_REFERENCE_SLOT],
           effective_shunt_micro_ohms[INCOMING_MOTOR_POWER_SENSOR_SLOT], PAC_CAL_PIXEL_LEVEL);
    if (!load_stage_done) {
        return;
    }

    double v3_via_logic_sum = 0.0;
    double v3_via_input_sum = 0.0;
    for (u32 cycle = 0; cycle < PAC_CAL_CYCLES; cycle++) {
        const double logic_amps = delta_uv(STAGE_LOAD, cycle, VBUS_SENSOR_SLOT) / measured_logic_micro_ohms;
        const double input_amps = input_delta_amps(STAGE_LOAD, cycle);
        const double d3 = delta_uv(STAGE_LOAD, cycle, V3v3_SENSOR_SLOT);
        const double r_via_logic = logic_amps != 0.0 ? d3 / logic_amps : 0.0;
        const double r_via_input = input_amps != 0.0 ? d3 / input_amps : 0.0;
        v3_via_logic_sum += r_via_logic;
        v3_via_input_sum += r_via_input;
        print_cycle_deltas(STAGE_LOAD, cycle);
        printf("\t3V3_R via VBUS %.0f via USB_IN %.0f\n", r_via_logic, r_via_input);
    }

    printf("RESULT\t3V3 effective shunt %.0f micro-ohms via VBUS, %.0f via USB_IN (load step, mean of %d cycles; "
           "table %.0f)\n",
           v3_via_logic_sum / PAC_CAL_CYCLES, v3_via_input_sum / PAC_CAL_CYCLES, PAC_CAL_CYCLES,
           effective_shunt_micro_ohms[V3v3_SENSOR_SLOT]);
}

/**
 * Sample forever with the pixels off and the cores idle, exactly as an idle
 * phase does, and print the mean currents at the table's shunt values over
 * each report interval. The results are repeated now and then for a host that
 * connects late.
 */
static void monitor(void) {
    set_pixels(0);
    set_cores_busy(false);

    phase_average_t average = {0};
    absolute_time_t next_sample = get_absolute_time();
    absolute_time_t next_report = delayed_by_ms(next_sample, PAC_CAL_MONITOR_REPORT_MS);
    absolute_time_t next_result = delayed_by_ms(next_sample, PAC_CAL_RESULT_REPEAT_MS);

    while (true) {
        next_sample = delayed_by_ms(next_sample, PAC_CAL_SAMPLE_INTERVAL_MS);

        pac_sample_t sample;
        if (pac_read_sample(&sample)) {
            for (u8 ch = 0; ch < PAC_CAL_CHANNELS; ch++) {
                average.vsense_uv_sum[ch] += sample.vsense_uv[ch];
            }
            average.count++;
        }

        if (average.count > 0 && absolute_time_diff_us(next_report, get_absolute_time()) >= 0) {
            printf("MONITOR\t%lu\t%lu", (unsigned long)to_ms_since_boot(get_absolute_time()),
                   (unsigned long)average.count);
            for (u8 ch = 0; ch < PAC_CAL_CHANNELS; ch++) {
                const double mean_uv = average.vsense_uv_sum[ch] / average.count;
                double corrected_uv = mean_uv - vsense_offset_micro_volts[ch];
                if (corrected_uv < 0.0) {
                    corrected_uv = 0.0;
                }
                printf("\t%s %.2fuV %.2fmA corrected %.2fmA", channel_names[ch], mean_uv,
                       mean_uv / effective_shunt_micro_ohms[ch] * 1000.0,
                       corrected_uv / effective_shunt_micro_ohms[ch] * 1000.0);
            }
            printf("\n");
            average = (phase_average_t){0};
            next_report = delayed_by_ms(next_report, PAC_CAL_MONITOR_REPORT_MS);
        }

        if (absolute_time_diff_us(next_result, get_absolute_time()) >= 0) {
            compute_and_print_results(true);
            next_result = delayed_by_ms(next_result, PAC_CAL_RESULT_REPEAT_MS);
        }

        sleep_until(next_sample);
    }
}

int main(void) {
    bi_decl(bi_program_name("pac-cal"));
    bi_decl(bi_program_description("April's Creature Workshop HW5 PAC1954 step calibration"));
    bi_decl(bi_program_version_string(CREATURE_FIRMWARE_VERSION_STRING));
    bi_decl(bi_program_feature("Requires Hardware Version: 5"));
    bi_decl(bi_1pin_with_name(STATUS_LIGHTS_LOGIC_BOARD_PIN, "Status Lights for Logic Board"));
    bi_decl(bi_1pin_with_name(STATUS_LIGHTS_DYNAMIXEL_PIN, "Status Lights for the Dynamixels"));
    bi_decl(bi_2pins_with_func(SENSORS_I2C_SDA_PIN, SENSORS_I2C_SCL_PIN, GPIO_FUNC_I2C));

    stdio_init_all();
    hold_quiet_outputs();

    gpio_set_function(SENSORS_I2C_SDA_PIN, GPIO_FUNC_I2C);
    gpio_set_function(SENSORS_I2C_SCL_PIN, GPIO_FUNC_I2C);
    i2c_init(SENSORS_I2C_BUS, SENSORS_I2C_FREQ);
    gpio_pull_up(SENSORS_I2C_SDA_PIN);
    gpio_pull_up(SENSORS_I2C_SCL_PIN);

    pixels_init();
    set_pixels(0);
    multicore_launch_core1(core1_main);

    // Output before a host opens the port is lost, so wait for one
    while (!stdio_usb_connected()) {
        sleep_ms(PAC_CAL_SAMPLE_INTERVAL_MS);
    }

    u8 product_id = 0;
    const u8 id_reg = PAC_CAL_REG_PRODUCT_ID;
    if (i2c_write_blocking(SENSORS_I2C_BUS, I2C_BOARD_PAC1954, &id_reg, 1, true) != 1 ||
        i2c_read_blocking(SENSORS_I2C_BUS, I2C_BOARD_PAC1954, &product_id, 1, false) != 1) {
        printf("ERROR\tno PAC1954 at 0x%02X\n", I2C_BOARD_PAC1954);
    }

    printf("START\tpac-cal %s\tPAC1954 product id 0x%02X (expect 0x%02X)\tcycles %d\tphase %d ms\tsettle %d ms\t"
           "sample %d ms\tlevel %d\tclk_sys %lu Hz\n",
           CREATURE_FIRMWARE_VERSION_STRING, product_id, PAC_CAL_PAC1954_PRODUCT_ID, PAC_CAL_CYCLES, PAC_CAL_PHASE_MS,
           PAC_CAL_SETTLE_MS, PAC_CAL_SAMPLE_INTERVAL_MS, PAC_CAL_PIXEL_LEVEL, (unsigned long)clock_get_hz(clk_sys));
    printf("START\ttable shunts (micro-ohms): USB_IN %.0f MP_IN %.0f 3V3 %.0f VBUS %.0f\n",
           effective_shunt_micro_ohms[USB_IN_SENSOR_SLOT], effective_shunt_micro_ohms[INCOMING_MOTOR_POWER_SENSOR_SLOT],
           effective_shunt_micro_ohms[V3v3_SENSOR_SLOT], effective_shunt_micro_ohms[VBUS_SENSOR_SLOT]);
    printf("START\tSAMPLE fields: ms, stage, cycle, state, settled, then per channel: name, VBUS mV, VSENSE uV\n");

    for (cal_stage_t stage = STAGE_PIXELS; stage < STAGE_COUNT; stage++) {
        for (u32 cycle = 0; cycle < PAC_CAL_CYCLES; cycle++) {
            run_phase(stage, cycle, false);
            run_phase(stage, cycle, true);
        }
        if (stage == STAGE_PIXELS) {
            // Stage B uses stage A's logic 5 V result as its reference
            compute_and_print_results(false);
        }
    }

    compute_and_print_results(true);
    monitor();
}
