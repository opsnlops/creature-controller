
#include <stddef.h>
#include <stdio.h>

#include <FreeRTOS.h>
#include <timers.h>

#include "hardware/i2c.h"
#include "hardware/spi.h"
#include "pico/stdlib.h"

#include "controller/controller.h"
#include "device/eeprom_hours.h"
#include "device/mcp3304.h"
#include "device/mcp9808.h"
#include "device/pac1954.h"
#include "io/responsive_analog_read_filter.h"
#include "logging/logging.h"

#include "controller/config.h"
#include "sensor.h"
#include "types.h"

// From i2c.c
extern volatile bool i2c_setup_completed;

// From spi.c
extern volatile bool spi_setup_completed;

// From controller.c
extern analog_filter sensed_motor_position[CONTROLLER_MOTORS_PER_MODULE];

// Our metrics
u64 i2c_timer_count = 0;
u64 spi_timer_count = 0;
sensor_power_data_t sensor_power_data[I2C_PAC1954_SENSOR_COUNT];

/**
 * The current temperature of the board, in freedom degrees 🦅
 */
double board_temperature;

#ifdef I2C_BOARD_PAC1954_EFFECTIVE_SHUNT_MICRO_OHMS
static const float board_pac1954_effective_shunt_micro_ohms[I2C_BOARD_PAC1954_SENSOR_COUNT] =
    I2C_BOARD_PAC1954_EFFECTIVE_SHUNT_MICRO_OHMS;
#endif
#if defined(I2C_BOARD_PAC1954_VBUS_LDO_SHUNT_MICRO_OHMS) && V3v3_SENSOR_SLOT >= VBUS_SENSOR_SLOT
#error "the logic 5 V split needs the 3V3 slot read before the VBUS slot"
#endif
#ifdef I2C_BOARD_PAC1954_VSENSE_OFFSET_MICRO_VOLTS
static const float board_pac1954_vsense_offset_micro_volts[I2C_BOARD_PAC1954_SENSOR_COUNT] =
    I2C_BOARD_PAC1954_VSENSE_OFFSET_MICRO_VOLTS;
#endif

#if CC_HAS_USB_PD_POWER
/**
 * Keep an eye on the USB-C PD input, which powers everything on this board.
 *
 * Nothing on the PD sink reaches the RP2350, so the contract can only be read
 * from the input voltage: about 5 V or about 12 V, set by the board's jumpers.
 * Log it once it's known, and warn (rate limited) when the board's total draw
 * gets close to the 3 A the contract allows. Pure arithmetic on values already
 * read, so it's safe in the sensor callback.
 */
static void usb_pd_check(void) {
    static bool contract_logged = false;
    static bool last_contract_was_12v = false;
    static bool current_warning_given = false;
    static TickType_t last_current_warning = 0;

    const float volts = sensor_power_data[USB_IN_SENSOR_SLOT].voltage;
    const float amps = sensor_power_data[USB_IN_SENSOR_SLOT].current;

    // The PAC1954 hasn't produced a first sample yet
    if (volts < USB_PD_CONTRACT_MIN_VOLTAGE) {
        return;
    }

    const bool is_12v = volts >= USB_PD_12V_CONTRACT_MIN_VOLTAGE;
    if (!contract_logged || is_12v != last_contract_was_12v) {
        info("USB-C PD: running on the %s contract (input reads %.2fV); the motor rail is the same voltage",
             is_12v ? "12V" : "5V", volts);
        contract_logged = true;
        last_contract_was_12v = is_12v;
    }

    if (amps > USB_PD_CURRENT_WARNING_AMPS) {
        const TickType_t now = xTaskGetTickCount();
        if (!current_warning_given ||
            (now - last_current_warning) >= pdMS_TO_TICKS(USB_PD_CURRENT_WARNING_INTERVAL_MS)) {
            warning("USB-C PD: the board is drawing %.2fA, close to the 3A the contract allows", amps);
            current_warning_given = true;
            last_current_warning = now;
        }
    }
}
#endif

/**
 * This timer is called to read the i2c-based sensors and update our global state.
 *
 * Due to the nature of i2c, this one isn't called as often as the SPI sensor loop. It
 * reads the temperature and the amount of current our motors are drawing.
 */
TimerHandle_t i2c_sensor_read_timer = NULL;

#ifdef CC_VER2
/**
 * Same as the above, but for SPI.
 *
 * This one is much faster than the I2C timer. The main thing on it is the sensor to read
 * the position of the servos.
 */
TimerHandle_t spi_sensor_read_timer = NULL;
#endif

/**
 * Set up the sensors
 *
 * Note that this requires the i2c bus to be initialized first. (ie, call `setup_i2c()` first)
 */
void sensor_init() {

    debug("initializing sensors");

    // If these aren't true, very bad things will happen
    configASSERT(i2c_setup_completed);
#ifdef CC_VER2
    configASSERT(spi_setup_completed);
#endif

    // Set up the filter for the board temperature
    board_temperature = 66.6;

    // Initialize the motor power data metrics
    for (int i = 0; i < I2C_PAC1954_SENSOR_COUNT; i++) {
        sensor_power_data[i].voltage = 0.0f;
        sensor_power_data[i].current = 0.0f;
        sensor_power_data[i].power = 0.0f;
    }
}

void sensor_start() {

    debug("starting sensors");

    // Create the timer that reads the i2c sensors
    i2c_sensor_read_timer = xTimerCreate("I2C Sensor Read Timer",                 // Timer name
                                         pdMS_TO_TICKS(SENSOR_I2C_TIMER_TIME_MS), // Fire every SENSOR_TIMER_TIME_MS
                                         pdTRUE,                                  // Auto-reload
                                         (void *)0,                               // Timer ID (not used here)
                                         i2c_sensor_read_timer_callback           // Callback function
    );

    // Make sure this gets created
    configASSERT(i2c_sensor_read_timer != NULL);

    // Start the timer
    xTimerStart(i2c_sensor_read_timer, SENSOR_I2C_TIMER_TIME_MS / 2);

    info("started i2c sensor read timer");

#ifdef CC_VER2
    // Create the timer that reads the spi sensors
    spi_sensor_read_timer = xTimerCreate("SPI Sensor Read Timer",                 // Timer name
                                         pdMS_TO_TICKS(SENSOR_SPI_TIMER_TIME_MS), // Fire every SENSOR_SPI_TIMER_TIME_MS
                                         pdTRUE,                                  // Auto-reload
                                         (void *)0,                               // Timer ID (not used here)
                                         spi_sensor_read_timer_callback           // Callback function
    );

    // Make sure this gets created
    configASSERT(spi_sensor_read_timer != NULL);

    // Start the timer, saying that it's okay to wait half the allowed time before starting
    xTimerStart(spi_sensor_read_timer, pdMS_TO_TICKS(SENSOR_SPI_TIMER_TIME_MS) / 2);

    info("started spi sensor read timer");
#endif
}

/*
 * Note to future me! 😅
 *
 * There is only one I2C bus, and it has no mutex. Everything that touches it
 * must run in the FreeRTOS timer-daemon task so the callbacks are serialized
 * by the daemon itself - that single-owner rule is what keeps the bus safe.
 *
 * Two things rely on this: this sensor read callback, and the power-on hours
 * odometer's persist timer (see eeprom.c). Both are software timers, so they
 * can never run at the same time. The real hazard - the thing that *will* end
 * badly - is moving any I2C access into its own task without first adding a
 * bus mutex. So: keep the sensor reads in this one callback, and never let
 * I2C escape the timer daemon.
 */

void i2c_sensor_read_timer_callback(TimerHandle_t xTimer) {

    // We don't use this on this timer
    (void)xTimer;

    board_temperature = mcp9808_read_temperature_f(SENSORS_I2C_BUS, I2C_DEVICE_MCP9808);
    //    verbose("board temperature: %.2fF", board_temperature);

    int i = 0;
    // Read the power data for all of our sensors

#ifdef CC_VER2
    for (; i < I2C_MOTOR0_PAC1954_SENSOR_COUNT; i++) {
        sensor_power_data[i].voltage = pac1954_read_voltage(I2C_MOTOR0_PAC1954, i);
        sensor_power_data[i].current = pac1954_read_current(I2C_MOTOR0_PAC1954, i);
        sensor_power_data[i].power = pac1954_read_power(I2C_MOTOR0_PAC1954, i);
    }
    //    verbose("motor0 power data: %f %f %f %f",
    //            sensor_power_data[0].power,
    //            sensor_power_data[1].power,
    //            sensor_power_data[2].power,
    //            sensor_power_data[3].power);

    for (; i < I2C_MOTOR1_PAC1954_SENSOR_COUNT; i++) {
        sensor_power_data[i].voltage = pac1954_read_voltage(I2C_MOTOR1_PAC1954, i);
        sensor_power_data[i].current = pac1954_read_current(I2C_MOTOR1_PAC1954, i);
        sensor_power_data[i].power = pac1954_read_power(I2C_MOTOR1_PAC1954, i);
    }
//    verbose("motor1 power data: %f %f %f %f",
//            sensor_power_data[4].power,
//            sensor_power_data[5].power,
//            sensor_power_data[6].power,
//            sensor_power_data[7].power);
#endif

    for (; i < I2C_BOARD_PAC1954_SENSOR_COUNT; i++) {
        sensor_power_data[i].voltage = pac1954_read_voltage(I2C_BOARD_PAC1954, i);
        sensor_power_data[i].current = pac1954_read_current(I2C_BOARD_PAC1954, i);
        sensor_power_data[i].power = pac1954_read_power(I2C_BOARD_PAC1954, i);

#ifdef I2C_BOARD_PAC1954_VSENSE_OFFSET_MICRO_VOLTS
        // Remove the channel's sense-voltage offset, as the current it would
        // show through the nominal shunt, before the shunt correction below.
        // Readings are unipolar, so an idle channel clamps at zero.
        const float offset_amps =
            board_pac1954_vsense_offset_micro_volts[i] / I2C_BOARD_PAC1954_NOMINAL_SHUNT_MICRO_OHMS;
        sensor_power_data[i].current -= offset_amps;
        sensor_power_data[i].power -= offset_amps * sensor_power_data[i].voltage;
        if (sensor_power_data[i].current < 0.0f) {
            sensor_power_data[i].current = 0.0f;
        }
        if (sensor_power_data[i].power < 0.0f) {
            sensor_power_data[i].power = 0.0f;
        }
#endif

#if defined(I2C_BOARD_PAC1954_VBUS_LDO_SHUNT_MICRO_OHMS)
        if (i == VBUS_SENSOR_SLOT) {
            // Logic 5 V feeds both the pixels and the 3V3 regulator, and the two
            // shares see different shunt resistances (see config.h). The sense
            // voltage is the sum of both shares, and the 3V3 channel (already
            // corrected) gives the regulator's share, so the rest is pixels.
            const float nominal_amps = sensor_power_data[i].current;
            const float sense_micro_volts = nominal_amps * I2C_BOARD_PAC1954_NOMINAL_SHUNT_MICRO_OHMS;
            const float ldo_amps = sensor_power_data[V3v3_SENSOR_SLOT].current;
            float pixel_amps = (sense_micro_volts - ldo_amps * I2C_BOARD_PAC1954_VBUS_LDO_SHUNT_MICRO_OHMS) /
                               board_pac1954_effective_shunt_micro_ohms[i];
            if (pixel_amps < 0.0f) {
                pixel_amps = 0.0f;
            }
            const float corrected_amps = ldo_amps + pixel_amps;
            sensor_power_data[i].power =
                nominal_amps > 0.0f ? sensor_power_data[i].power * (corrected_amps / nominal_amps) : 0.0f;
            sensor_power_data[i].current = corrected_amps;
            continue;
        }
#endif

#ifdef I2C_BOARD_PAC1954_EFFECTIVE_SHUNT_MICRO_OHMS
        // The driver's current and power assume the nominal shunt. Correct each
        // channel for the resistance it really sees (see config.h).
        const float shunt_scale =
            I2C_BOARD_PAC1954_NOMINAL_SHUNT_MICRO_OHMS / board_pac1954_effective_shunt_micro_ohms[i];
        sensor_power_data[i].current *= shunt_scale;
        sensor_power_data[i].power *= shunt_scale;
#endif
    }
    //    verbose("board power data: %f %f %f %f",
    //            sensor_power_data[8].power,
    //            sensor_power_data[9].power,
    //            sensor_power_data[10].power,
    //            sensor_power_data[11].power);

    // Send refresh command to get fresh data for next pass
#ifdef CC_VER2
    pac1954_refresh(I2C_MOTOR0_PAC1954);
    pac1954_refresh(I2C_MOTOR1_PAC1954);
#endif

    pac1954_refresh(I2C_BOARD_PAC1954);

#if USE_POWER_HOURS
    // Feed the freshly-read motor-power-rail voltage to the odometer so it can
    // tally motor-powered time. This is pure arithmetic - no bus access - so
    // it is safe to do here in the sensor callback.
    eeprom_hours_motor_sample(sensor_power_data[INCOMING_MOTOR_POWER_SENSOR_SLOT].voltage);
#endif

#if CC_HAS_DYNAMIXEL
    // Watch the motor power rail for a cut-and-restore so we can re-init the
    // Dynamixel servos when power comes back. Pure arithmetic - no bus access -
    // so it is safe to do here in the sensor callback.
    controller_motor_power_sample(sensor_power_data[INCOMING_MOTOR_POWER_SENSOR_SLOT].voltage);
#endif

#if CC_HAS_USB_PD_POWER
    usb_pd_check();
#endif

    i2c_timer_count += 1;
}

#ifdef CC_VER2
void spi_sensor_read_timer_callback(TimerHandle_t xTimer) {

    // We don't use this on this timer
    (void)xTimer;

    // Read all the pins and update the filter map
    for (int i = 0; i < CONTROLLER_MOTORS_PER_MODULE; i++) {

        // Read the ADC value
        u16 adc_value = adc_read(i, SENSORS_SPI_CS_PIN);

        // Update the filter
        analog_filter_update(&sensed_motor_position[i], adc_value);
    }

    spi_timer_count += 1;

    if (spi_timer_count % SENSORS_SPI_LOG_CYCLES == 0) {
        debug("sensed motor positions: %u %u %u %u %u %u %u %u", analog_filter_get_value(&sensed_motor_position[0]),
              analog_filter_get_value(&sensed_motor_position[1]), analog_filter_get_value(&sensed_motor_position[2]),
              analog_filter_get_value(&sensed_motor_position[3]), analog_filter_get_value(&sensed_motor_position[4]),
              analog_filter_get_value(&sensed_motor_position[5]), analog_filter_get_value(&sensed_motor_position[6]),
              analog_filter_get_value(&sensed_motor_position[7]));
    }
}
#endif
