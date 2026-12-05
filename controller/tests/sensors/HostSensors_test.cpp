#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <random>
#include <string>

#include <gtest/gtest.h>

#include <nlohmann/json.hpp>

#include "mocks/logging/MockLogger.h"
#include "sensors/HostSensorMonitor.h"
#include "sensors/HostSensors.h"
#include "server/ServerMessage.h"
#include "util/MessageQueue.h"

namespace creatures::sensors {

namespace {

namespace fs = std::filesystem;

constexpr const char *CREATURE_ID = "56665920-98f7-11f1-9c92-2ccf67b00612";

// Builds a fake /sys/class/hwmon tree for each test
class HostSensorsTest : public ::testing::Test {
  protected:
    void SetUp() override {
        std::random_device random;
        root = fs::temp_directory_path() / ("host-sensors-test-" + std::to_string(random()));
        fs::create_directories(root);
    }

    void TearDown() override { fs::remove_all(root); }

    void write(const std::string &device, const std::string &file, const std::string &contents) {
        fs::create_directories(root / device);
        std::ofstream(root / device / file) << contents << "\n";
    }

    // The sensors on a rev B Creature CM5 Carrier, as read from the real board
    void makeCm5Board() {
        write("hwmon0", "name", "cpu_thermal");
        write("hwmon0", "temp1_input", "44650");

        write("hwmon1", "name", "rp1_adc");
        write("hwmon1", "in1_input", "588");
        write("hwmon1", "temp1_input", "55472");

        write("hwmon2", "name", "rpi_volt");
        write("hwmon2", "in0_lcrit_alarm", "0");

        write("hwmon3", "name", "jc42");
        write("hwmon3", "temp1_input", "32812");

        const char *labels[] = {"Board In", "CM5 5V", "Character", "PoE"};
        const char *volts[] = {"24010", "5122", "0", "24034"};
        const char *amps[] = {"157", "593", "0", "128"};
        const char *watts[] = {"3772124", "3039266", "7156", "3084110"};
        write("hwmon4", "name", "pac1954");
        for (int i = 0; i < 4; i++) {
            const auto n = std::to_string(i + 1);
            write("hwmon4", "in" + n + "_label", labels[i]);
            write("hwmon4", "curr" + n + "_label", labels[i]);
            write("hwmon4", "power" + n + "_label", labels[i]);
            write("hwmon4", "in" + n + "_input", volts[i]);
            write("hwmon4", "curr" + n + "_input", amps[i]);
            write("hwmon4", "power" + n + "_input", watts[i]);
        }
    }

    fs::path root;
};

TEST_F(HostSensorsTest, ReadsTheCm5Board) {
    makeCm5Board();

    auto snapshot = readHostSensors(root);

    ASSERT_EQ(snapshot.temperatures.size(), 3u);
    EXPECT_EQ(snapshot.temperatures[0].name, "cpu");
    EXPECT_NEAR(snapshot.temperatures[0].temperatureF, 112.37, 0.01);
    EXPECT_EQ(snapshot.temperatures[1].name, "rp1");
    EXPECT_EQ(snapshot.temperatures[2].name, "board");
    EXPECT_NEAR(snapshot.temperatures[2].temperatureF, 91.06, 0.01);

    ASSERT_EQ(snapshot.powerReadings.size(), 4u);
    EXPECT_EQ(snapshot.powerReadings[0].name, "Board In");
    EXPECT_DOUBLE_EQ(snapshot.powerReadings[0].voltage, 24.010);
    EXPECT_DOUBLE_EQ(snapshot.powerReadings[0].current, 0.157);
    EXPECT_DOUBLE_EQ(snapshot.powerReadings[0].power, 3.772124);
    EXPECT_EQ(snapshot.powerReadings[3].name, "PoE");

    ASSERT_TRUE(snapshot.undervoltage.has_value());
    EXPECT_FALSE(*snapshot.undervoltage);
    EXPECT_TRUE(snapshot.fans.empty());
}

TEST_F(HostSensorsTest, ReadsAPi5WithoutTheCarrier) {
    // A Pi 5 on its own, or any carrier other than the Creature CM5 Carrier:
    // no PAC1954 and no board temperature sensor
    write("hwmon0", "name", "cpu_thermal");
    write("hwmon0", "temp1_input", "50000");
    write("hwmon1", "name", "rp1_adc");
    write("hwmon1", "temp1_input", "52000");
    write("hwmon2", "name", "rpi_volt");
    write("hwmon2", "in0_lcrit_alarm", "0");

    auto snapshot = readHostSensors(root);
    ASSERT_EQ(snapshot.temperatures.size(), 2u);
    EXPECT_EQ(snapshot.temperatures[0].name, "cpu");
    EXPECT_EQ(snapshot.temperatures[1].name, "rp1");
    EXPECT_TRUE(snapshot.powerReadings.empty());
    ASSERT_TRUE(snapshot.undervoltage.has_value());

    auto payload = hostSensorSnapshotToJson(snapshot);
    EXPECT_TRUE(payload["power_reports"].is_array());
    EXPECT_TRUE(payload["power_reports"].empty());
}

TEST_F(HostSensorsTest, ReadsTheFan) {
    write("hwmon0", "name", "cpu_thermal");
    write("hwmon0", "temp1_input", "50000");
    write("hwmon5", "name", "pwmfan");
    write("hwmon5", "fan1_input", "2850");
    write("hwmon5", "pwm1", "102");

    auto snapshot = readHostSensors(root);
    ASSERT_EQ(snapshot.fans.size(), 1u);
    EXPECT_EQ(snapshot.fans[0].name, "cpu");
    EXPECT_EQ(snapshot.fans[0].rpm, 2850);
    ASSERT_TRUE(snapshot.fans[0].pwmPercent.has_value());
    EXPECT_NEAR(*snapshot.fans[0].pwmPercent, 40.0, 0.01);

    auto payload = hostSensorSnapshotToJson(snapshot);
    ASSERT_EQ(payload["fans"].size(), 1u);
    EXPECT_EQ(payload["fans"][0]["name"], "cpu");
    EXPECT_EQ(payload["fans"][0]["rpm"], 2850);
    EXPECT_NEAR(payload["fans"][0]["pwm_percent"].get<double>(), 40.0, 0.01);
}

TEST_F(HostSensorsTest, FanWithoutTachometer) {
    // A two-wire fan has no tachometer, so only the drive level is known
    write("hwmon0", "name", "pwmfan");
    write("hwmon0", "pwm1", "255");

    auto snapshot = readHostSensors(root);
    ASSERT_EQ(snapshot.fans.size(), 1u);
    EXPECT_FALSE(snapshot.fans[0].rpm.has_value());
    EXPECT_DOUBLE_EQ(snapshot.fans[0].pwmPercent.value_or(0.0), 100.0);

    auto payload = hostSensorSnapshotToJson(snapshot);
    EXPECT_FALSE(payload["fans"][0].contains("rpm"));
    EXPECT_TRUE(payload["fans"][0].contains("pwm_percent"));
}

TEST_F(HostSensorsTest, StoppedFanReportsZero) {
    write("hwmon0", "name", "pwmfan");
    write("hwmon0", "fan1_input", "0");
    write("hwmon0", "pwm1", "0");

    auto snapshot = readHostSensors(root);
    ASSERT_EQ(snapshot.fans.size(), 1u);
    EXPECT_EQ(snapshot.fans[0].rpm, 0);
    EXPECT_DOUBLE_EQ(snapshot.fans[0].pwmPercent.value_or(-1.0), 0.0);
}

TEST_F(HostSensorsTest, ReadsAPi4) {
    // No RP1 on a Pi 4
    write("hwmon0", "name", "cpu_thermal");
    write("hwmon0", "temp1_input", "61000");
    write("hwmon1", "name", "rpi_volt");
    write("hwmon1", "in0_lcrit_alarm", "1");

    auto snapshot = readHostSensors(root);
    ASSERT_EQ(snapshot.temperatures.size(), 1u);
    EXPECT_EQ(snapshot.temperatures[0].name, "cpu");
    EXPECT_TRUE(snapshot.powerReadings.empty());
    EXPECT_TRUE(snapshot.undervoltage.value_or(false));
}

TEST_F(HostSensorsTest, MissingRootIsEmpty) {
    auto snapshot = readHostSensors(root / "does-not-exist");
    EXPECT_TRUE(snapshot.empty());
}

TEST_F(HostSensorsTest, IgnoresChipsItDoesNotKnow) {
    write("hwmon0", "name", "nvme");
    write("hwmon0", "temp1_input", "40000");

    EXPECT_TRUE(readHostSensors(root).empty());
}

TEST_F(HostSensorsTest, SortsDevicesNumerically) {
    write("hwmon10", "name", "jc42");
    write("hwmon10", "temp1_input", "30000");
    write("hwmon2", "name", "cpu_thermal");
    write("hwmon2", "temp1_input", "40000");

    auto snapshot = readHostSensors(root);
    ASSERT_EQ(snapshot.temperatures.size(), 2u);
    EXPECT_EQ(snapshot.temperatures[0].name, "cpu");
    EXPECT_EQ(snapshot.temperatures[1].name, "board");
}

TEST_F(HostSensorsTest, SkipsUnreadableValues) {
    makeCm5Board();
    // A driver returns an error string, or the file is missing
    write("hwmon4", "curr2_input", "garbage");
    fs::remove(root / "hwmon0" / "temp1_input");

    auto snapshot = readHostSensors(root);

    ASSERT_EQ(snapshot.powerReadings.size(), 3u);
    EXPECT_EQ(snapshot.powerReadings[1].name, "Character");
    ASSERT_EQ(snapshot.temperatures.size(), 2u);
    EXPECT_EQ(snapshot.temperatures[0].name, "rp1");
}

TEST_F(HostSensorsTest, UnlabelledPowerChannelGetsAName) {
    write("hwmon0", "name", "pac1954");
    write("hwmon0", "in2_input", "5000");
    write("hwmon0", "curr2_input", "100");
    write("hwmon0", "power2_input", "500000");

    auto snapshot = readHostSensors(root);
    ASSERT_EQ(snapshot.powerReadings.size(), 1u);
    EXPECT_EQ(snapshot.powerReadings[0].name, "hwmon0 channel 2");
}

TEST_F(HostSensorsTest, ReportsSecondPowerMonitor) {
    // Rev C adds a second PAC1954; both should be reported
    makeCm5Board();
    write("hwmon5", "name", "pac1954");
    write("hwmon5", "in1_label", "Motors");
    write("hwmon5", "in1_input", "12000");
    write("hwmon5", "curr1_input", "1000");
    write("hwmon5", "power1_input", "12000000");

    auto snapshot = readHostSensors(root);
    ASSERT_EQ(snapshot.powerReadings.size(), 5u);
    EXPECT_EQ(snapshot.powerReadings[4].name, "Motors");
}

TEST_F(HostSensorsTest, UndervoltageAlarm) {
    write("hwmon0", "name", "rpi_volt");
    write("hwmon0", "in0_lcrit_alarm", "1");

    auto snapshot = readHostSensors(root);
    ASSERT_TRUE(snapshot.undervoltage.has_value());
    EXPECT_TRUE(*snapshot.undervoltage);
    EXPECT_FALSE(snapshot.empty());
}

TEST_F(HostSensorsTest, JsonPayload) {
    makeCm5Board();
    auto payload = hostSensorSnapshotToJson(readHostSensors(root));

    ASSERT_EQ(payload["temperatures"].size(), 3u);
    EXPECT_EQ(payload["temperatures"][2]["name"], "board");
    EXPECT_TRUE(payload["temperatures"][2]["temperature_f"].is_number());

    ASSERT_EQ(payload["power_reports"].size(), 4u);
    EXPECT_EQ(payload["power_reports"][1]["name"], "CM5 5V");
    EXPECT_DOUBLE_EQ(payload["power_reports"][1]["voltage"].get<double>(), 5.122);
    EXPECT_DOUBLE_EQ(payload["power_reports"][1]["current"].get<double>(), 0.593);
    EXPECT_DOUBLE_EQ(payload["power_reports"][1]["power"].get<double>(), 3.039266);

    EXPECT_EQ(payload["undervoltage"], false);
}

TEST_F(HostSensorsTest, JsonOmitsUndervoltageWhenUnknown) {
    write("hwmon0", "name", "cpu_thermal");
    write("hwmon0", "temp1_input", "40000");

    auto payload = hostSensorSnapshotToJson(readHostSensors(root));
    EXPECT_FALSE(payload.contains("undervoltage"));
    EXPECT_TRUE(payload["power_reports"].empty());
    EXPECT_TRUE(payload["fans"].is_array());
    EXPECT_TRUE(payload["fans"].empty());
}

TEST_F(HostSensorsTest, MonitorQueuesHostSensorReport) {
    makeCm5Board();
    auto queue = std::make_shared<MessageQueue<server::ServerMessage>>();
    HostSensorMonitor monitor(std::make_shared<NiceMockLogger>(), queue, std::chrono::seconds(1), root);

    EXPECT_TRUE(monitor.reportOnce());

    auto message = queue->pop_timeout(std::chrono::milliseconds(10));
    ASSERT_TRUE(message.has_value());
    auto wire = message->toWebSocketMessage(CREATURE_ID);
    ASSERT_TRUE(wire.isSuccess());
    auto json = nlohmann::json::parse(wire.getValue().value());
    EXPECT_EQ(json["command"], "host-sensor-report");
    EXPECT_EQ(json["payload"]["creature_id"], CREATURE_ID);
    EXPECT_EQ(json["payload"]["power_reports"].size(), 4u);
}

TEST_F(HostSensorsTest, MonitorSendsNothingWithoutSensors) {
    auto queue = std::make_shared<MessageQueue<server::ServerMessage>>();
    HostSensorMonitor monitor(std::make_shared<NiceMockLogger>(), queue, std::chrono::seconds(1), root);

    EXPECT_FALSE(monitor.reportOnce());
    EXPECT_FALSE(queue->pop_timeout(std::chrono::milliseconds(10)).has_value());
}

TEST_F(HostSensorsTest, MonitorStopsPromptly) {
    makeCm5Board();
    auto queue = std::make_shared<MessageQueue<server::ServerMessage>>();
    HostSensorMonitor monitor(std::make_shared<NiceMockLogger>(), queue, std::chrono::hours(1), root);

    monitor.start();
    auto first = queue->pop_timeout(std::chrono::seconds(2));
    EXPECT_TRUE(first.has_value());

    auto started = std::chrono::steady_clock::now();
    monitor.shutdown();
    EXPECT_LT(std::chrono::steady_clock::now() - started, std::chrono::milliseconds(500));
    EXPECT_FALSE(monitor.didShutdownTimeOut());
}

} // namespace

} // namespace creatures::sensors
