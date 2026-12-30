#include "sensors/HostSensorMonitor.h"

#include <utility>

#include "creature/thread/ThreadName.h"
#include "server/HostSensorReportMessage.h"

namespace creatures::sensors {

HostSensorMonitor::HostSensorMonitor(std::shared_ptr<Logger> monitorLogger,
                                     std::shared_ptr<MessageQueue<creatures::server::ServerMessage>> outgoingQueue,
                                     std::chrono::milliseconds pollInterval, std::filesystem::path root)
    : logger(std::move(monitorLogger)), websocketOutgoingQueue(std::move(outgoingQueue)), interval(pollInterval),
      hwmonRoot(std::move(root)) {}

HostSensorMonitor::~HostSensorMonitor() { stopThread(); }

void HostSensorMonitor::start() {
    logger->info("starting the host sensor monitor ({} ms interval, {})", interval.count(), hwmonRoot.string());
    StoppableThread::start();
}

bool HostSensorMonitor::reportOnce() {
    auto snapshot = readHostSensors(hwmonRoot);

    if (snapshot.empty()) {
        if (haveSensors || firstReading) {
            logger->info("no host sensors found under {}", hwmonRoot.string());
        }
        haveSensors = false;
        firstReading = false;
        return false;
    }

    if (!haveSensors) {
        logger->info("reading host sensors: {} temperatures, {} power channels, {} fans{}",
                     snapshot.temperatures.size(), snapshot.powerReadings.size(), snapshot.fans.size(),
                     snapshot.undervoltage ? ", undervoltage alarm" : "");
    }
    haveSensors = true;
    firstReading = false;

    if (snapshot.undervoltage.value_or(false)) {
        logger->warn("host undervoltage alarm is active");
    }

    websocketOutgoingQueue->push(
        creatures::server::HostSensorReportMessage(logger, hostSensorSnapshotToJson(snapshot)));
    return true;
}

void HostSensorMonitor::run() {
    setThreadName("HostSensorMon");

    do {
        reportOnce();
    } while (!waitForStop(interval));

    logger->info("host sensor monitor shutting down");
}

} // namespace creatures::sensors
