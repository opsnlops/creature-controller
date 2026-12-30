#pragma once

#include <chrono>
#include <filesystem>
#include <memory>

#include "creature/logging/Logger.h"
#include "sensors/HostSensors.h"
#include "server/ServerMessage.h"
#include "util/MessageQueue.h"
#include "util/StoppableThread.h"

namespace creatures::sensors {

/**
 * Reads the host's sensors on an interval and sends each reading to the
 * server as a host-sensor-report. Telemetry only: nothing here feeds the
 * watchdog.
 */
class HostSensorMonitor : public StoppableThread {
  public:
    static constexpr std::chrono::seconds DEFAULT_INTERVAL{2};

    HostSensorMonitor(std::shared_ptr<Logger> logger,
                      std::shared_ptr<MessageQueue<creatures::server::ServerMessage>> websocketOutgoingQueue,
                      std::chrono::milliseconds interval = DEFAULT_INTERVAL,
                      std::filesystem::path hwmonRoot = DEFAULT_HWMON_ROOT);
    ~HostSensorMonitor() override;

    void start() override;

    /**
     * Read the sensors once and queue a report if there is anything to send.
     * Returns true if a report was queued.
     */
    bool reportOnce();

  protected:
    void run() override;

  private:
    std::shared_ptr<Logger> logger;
    std::shared_ptr<MessageQueue<creatures::server::ServerMessage>> websocketOutgoingQueue;
    std::chrono::milliseconds interval;
    std::filesystem::path hwmonRoot;

    // Only log when sensors appear or disappear, not on every interval
    bool haveSensors = false;
    bool firstReading = true;
};

} // namespace creatures::sensors
