#include <numeric>
#include <string>
#include <vector>

#include "config/UARTDevice.h"
#include "controller/Controller.h"
#include "controller/commands/tokens/ServoConfig.h"
#include "creature/MotorType.h"
#include "creature/logging/Logger.h"
#include "util/Result.h"

#include "ServoModuleConfiguration.h"

namespace creatures::commands {

ServoModuleConfiguration::ServoModuleConfiguration(std::shared_ptr<Logger> logger) : logger(logger) {
    this->servoConfigurations = std::vector<ServoConfig>();
    logger->debug("ServoModuleConfiguration created - ready to gather servo configs!");
}

Result<bool> ServoModuleConfiguration::getServoConfigurations(const std::shared_ptr<Controller> &controller,
                                                              creatures::config::UARTDevice::module_name module,
                                                              u32 firmwareVer) {

    // Remember the firmware version so addServoConfig() can reject motor types
    // this firmware can't drive (see the Dynamixel gate below).
    this->firmwareVersion = firmwareVer;

    if (!controller) {
        const auto errorMessage = "Controller is null in getServoConfigurations";
        logger->error(errorMessage);
        return Result<bool>{ControllerError(ControllerError::InvalidConfiguration, errorMessage)};
    }

    auto configResult = controller->getServoConfigs(module);
    if (!configResult.isSuccess()) {
        const auto errorMessage =
            fmt::format("Failed to get servo configurations: {}", configResult.getError()->getMessage());
        logger->error(errorMessage);
        return Result<bool>{ControllerError(ControllerError::InvalidConfiguration, errorMessage)};
    }

    auto configs = configResult.getValue().value();
    logger->debug("got {} servo configurations for module {}", configs.size(),
                  creatures::config::UARTDevice::moduleNameToString(module));

    // Clear any existing configurations before adding new ones
    servoConfigurations.clear();

    // Add each configuration
    for (const auto &config : configs) {
        if (auto addResult = this->addServoConfig(config); !addResult.isSuccess()) {
            // If any config fails to add, return the error
            return addResult;
        }
    }

    return Result<bool>{true};
}

Result<bool> ServoModuleConfiguration::addServoConfig(const ServoConfig &servoConfig) {

    // Dynamixel motors require firmware that supports them (version 4+, i.e. a
    // HW4 or HW5 board). Refuse to add one to a config bound for older firmware so we
    // never send a DYNAMIXEL token a HW3 board can't parse.
    if (servoConfig.getOutputLocation().type == creatures::creature::motor_type::dynamixel &&
        firmwareVersion < DYNAMIXEL_MIN_FIRMWARE_VERSION) {
        const auto errorMessage =
            fmt::format("Configuration contains a Dynamixel motor (pin {}), but the attached firmware is version {}, "
                        "which has no Dynamixel support (requires version {}+). This creature needs HW4 or HW5 "
                        "hardware.",
                        servoConfig.getOutputHeader(), firmwareVersion, DYNAMIXEL_MIN_FIRMWARE_VERSION);
        logger->error(errorMessage);
        return Result<bool>{ControllerError(ControllerError::IncompatibleHardware, errorMessage)};
    }

    // Standard (PWM) servos need a board with PWM outputs. HW5 (version 5) is
    // Dynamixel only, and its firmware rejects a SERVO token, so catch it here
    // with a clearer message.
    if (servoConfig.getOutputLocation().type == creatures::creature::motor_type::servo &&
        firmwareVersion > STANDARD_SERVO_MAX_FIRMWARE_VERSION) {
        const auto errorMessage =
            fmt::format("Configuration contains a standard servo (pin {}), but the attached firmware is version {}, "
                        "whose board has no standard servo outputs (version {} is the last that has them). This "
                        "creature needs HW3 or HW4 hardware, or Dynamixel motors.",
                        servoConfig.getOutputHeader(), firmwareVersion, STANDARD_SERVO_MAX_FIRMWARE_VERSION);
        logger->error(errorMessage);
        return Result<bool>{ControllerError(ControllerError::IncompatibleHardware, errorMessage)};
    }

    // Check for duplicate output positions (compared by module, pin, AND motor type)
    for (const auto &existingConfig : servoConfigurations) {
        if (existingConfig.getOutputLocation() == servoConfig.getOutputLocation()) {
            const auto errorMessage = fmt::format(
                "Duplicate output position (pin {}, type {}): servo "
                "configurations must be unique",
                servoConfig.getOutputHeader(),
                servoConfig.getOutputLocation().type == creatures::creature::motor_type::dynamixel ? "dynamixel"
                                                                                                   : "servo");
            logger->error(errorMessage);
            return Result<bool>{ControllerError(ControllerError::InvalidConfiguration, errorMessage)};
        }
    }

    this->servoConfigurations.push_back(servoConfig);
    logger->trace("Added servo config: {}", servoConfig.toString());

    return Result<bool>{true};
}

std::string ServoModuleConfiguration::toMessage() {

    // Make sure we have configurations to send
    if (servoConfigurations.empty()) {
        logger->warn("No servo configurations to send - did you forget to call getServoConfigurations()?");
        return "CONFIG"; // Send empty config message
    }

    // Start the message with the 'CONFIG' command prefix
    std::string message = "CONFIG";

    // Add each servo configuration separated by tabs
    for (const auto &config : servoConfigurations) {
        message += '\t' + config.toString();
    }

    logger->info("servo config message ready for transmission to firmware: {}", message);
    return message;
}

} // namespace creatures::commands