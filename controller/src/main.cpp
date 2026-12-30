/**
 * @file main.cpp
 * @brief Main entry point for the creature controller application
 *
 * Initializes the application, processes command line arguments,
 * builds the creature configuration, and runs the main controller.
 *
 * This version follows a simple philosophy: start things up cleanly,
 * and when it's time to shut down, just call shutdown() and trust
 * that everything will shut down gracefully!
 */

// Standard library includes
#include <csignal>
#include <cstdlib>
#include <fstream>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include <opus.h>

// Third-party includes
#include <nlohmann/json.hpp>

// Project includes
#include "Version.h"
#include "audio/AudioSubsystem.h"
#include "config/BaseBuilder.h"
#include "config/CommandLine.h"
#include "config/CreatureBuilder.h"
#include "controller-config.h"
#include "controller/Controller.h"
#include "controller/ServoModuleHandler.h"
#include "controller/tasks/PingTask.h"
#include "creature/logging/Logger.h"
#include "creature/timesync/TimeSyncMonitor.h"
#include "dmx/E131Client.h"
#include "io/Message.h"
#include "io/MessageProcessor.h"
#include "io/MessageRouter.h"
#include "logging/SpdlogLogger.h"
#include "network/MdnsRecords.h"
#include "sensors/HostSensorMonitor.h"
#if CREATURE_HAS_AVAHI
#include "creature/network/AvahiPublisher.h"
#endif
#include "creature/thread/ThreadName.h"
#include "server/ServerConnection.h"
#include "server/ServerMessage.h"
#include "util/StoppableThread.h"
#include "util/http_utils.h"
#include "watchdog/WatchdogThread.h"

// Default to not shutting down
std::atomic<bool> shutdown_requested(false);

// Track shutdown signals for fail-safe mechanism
std::atomic<int> shutdown_signal_count(0);

/**
 * @brief Signal handler to gracefully shutdown the application
 * @param signal The received signal (SIGINT or SIGTERM)
 */
void signal_handler(int signal) {
    if (signal != SIGINT && signal != SIGTERM) {
        return;
    }

    const char *name = (signal == SIGINT) ? "SIGINT" : "SIGTERM";
    int current_count = shutdown_signal_count.fetch_add(1) + 1;

    if (current_count == 1) {
        // First shutdown signal - start graceful shutdown
        std::cerr << "Caught " << name << ", requesting graceful shutdown..." << std::endl;
        std::cerr << "(Send another shutdown signal for immediate hard shutdown)" << std::endl;
        shutdown_requested.store(true);
    } else {
        // Second or subsequent shutdown signal - perform immediate hard shutdown
        std::cerr << "Second shutdown signal (" << name << ") received, performing immediate hard shutdown..."
                  << std::endl;
        std::_Exit(EXIT_FAILURE);
    }
}

/**
 * @brief Create a new logger with the specified name
 * @param name The name to assign to the logger
 * @return A shared pointer to the created logger
 */
std::shared_ptr<creatures::Logger> makeLogger(std::string name) {
    auto logger = std::make_shared<creatures::SpdlogLogger>();
    logger->init(std::move(name));
    return logger;
}

/**
 * @brief The audio subsystem for handling RTP audio reception
 */
std::shared_ptr<creatures::audio::AudioSubsystem> audioSubsystem;

/**
 * @brief Register the creature configuration with the server
 *
 * This function attempts to register the creature's configuration with the server
 * by sending the JSON config file content and universe assignment to the server's
 * /api/v1/creature/register endpoint. This provides a backup of the creature's
 * critical configuration.
 *
 * Errors are logged but non-fatal - the controller will continue running even if
 * registration fails (e.g., if the server is down).
 *
 * @param logger Shared pointer to a logger instance
 * @param serverAddress The server's address
 * @param serverPort The server's port
 * @param creatureConfigFile Path to the creature's JSON config file
 * @param universe The universe this creature is assigned to
 * @return true if registration succeeded, false otherwise
 */
bool registerCreatureWithServer(std::shared_ptr<creatures::Logger> logger, const std::string &serverAddress,
                                u16 serverPort, const std::string &creatureConfigFile, u16 universe) {

    logger->info("Registering creature with server at {}:{}...", serverAddress, serverPort);

    // Load the creature config file content
    auto configFileResult = creatures::config::BaseBuilder::loadFile(logger, creatureConfigFile);
    if (!configFileResult.isSuccess()) {
        logger->error("Failed to load creature config file for registration: {}",
                      configFileResult.getError().value().getMessage());
        return false;
    }

    std::string creatureConfigContent = configFileResult.getValue().value();

    logger->debug("Loaded creature config file, size: {} bytes", creatureConfigContent.length());
    logger->debug("First 100 chars of config: {}",
                  creatureConfigContent.substr(0, std::min(100UL, creatureConfigContent.length())));

    // Build the JSON request body matching RegisterCreatureRequestDto
    nlohmann::json requestBody;
    requestBody["creature_config"] = creatureConfigContent; // String: raw JSON content
    requestBody["universe"] = universe;                     // UInt32: universe number

    std::string requestBodyStr = requestBody.dump();

    // Build the registration URL
    std::string url = fmt::format("http://{}:{}/api/v1/creature/register", serverAddress, serverPort);

    logger->debug("Registration URL: {}", url);
    logger->debug("Universe: {}", universe);
    logger->debug("Request body length: {} bytes", requestBodyStr.length());

    // Make the HTTP POST request
    std::string responseBody;
    std::string errorMsg;
    long httpCode = 0;

    if (!creatures::util::makeHttpPostRequest(url, requestBodyStr, responseBody, httpCode, errorMsg)) {
        logger->error("Failed to register creature with server: {}", errorMsg);
        return false;
    }

    logger->debug("HTTP Response Code: {}", httpCode);
    logger->debug("Response body: {}", responseBody);

    // Check server response status
    if (httpCode == 200) {
        logger->info("Successfully registered creature with server");
        return true;
    } else {
        logger->warn("Server registration returned status {}: {}", httpCode, responseBody);
        return false;
    }
}

/**
 * @brief Validate the creature configuration with the server
 *
 * Sends the raw creature JSON config to /api/v1/creature/validate and reports the result.
 * This is intended for preflight validation before running the controller.
 *
 * @param logger Shared pointer to a logger instance
 * @param serverAddress The server's address
 * @param serverPort The server's port
 * @param creatureConfigFile Path to the creature's JSON config file
 * @param isValid Output flag set to true if the server reports the config is valid
 * @return true if the request completed and was parsed, false otherwise
 */
bool validateCreatureConfigWithServer(std::shared_ptr<creatures::Logger> logger, const std::string &serverAddress,
                                      u16 serverPort, const std::string &creatureConfigFile, bool &isValid) {
    isValid = false;
    logger->info("Validating creature config with server at {}:{}...", serverAddress, serverPort);

    auto configFileResult = creatures::config::BaseBuilder::loadFile(logger, creatureConfigFile);
    if (!configFileResult.isSuccess()) {
        logger->error("Failed to load creature config file for validation: {}",
                      configFileResult.getError().value().getMessage());
        return false;
    }

    std::string creatureConfigContent = configFileResult.getValue().value();
    logger->debug("Loaded creature config file, size: {} bytes", creatureConfigContent.length());

    std::string url = fmt::format("http://{}:{}/api/v1/creature/validate", serverAddress, serverPort);
    logger->debug("Validation URL: {}", url);

    std::string responseBody;
    std::string errorMsg;
    long httpCode = 0;

    if (!creatures::util::makeHttpPostRequest(url, creatureConfigContent, responseBody, httpCode, errorMsg)) {
        logger->error("Failed to validate creature config with server: {}", errorMsg);
        return false;
    }

    logger->debug("HTTP Response Code: {}", httpCode);
    logger->debug("Response body: {}", responseBody);

    if (httpCode != 200) {
        logger->error("Server validation returned status {}: {}", httpCode, responseBody);
        return false;
    }

    nlohmann::json payload;
    try {
        payload = nlohmann::json::parse(responseBody);
    } catch (const std::exception &ex) {
        logger->error("Unable to parse validation response: {}", ex.what());
        return false;
    }

    if (!payload.is_object() || !payload.contains("valid")) {
        logger->error("Validation response missing required fields");
        return false;
    }

    isValid = payload.value("valid", false);
    std::string creatureId = payload.value("creature_id", std::string("unknown"));

    if (isValid) {
        logger->info("Creature config is valid for creature {}", creatureId);
    } else {
        logger->warn("Creature config is invalid for creature {}", creatureId);
    }

    if (payload.contains("missing_animation_ids") && payload["missing_animation_ids"].is_array()) {
        for (const auto &id : payload["missing_animation_ids"]) {
            if (id.is_string()) {
                logger->warn("Missing animation ID: {}", id.get<std::string>());
            }
        }
    }

    if (payload.contains("mismatched_animation_ids") && payload["mismatched_animation_ids"].is_array()) {
        for (const auto &id : payload["mismatched_animation_ids"]) {
            if (id.is_string()) {
                logger->warn("Mismatched animation ID: {}", id.get<std::string>());
            }
        }
    }

    if (payload.contains("error_messages") && payload["error_messages"].is_array()) {
        for (const auto &message : payload["error_messages"]) {
            if (message.is_string()) {
                logger->warn("Validation error: {}", message.get<std::string>());
            }
        }
    }

    return true;
}

/**
 * @brief Main entry point for the creature controller application
 * @param argc Number of command line arguments
 * @param argv Array of command line argument strings
 * @return EXIT_SUCCESS on normal termination, EXIT_FAILURE otherwise
 */
int main(int argc, char **argv) {
    using creatures::config::UARTDevice;
    using creatures::io::Message;
    using creatures::server::ServerConnection;

    // Fire up the signal handlers. SIGTERM is what systemd sends on `systemctl stop`.
    std::signal(SIGINT, signal_handler);
    std::signal(SIGTERM, signal_handler);

    std::string version = fmt::format("{}.{}.{}", CREATURE_CONTROLLER_VERSION_MAJOR, CREATURE_CONTROLLER_VERSION_MINOR,
                                      CREATURE_CONTROLLER_VERSION_PATCH);

    // Get the logger up and running ASAP
    std::shared_ptr<creatures::Logger> logger = makeLogger("main");

    // Parse out the command line options
    auto commandLine = std::make_unique<creatures::CommandLine>(logger);
    auto configResult = commandLine->parseCommandLine(argc, argv);

    if (!configResult.isSuccess()) {
        auto errorMessage =
            fmt::format("Unable to build configuration in memory: {}", configResult.getError().value().getMessage());
        std::cerr << errorMessage << std::endl;
        std::exit(EXIT_FAILURE);
    }

    // Print to the console as we start. This comes after parsing so that --help and
    // --version print only what they're asked for; help2man builds the man page from them.
    std::cout << fmt::format("Welcome to the Creature Controller! v{}", version) << std::endl << std::endl;

    // Leave some version info to be found
    logger->debug("spdlog version {}.{}.{}", SPDLOG_VER_MAJOR, SPDLOG_VER_MINOR, SPDLOG_VER_PATCH);
    logger->debug("fmt version {}", FMT_VERSION);
    logger->debug("opus version {}", opus_get_version_string());

    // Yay, we have a valid config
    auto config = configResult.getValue().value();

    // Apply the configured log level now that we've parsed the config. This is
    // process-wide, so it affects every logger created from here on out too.
    logger->setLevel(config->getLogLevel());

    if (commandLine->shouldValidateCreatureConfigOnly()) {
        if (!config->isUsingServer()) {
            logger->error("Server validation requested but server usage is disabled in config");
            return EXIT_FAILURE;
        }

        bool isValid = false;
        bool requestOk = validateCreatureConfigWithServer(logger, config->getServerAddress(), config->getServerPort(),
                                                          config->getCreatureConfigFile(), isValid);
        if (!requestOk) {
            return EXIT_FAILURE;
        }
        return isValid ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    auto builder = creatures::config::CreatureBuilder(logger, config->getCreatureConfigFile());
    auto creatureResult = builder.build();
    if (!creatureResult.isSuccess()) {
        auto errorMessage =
            fmt::format("Unable to build the creature: {}", creatureResult.getError().value().getMessage());
        std::cerr << errorMessage << std::endl;
        std::exit(EXIT_FAILURE);
    }

    // Define it
    auto creature = creatureResult.getValue().value();

    // Make sure the creature believes it's ready to go
    auto preFlightCheckResult = creature->performPreFlightCheck();
    if (!preFlightCheckResult.isSuccess()) {
        auto errorMessage =
            fmt::format("Pre-flight check failed: {}", preFlightCheckResult.getError().value().getMessage());
        std::cerr << errorMessage << std::endl;
        std::exit(EXIT_FAILURE);
    }
    logger->info("Pre-flight check passed: {}", preFlightCheckResult.getValue().value());

    // Hooray, we did it!
    logger->info("working with {}! ({})", creature->getName(), creature->getDescription());
    logger->debug("{} has {} servos and {} steppers", creature->getName(), creature->getNumberOfServos(),
                  creature->getNumberOfSteppers());

    // Label the thread so it shows up in ps
    setThreadName("main for " + creature->getName());

    // Keep track of our threads - but keep it simple!
    std::vector<std::shared_ptr<creatures::StoppableThread>> workerThreads;

    // Start talking to the server if we're told to
    auto websocketOutgoingQueue = std::make_shared<creatures::MessageQueue<creatures::server::ServerMessage>>();
    auto serverConnection =
        std::make_shared<ServerConnection>(makeLogger("server"), creature, config->isUsingServer(),
                                           config->getServerAddress(), config->getServerPort(), websocketOutgoingQueue);

    if (config->getUseAudioSubsystem()) {
        logger->info("Setting up audio subsystem...");

        audioSubsystem = std::make_shared<creatures::audio::AudioSubsystem>(makeLogger("audio"));

        // Use the creature's audio channel for dialog stream
        uint8_t creatureAudioChannel = creature->getAudioChannel();

        // Validate that the creature has a valid audio channel
        if (creatureAudioChannel < 1 || creatureAudioChannel > 16) {
            logger->warn("Creature {} has invalid audio channel {}, using channel 1", creature->getName(),
                         creatureAudioChannel);
            creatureAudioChannel = 1;
        }

        if (audioSubsystem->initialize(creatureAudioChannel,                // Dialog channel (1-16)
                                       config->getNetworkDeviceIPAddress(), // Network interface
                                       config->getAudioConfig())) {

            logger->info("Audio subsystem initialized: dialog channel {}, BGM channel {}", creatureAudioChannel,
                         creatures::rtp::BGM_CHANNEL);
        } else {
            logger->error("Failed to initialize audio subsystem");
            audioSubsystem.reset();
        }
    }

    // Start up if we should
    if (config->isUsingServer()) {

        // Re-register with the server every time the websocket (re)connects -
        // the initial connect and after any server restart. The server forgets
        // its registrations across a restart, so without this the controller
        // would go dark until manually restarted. Registration is non-fatal if
        // it fails; the next reconnect will try again. Set before start() so the
        // first Open isn't missed. Capture by value - the lambda outlives this
        // scope (it lives on serverConnection).
        serverConnection->setConnectionEstablishedCallback(
            [logger, serverAddress = config->getServerAddress(), serverPort = config->getServerPort(),
             creatureConfigFile = config->getCreatureConfigFile(), universe = config->getUniverse()]() {
                registerCreatureWithServer(logger, serverAddress, serverPort, creatureConfigFile, universe);
            });

        serverConnection->start();
        workerThreads.push_back(serverConnection);
    }

    // Make the MessageRouter (it will be started later in the boot process)
    auto messageRouter = std::make_shared<creatures::io::MessageRouter>(makeLogger("message-router"));

    // Fire up the controller
    auto controller = std::make_shared<Controller>(makeLogger("controller"), creature, messageRouter);
    controller->start();
    workerThreads.push_back(controller);

    // Kept so the main loop can notice when a module's link fails
    std::vector<std::shared_ptr<ServoModuleHandler>> servoModuleHandlers;

    /**
     * Create and start the ServoModuleHandler for the UART devices that were found in the config file
     */
    for (const auto &uart : config->getUARTDevices()) {
        logger->debug("creating a ServoModuleHandler for module {} on {}",
                      UARTDevice::moduleNameToString(uart.getModule()), uart.getDeviceNode());

        std::string loggerName = fmt::format("uart-{}", UARTDevice::moduleNameToString(uart.getModule()));
        auto handler =
            std::make_shared<ServoModuleHandler>(makeLogger(loggerName), controller, uart.getModule(),
                                                 uart.getDeviceNode(), messageRouter, websocketOutgoingQueue);

        // Register the handler with the message router
        messageRouter->registerServoModuleHandler(uart.getModule(), handler->getIncomingQueue(),
                                                  handler->getOutgoingQueue());

        logger->debug("init'ing the ServoModuleHandler for module {}",
                      UARTDevice::moduleNameToString(uart.getModule()));
        handler->init();

        logger->debug("starting the ServoModuleHandler for module {}",
                      UARTDevice::moduleNameToString(uart.getModule()));
        handler->start();

        workerThreads.push_back(handler);
        servoModuleHandlers.push_back(handler);
    }

    // Now that the controller is running, we can start the creature
    creature->init(controller);
    creature->start();

    // Create and start the e1.31 client
    logger->debug("starting the e1.31 client");
    auto e131Client = std::make_unique<creatures::dmx::E131Client>(makeLogger("e131-client"));
    e131Client->init(creature, controller, config->getUniverse(), config->getNetworkDeviceName(),
                     config->getNetworkDeviceIndex(), config->getNetworkDeviceIPAddress());
    e131Client->start();
    workerThreads.push_back(std::move(e131Client));

    // Start the audio subsystem if it was initialized
    if (audioSubsystem) {
        audioSubsystem->start();
        workerThreads.push_back(audioSubsystem);
    }

    // Fire up the MessageRouter
    messageRouter->start();
    workerThreads.push_back(messageRouter);

    // Start the watchdog thread
    if (!config->getWatchdogDisabled()) {
        logger->debug("starting the watchdog thread");
        auto watchdogThread = std::make_shared<creatures::watchdog::WatchdogThread>(
            makeLogger("watchdog"), config, creature, websocketOutgoingQueue, messageRouter);
        watchdogThread->start();
        workerThreads.push_back(watchdogThread);
    } else {
        logger->warn("Hardware watchdog is DISABLED via command line flag");
    }

    // Report the host computer's own sensors (as opposed to the controller board's) to the server
    if (config->isUsingServer()) {
        auto hostSensorMonitor =
            std::make_shared<creatures::sensors::HostSensorMonitor>(makeLogger("host-sensors"), websocketOutgoingQueue);
        hostSensorMonitor->start();
        workerThreads.push_back(hostSensorMonitor);
    }

    // Before we start sending pings, ask the controller to flush its buffer
    controller->sendFlushBufferRequest();

    // Fire up the ping task
    auto pingTask = std::make_unique<creatures::tasks::PingTask>(makeLogger("ping-task"), messageRouter);
    pingTask->start();
    workerThreads.push_back(std::move(pingTask));

    // Describe this creature and host for mDNS, so nobody has to remember its IP
    creatures::network::ControllerDetails mdnsDetails;
    mdnsDetails.controllerVersion = creatures::CommandLine::getVersion();
    mdnsDetails.port = E131_DEFAULT_PORT;
    mdnsDetails.universe = config->getUniverse();
    mdnsDetails.networkInterface = config->getNetworkDeviceName();
    mdnsDetails.serialDevice = config->getUARTDevices().empty() ? "" : config->getUARTDevices().front().getDeviceNode();
    mdnsDetails.rtpAudio = config->getUseAudioSubsystem();
    mdnsDetails.audioDevice =
        config->getAudioConfig().deviceName.value_or(fmt::format("device {}", config->getAudioConfig().deviceNumber));
    mdnsDetails.server =
        config->isUsingServer() ? fmt::format("{}:{}", config->getServerAddress(), config->getServerPort()) : "off";
    mdnsDetails.temperatureLimitF = config->getTemperatureLimitDegrees();

    // RTCP audio scheduling needs PTP sync. Warn when it's missing, but keep playing.
    creatures::timesync::TimeSyncWatcher timeSyncWatcher(makeLogger("timesync"),
                                                         std::make_unique<creatures::timesync::TimeSyncMonitor>());
    mdnsDetails.timeSync = timeSyncWatcher.current();
#if CREATURE_HAS_AVAHI
    auto mdnsPublisher = std::make_unique<creatures::network::AvahiPublisher>(
        makeLogger("mdns"), creatures::network::makeCreatureService(*creature, mdnsDetails));
    mdnsPublisher->start();
#endif

    // Main loop - run until shutdown is requested
    logger->info("All systems running! Press Ctrl+C to shutdown gracefully.");
    int exitCode = EXIT_SUCCESS;
    while (!shutdown_requested.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));

        // Keep the advertisement current with the firmware version and PTP sync
        bool advertisementChanged = false;
        for (const auto &handler : servoModuleHandlers) {
            const u32 firmwareVersion = handler->getFirmwareVersion();
            if (firmwareVersion != 0 && firmwareVersion != mdnsDetails.firmwareVersion) {
                mdnsDetails.firmwareVersion = firmwareVersion;
                advertisementChanged = true;
            }
        }
        if (auto timeSync = timeSyncWatcher.poll()) {
            mdnsDetails.timeSync = *timeSync;
            advertisementChanged = true;
        }
#if CREATURE_HAS_AVAHI
        if (advertisementChanged) {
            mdnsPublisher->updateTxt(creatures::network::makeCreatureService(*creature, mdnsDetails).txt);
        }
#else
        (void)advertisementChanged;
#endif

        // A module we can't reach can't be driven or stopped, so don't limp along
        // without it. Exit with a failure and let the service manager restart us.
        for (const auto &handler : servoModuleHandlers) {
            if (auto failure = handler->getCommunicationFailure()) {
                logger->critical("Lost communication with module {}: {}",
                                 UARTDevice::moduleNameToString(handler->getModuleName()), *failure);
                exitCode = EXIT_FAILURE;
                shutdown_requested.store(true);
                break;
            }
        }
    }

    // Graceful shutdown sequence
    logger->info("Shutdown requested, stopping all threads...");

#if CREATURE_HAS_AVAHI
    // Stop advertising first, since the creature is going away
    mdnsPublisher->stop();
#endif

    // Stop all threads in reverse order of creation
    for (auto it = workerThreads.rbegin(); it != workerThreads.rend(); ++it) {
        if (*it) {
            logger->info("Stopping thread: {}", (*it)->getName());
            (*it)->shutdown();
            if ((*it)->didShutdownTimeOut()) {
                logger->critical("Thread {} did not stop within {} ms and was abandoned", (*it)->getName(),
                                 (*it)->getShutdownTimeout().count());
            } else {
                logger->debug("Thread {} shutdown complete", (*it)->getName());
            }
        }
    }

    // Stop the creature
    if (creature) {
        logger->debug("Stopping creature: {}", creature->getName());
        creature->shutdown();
    }

    // Clean up audio subsystem
    if (audioSubsystem) {
        logger->debug("Stopping audio subsystem");
        audioSubsystem->shutdown();
        audioSubsystem.reset();
    }

    logger->info("Graceful shutdown complete.");
    return exitCode;
}
