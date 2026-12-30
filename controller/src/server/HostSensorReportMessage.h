#pragma once

#include <memory>

#include <nlohmann/json.hpp>
using json = nlohmann::json;

#include "creature/logging/Logger.h"
#include "server/ServerMessage.h"

namespace creatures::server {

/**
 * Sensor readings from the host computer the controller runs on. The
 * controller board inside the creature reports separately, as a
 * board-sensor-report.
 */
class HostSensorReportMessage : public ServerMessage {
  public:
    HostSensorReportMessage(std::shared_ptr<Logger> logger, const json &message) {
        this->logger = logger;
        this->commandType = "host-sensor-report";
        this->message = message;
    }
};

} // namespace creatures::server
