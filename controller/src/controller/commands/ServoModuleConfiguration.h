#pragma once

#include <string>
#include <vector>

#include "controller-config.h"

#include "controller/commands/ICommand.h"
#include "controller/commands/tokens/ServoConfig.h"
#include "creature/logging/Logger.h"
#include "util/Result.h"

// Forward declarations to avoid circular includes
class Controller;

namespace creatures::commands {

/**
 * Creates a configuration message to send to the firmware
 *
 * This command gathers servo configurations from the controller and formats
 * them into a message that the firmware can understand. Keep it simple and
 * reliable, like a well-organized rabbit burrow! 🐰
 */
class ServoModuleConfiguration final : public ICommand {

  public:
    explicit ServoModuleConfiguration(std::shared_ptr<Logger> logger);

    /**
     * Fetch servo configurations from the controller for a specific module
     *
     * @param controller the controller to get configurations from
     * @param module the module to get configurations for
     * @return Result indicating success or failure
     */
    Result<bool> getServoConfigurations(const std::shared_ptr<Controller> &controller,
                                        creatures::config::UARTDevice::module_name module, u32 firmwareVersion);

    std::string toMessage() override;

  private:
    std::vector<ServoConfig> servoConfigurations;
    std::shared_ptr<Logger> logger;

    // Version reported by the firmware we're configuring. Gates motor types a
    // given firmware can't drive (Dynamixel needs version 4+, standard servos
    // need version 4 or earlier).
    u32 firmwareVersion = 0;

    Result<bool> addServoConfig(const ServoConfig &servoConfig);
};

} // namespace creatures::commands