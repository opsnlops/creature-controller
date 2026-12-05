#include "sensors/HostSensors.h"

#include <algorithm>
#include <charconv>
#include <fstream>
#include <map>
#include <system_error>

namespace creatures::sensors {

namespace {

namespace fs = std::filesystem;

// Temperature chips we report, and the name each one is reported under
const std::map<std::string, std::string> TEMPERATURE_CHIPS = {
    {"jc42", "board"},
    {"cpu_thermal", "cpu"},
    {"rp1_adc", "rp1"},
};

constexpr const char *POWER_MONITOR_CHIP = "pac1954";
constexpr const char *UNDERVOLTAGE_CHIP = "rpi_volt";

// The kernel's pwm-fan driver, which drives the Pi 5 / CM5 fan connector
constexpr const char *FAN_CHIP = "pwmfan";
constexpr const char *FAN_NAME = "cpu";

// hwmon pwm values run from 0 to 255
constexpr double PWM_MAX = 255.0;

// hwmon channels are numbered from 1; this is far more than any chip we read has
constexpr int MAX_CHANNELS = 16;

std::optional<std::string> readLine(const fs::path &path) {
    std::ifstream file(path);
    if (!file) {
        return std::nullopt;
    }
    std::string line;
    if (!std::getline(file, line)) {
        return std::nullopt;
    }
    while (!line.empty() && (line.back() == '\n' || line.back() == '\r' || line.back() == ' ')) {
        line.pop_back();
    }
    return line;
}

// hwmon values are integers in milli-units (or micro-units for power)
std::optional<long long> readInteger(const fs::path &path) {
    auto line = readLine(path);
    if (!line || line->empty()) {
        return std::nullopt;
    }
    long long value = 0;
    auto [end, error] = std::from_chars(line->data(), line->data() + line->size(), value);
    if (error != std::errc{} || end != line->data() + line->size()) {
        return std::nullopt;
    }
    return value;
}

double celsiusToFahrenheit(double celsius) { return celsius * 9.0 / 5.0 + 32.0; }

void readTemperatures(const fs::path &device, const std::string &defaultName, HostSensorSnapshot &snapshot) {
    for (int channel = 1; channel <= MAX_CHANNELS; channel++) {
        auto milliCelsius = readInteger(device / ("temp" + std::to_string(channel) + "_input"));
        if (!milliCelsius) {
            continue;
        }
        auto name = readLine(device / ("temp" + std::to_string(channel) + "_label"));
        if (!name || name->empty()) {
            name = channel == 1 ? defaultName : defaultName + " " + std::to_string(channel);
        }
        snapshot.temperatures.push_back({*name, celsiusToFahrenheit(static_cast<double>(*milliCelsius) / 1000.0)});
    }
}

void readPowerChannels(const fs::path &device, HostSensorSnapshot &snapshot) {
    for (int channel = 1; channel <= MAX_CHANNELS; channel++) {
        const auto number = std::to_string(channel);
        auto milliVolts = readInteger(device / ("in" + number + "_input"));
        auto milliAmps = readInteger(device / ("curr" + number + "_input"));
        auto microWatts = readInteger(device / ("power" + number + "_input"));
        if (!milliVolts || !milliAmps || !microWatts) {
            continue;
        }
        auto name = readLine(device / ("in" + number + "_label"));
        if (!name || name->empty()) {
            name = device.filename().string() + " channel " + number;
        }
        snapshot.powerReadings.push_back({*name, static_cast<double>(*milliVolts) / 1000.0,
                                          static_cast<double>(*milliAmps) / 1000.0,
                                          static_cast<double>(*microWatts) / 1000000.0});
    }
}

void readFans(const fs::path &device, HostSensorSnapshot &snapshot) {
    for (int channel = 1; channel <= MAX_CHANNELS; channel++) {
        const auto number = std::to_string(channel);
        auto rpm = readInteger(device / ("fan" + number + "_input"));
        auto pwm = readInteger(device / ("pwm" + number));
        if (!rpm && !pwm) {
            continue;
        }
        auto name = readLine(device / ("fan" + number + "_label"));
        if (!name || name->empty()) {
            name = channel == 1 ? std::string(FAN_NAME) : std::string(FAN_NAME) + " " + number;
        }
        HostFan fan{*name, rpm, std::nullopt};
        if (pwm) {
            fan.pwmPercent = std::clamp(static_cast<double>(*pwm) / PWM_MAX * 100.0, 0.0, 100.0);
        }
        snapshot.fans.push_back(fan);
    }
}

} // namespace

HostSensorSnapshot readHostSensors(const fs::path &hwmonRoot) {
    HostSensorSnapshot snapshot;

    std::error_code error;
    std::vector<fs::path> devices;
    for (const auto &entry : fs::directory_iterator(hwmonRoot, error)) {
        devices.push_back(entry.path());
    }
    if (error) {
        return snapshot;
    }

    // Report in a stable order. Sort hwmon2 before hwmon10.
    std::sort(devices.begin(), devices.end(), [](const fs::path &a, const fs::path &b) {
        const auto nameA = a.filename().string();
        const auto nameB = b.filename().string();
        if (nameA.size() != nameB.size()) {
            return nameA.size() < nameB.size();
        }
        return nameA < nameB;
    });

    for (const auto &device : devices) {
        auto chip = readLine(device / "name");
        if (!chip) {
            continue;
        }

        if (auto temperatureChip = TEMPERATURE_CHIPS.find(*chip); temperatureChip != TEMPERATURE_CHIPS.end()) {
            readTemperatures(device, temperatureChip->second, snapshot);
        } else if (*chip == POWER_MONITOR_CHIP) {
            readPowerChannels(device, snapshot);
        } else if (*chip == FAN_CHIP) {
            readFans(device, snapshot);
        } else if (*chip == UNDERVOLTAGE_CHIP) {
            if (auto alarm = readInteger(device / "in0_lcrit_alarm")) {
                snapshot.undervoltage = snapshot.undervoltage.value_or(false) || *alarm != 0;
            }
        }
    }

    return snapshot;
}

nlohmann::json hostSensorSnapshotToJson(const HostSensorSnapshot &snapshot) {
    nlohmann::json payload = {
        {"temperatures", nlohmann::json::array()},
        {"power_reports", nlohmann::json::array()},
        {"fans", nlohmann::json::array()},
    };

    for (const auto &temperature : snapshot.temperatures) {
        payload["temperatures"].push_back({{"name", temperature.name}, {"temperature_f", temperature.temperatureF}});
    }

    for (const auto &reading : snapshot.powerReadings) {
        payload["power_reports"].push_back({
            {"name", reading.name},
            {"voltage", reading.voltage},
            {"current", reading.current},
            {"power", reading.power},
        });
    }

    for (const auto &fan : snapshot.fans) {
        nlohmann::json entry = {{"name", fan.name}};
        if (fan.rpm) {
            entry["rpm"] = *fan.rpm;
        }
        if (fan.pwmPercent) {
            entry["pwm_percent"] = *fan.pwmPercent;
        }
        payload["fans"].push_back(entry);
    }

    if (snapshot.undervoltage) {
        payload["undervoltage"] = *snapshot.undervoltage;
    }

    return payload;
}

} // namespace creatures::sensors
