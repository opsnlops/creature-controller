

#include <string>
#include <vector>

#include "controller-config.h"

#include "creature/logging/Logger.h"
#include "io/handlers/BoardSensorHandler.h"
#include "server/BoardSensorReportMessage.h"
#include "server/ServerMessage.h"
#include "util/MessageQueue.h"
#include "util/string_utils.h"
#include "watchdog/WatchdogGlobals.h"

/*
 * This is the message from the firmware (tab separated):
 *    0       1           2                     3                      4                    5
 * BSENSE  TEMP %.2f  VBUS %.3f %.3f %.3f  MP_IN %.3f %.3f %.3f  3V3 %.3f %.3f %.3f  USB_IN %.3f %.3f %.3f
 *
 * Each power field is a name followed by volts, amps and watts. HW3 and HW4
 * send fields 2-4; HW5 adds USB_IN, the USB-C PD input that powers the board.
 */

namespace creatures {

namespace {
// BSENSE, TEMP, then at least the three power fields every board sends
constexpr std::size_t BOARD_SENSOR_MIN_TOKENS = 5;
constexpr std::size_t BOARD_SENSOR_FIRST_POWER_TOKEN = 2;
} // namespace

BoardSensorHandler::BoardSensorHandler(
    std::shared_ptr<Logger> logger,
    std::shared_ptr<MessageQueue<creatures::server::ServerMessage>> websocketOutgoingQueue)
    : websocketOutgoingQueue(websocketOutgoingQueue), logger(logger) {
    logger->info("BoardSensorHandler created!");
}

void BoardSensorHandler::handle(std::shared_ptr<Logger> handleLogger, const std::vector<std::string> &tokens) {

    handleLogger->debug("received board sensor report");

    if (tokens.size() < BOARD_SENSOR_MIN_TOKENS) {
        handleLogger->error("Invalid number of tokens in a board sensor message message: {}", tokens.size());
        return;
    }

    auto temperature = tokens[1];
    double boardTemperature = 0.0;

    std::vector<std::string> split = splitString(temperature);
    if (split.size() != 2) {
        handleLogger->warn("expected two tokens in a temperature sensor report, got: {}", temperature);
        return;
    }
    boardTemperature = stringToDouble(split[1]);
    handleLogger->debug("Chassis temperature: {:.2f}F", boardTemperature);

    // Update watchdog global temperature
    creatures::watchdog::WatchdogGlobals::updateTemperature(boardTemperature);

    json payloadJson = {
        {"board_temperature", boardTemperature},
    };

    payloadJson["power_reports"] = json::array();

    for (std::size_t i = BOARD_SENSOR_FIRST_POWER_TOKEN; i < tokens.size(); i++) {
        const auto &sensorReport = tokens[i];
        split = splitString(sensorReport);
        if (split.size() != 4) {
            handleLogger->warn("expected four values in a power sensor report, got: {}", sensorReport);
            continue;
        }

        std::string sensorName;

        if (split[0] == "VBUS") {
            sensorName = "vbus";
        } else if (split[0] == "MP_IN") {
            sensorName = "motor_power_in";
        } else if (split[0] == "3V3") {
            sensorName = "3v3";
        } else if (split[0] == "USB_IN") {
            sensorName = "usb_in";
        } else {
            handleLogger->warn("Unknown sensor name: {}", split[0]);
            continue;
        }

        auto voltage = stringToDouble(split[1]);
        auto current = stringToDouble(split[2]);
        auto power = stringToDouble(split[3]);

        json sensorInfo = {
            {"name", sensorName},
            {"voltage", voltage},
            {"current", current},
            {"power", power},
        };

        payloadJson["power_reports"].push_back(sensorInfo);

        handleLogger->debug("Sensor {}: voltage: {:.2f}V, current: {:.2f}A, power: {:.2f}W", sensorName, voltage,
                            current, power);

        // Update watchdog global power draw for motor power sensor
        if (sensorName == "motor_power_in") {
            creatures::watchdog::WatchdogGlobals::updatePowerDraw(power);
        }
    }

    // Send the message to the websocket
    auto message = creatures::server::BoardSensorReportMessage(logger, payloadJson);
    websocketOutgoingQueue->push(message);
}

} // namespace creatures