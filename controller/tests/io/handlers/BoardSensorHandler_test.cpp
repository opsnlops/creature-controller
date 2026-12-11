#include <chrono>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include "io/handlers/BoardSensorHandler.h"
#include "server/ServerMessage.h"
#include "util/MessageQueue.h"

#include "mocks/logging/MockLogger.h"

using json = nlohmann::json;

namespace {

// Parses BSENSE reports the way the firmware sends them, already split on tabs
class BoardSensorHandlerTest : public ::testing::Test {
  protected:
    void SetUp() override {
        logger = std::make_shared<creatures::NiceMockLogger>();
        queue = std::make_shared<creatures::MessageQueue<creatures::server::ServerMessage>>();
        handler = std::make_unique<creatures::BoardSensorHandler>(logger, queue);
    }

    // Pop the report the handler queued for the server and return its payload
    json nextPayload() {
        auto message = queue->pop_timeout(std::chrono::milliseconds(100));
        EXPECT_TRUE(message.has_value());
        if (!message.has_value()) {
            return json{};
        }
        auto text = message->toWebSocketMessage("test-creature");
        EXPECT_TRUE(text.isSuccess());
        auto parsed = json::parse(text.getValue().value());
        EXPECT_EQ(parsed["command"], "board-sensor-report");
        return parsed["payload"];
    }

    static std::vector<std::string> hw4Report() {
        return {"BSENSE", "TEMP 85.10", "VBUS 5.020 0.210 1.054", "MP_IN 5.010 1.500 7.515", "3V3 3.300 0.080 0.264"};
    }

    std::shared_ptr<creatures::NiceMockLogger> logger;
    std::shared_ptr<creatures::MessageQueue<creatures::server::ServerMessage>> queue;
    std::unique_ptr<creatures::BoardSensorHandler> handler;
};

TEST_F(BoardSensorHandlerTest, ParsesTheThreePowerFieldsFromHw4) {
    handler->handle(logger, hw4Report());

    const auto payload = nextPayload();
    EXPECT_DOUBLE_EQ(payload["board_temperature"].get<double>(), 85.10);
    ASSERT_EQ(payload["power_reports"].size(), 3u);
    EXPECT_EQ(payload["power_reports"][0]["name"], "vbus");
    EXPECT_EQ(payload["power_reports"][1]["name"], "motor_power_in");
    EXPECT_DOUBLE_EQ(payload["power_reports"][1]["current"].get<double>(), 1.5);
    EXPECT_EQ(payload["power_reports"][2]["name"], "3v3");
}

// HW5 appends the USB-C PD input after the fields every board sends
TEST_F(BoardSensorHandlerTest, ParsesTheUsbInputFromHw5) {
    auto tokens = hw4Report();
    tokens.emplace_back("USB_IN 12.050 2.100 25.305");
    handler->handle(logger, tokens);

    const auto payload = nextPayload();
    ASSERT_EQ(payload["power_reports"].size(), 4u);
    const auto &usbIn = payload["power_reports"][3];
    EXPECT_EQ(usbIn["name"], "usb_in");
    EXPECT_DOUBLE_EQ(usbIn["voltage"].get<double>(), 12.05);
    EXPECT_DOUBLE_EQ(usbIn["current"].get<double>(), 2.1);
    EXPECT_DOUBLE_EQ(usbIn["power"].get<double>(), 25.305);
}

TEST_F(BoardSensorHandlerTest, SkipsAnUnknownPowerField) {
    auto tokens = hw4Report();
    tokens.emplace_back("MYSTERY 1.000 2.000 3.000");
    handler->handle(logger, tokens);

    EXPECT_EQ(nextPayload()["power_reports"].size(), 3u);
}

TEST_F(BoardSensorHandlerTest, IgnoresAShortReport) {
    handler->handle(logger, {"BSENSE", "TEMP 85.10", "VBUS 5.020 0.210 1.054"});

    EXPECT_FALSE(queue->pop_timeout(std::chrono::milliseconds(10)).has_value());
}

} // namespace
