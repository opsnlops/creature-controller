#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace creatures::sensors {

/**
 * The default location of the kernel's hwmon devices
 */
inline constexpr const char *DEFAULT_HWMON_ROOT = "/sys/class/hwmon";

struct HostTemperature {
    std::string name;
    double temperatureF;
};

struct HostFan {
    std::string name;
    std::optional<long long> rpm;     // from the tachometer; empty if the fan has none
    std::optional<double> pwmPercent; // drive level, 0-100
};

struct HostPowerReading {
    std::string name;
    double voltage; // volts
    double current; // amperes
    double power;   // watts
};

/**
 * One reading of every sensor on the host computer the controller runs on
 * (as opposed to the controller board inside the creature, which reports
 * through the firmware's BSENSE message)
 */
struct HostSensorSnapshot {
    std::vector<HostTemperature> temperatures;
    std::vector<HostPowerReading> powerReadings;
    std::vector<HostFan> fans;

    // From rpi_volt; empty if the host has no undervoltage sensor
    std::optional<bool> undervoltage;

    [[nodiscard]] bool empty() const {
        return temperatures.empty() && powerReadings.empty() && fans.empty() && !undervoltage.has_value();
    }
};

/**
 * Read the host's sensors from hwmon.
 *
 * Devices are found by their hwmon name rather than their hwmonN index, which
 * is not stable across boots. Every call rediscovers them, so a driver that
 * loads after the controller starts is picked up. A reading that can't be
 * read is left out rather than reported as zero.
 *
 *  - pac1954: each channel becomes a power reading named by its device-tree label
 *  - jc42, cpu_thermal, rp1_adc: temperatures named "board", "cpu" and "rp1"
 *  - pwmfan: the fan on the Pi 5 / CM5 fan connector, named "cpu"
 *  - rpi_volt: the undervoltage alarm
 *
 * A missing root (macOS, or a host without hwmon) gives an empty snapshot.
 */
HostSensorSnapshot readHostSensors(const std::filesystem::path &hwmonRoot = DEFAULT_HWMON_ROOT);

/**
 * The payload of a host-sensor-report message
 */
nlohmann::json hostSensorSnapshotToJson(const HostSensorSnapshot &snapshot);

} // namespace creatures::sensors
