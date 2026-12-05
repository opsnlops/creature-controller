cmake_minimum_required(VERSION 3.25)

project(creature-controller
        VERSION "4.9.0"
        DESCRIPTION "April's Creature Workshop Controller"
        HOMEPAGE_URL https://github.com/opsnlops/creature-controller
        LANGUAGES C CXX)

option(CREATURE_BUILD_CONTROLLER "Build the motor controller and its tests" ON)
include(CTest)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Overshadowed declarations keep biting me in the butt 😅
add_compile_options(-Wshadow)
add_compile_options(-Wall)
add_compile_options(-Wextra)
add_compile_options(-Wpedantic)

# Full RELRO: resolve every symbol at load so the GOT can be read-only (Debian hardening).
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_link_options(LINKER:-z,relro LINKER:-z,now)
endif()

# Strip an installed binary the way dh_strip does (Debian Policy 10.1). CPACK_STRIP_FILES
# runs plain strip, which leaves the .comment section lintian reports.
function(creature_strip_installed_binary target component)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        install(CODE "execute_process(COMMAND \"${CMAKE_STRIP}\" --remove-section=.comment --remove-section=.note
                \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/bin/${target}\" COMMAND_ERROR_IS_FATAL ANY)"
                COMPONENT ${component})
    endif()
endfunction()

if(APPLE AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    add_compile_options(-fexperimental-library)
endif()

set(PACKAGE_AUTHOR "April White")

set(CMAKE_MODULE_PATH ${CMAKE_MODULE_PATH} "${CMAKE_SOURCE_DIR}/cmake/modules/")

# Make our version available to the project
configure_file(src/Version.h.in Version.h)

include(FetchContent)
set(FETCHCONTENT_QUIET OFF)
find_package(Threads REQUIRED)

find_package(PkgConfig REQUIRED)

# fmt
FetchContent_Declare(
        fmt
        GIT_REPOSITORY https://github.com/fmtlib/fmt
        GIT_TAG 12.1.0
)
FetchContent_MakeAvailable(fmt)

# spdlog
set(SPDLOG_FMT_EXTERNAL ON CACHE BOOL "" FORCE)
FetchContent_Declare(
        spdlog
        GIT_REPOSITORY https://github.com/gabime/spdlog
        GIT_TAG v1.17.0
)
FetchContent_MakeAvailable(spdlog)

# creature-common: the Logger interface, mDNS, the RTP/RTCP wire contract, thread
# naming, and PTP/clock sync checks, shared with creature-server.
# Declared after fmt so it uses ours rather than fetching a second copy.
FetchContent_Declare(
        creature_common
        GIT_REPOSITORY https://github.com/opsnlops/creature-common.git
        GIT_TAG        v0.4.1
        EXCLUDE_FROM_ALL
)
FetchContent_MakeAvailable(creature_common)

if(CREATURE_BUILD_CONTROLLER)
# argparse
FetchContent_Declare(
        argparse
        GIT_REPOSITORY https://github.com/p-ranav/argparse.git
        GIT_TAG v3.2
)
FetchContent_MakeAvailable(argparse)

endif()

if(BUILD_TESTING)
FetchContent_Declare(
        googletest
        URL https://github.com/google/googletest/archive/refs/tags/v1.17.0.zip
)
FetchContent_MakeAvailable(googletest)
endif()

# Opus
# Force Opus' own CMake options *before* the project is configured
set(OPUS_BUILD_SHARED_LIBRARY OFF CACHE BOOL "" FORCE)
set(OPUS_BUILD_STATIC         ON  CACHE BOOL "" FORCE)
set(OPUS_BUILD_PROGRAMS       OFF CACHE BOOL "" FORCE)   # cli tools
set(OPUS_BUILD_TESTING        OFF CACHE BOOL "" FORCE)

FetchContent_Declare(
        opus
        GIT_REPOSITORY  https://github.com/xiph/opus.git
        GIT_TAG         v1.5.2
        EXCLUDE_FROM_ALL   # keep Opus' install() rules (headers, .a, cmake configs, .pc) out of our .deb
)
# Opus also reads the global BUILD_TESTING option; scope it to avoid enabling
# third-party test executables in our CTest suite.
set(CREATURE_SAVED_BUILD_TESTING ${BUILD_TESTING})
set(BUILD_TESTING OFF)
FetchContent_MakeAvailable(opus)
set(BUILD_TESTING ${CREATURE_SAVED_BUILD_TESTING})
# Optimise Opus even when the rest of the build is Debug
target_compile_options(opus PRIVATE
        $<$<CONFIG:Debug>:-O3>
)

if(CREATURE_BUILD_CONTROLLER)
# Set up lib131 as an external library
add_library(libe131 STATIC
        lib/libe131/src/e131.c
)

# Not much I can do about warnings in this library
set_source_files_properties(lib/libe131/src/e131.c PROPERTIES COMPILE_FLAGS "-w")


target_include_directories(libe131
        PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/lib/libe131/src/
)

endif()

# nlohmann/json, from git rather than the release tarball. GitHub's release
# downloads failed with 504s for over half an hour while git kept working, and
# every other dependency here already comes from git.
FetchContent_Declare(
        json
        GIT_REPOSITORY https://github.com/nlohmann/json.git
        GIT_TAG        v3.12.0
        GIT_SHALLOW    TRUE
)
FetchContent_MakeAvailable(json)


if(CREATURE_BUILD_CONTROLLER)
FetchContent_Declare(
        ixwebsocket
        GIT_REPOSITORY https://github.com/machinezone/IXWebSocket.git
        GIT_TAG        v11.4.6
        EXCLUDE_FROM_ALL   # keep IXWebSocket's install() rules (headers, .a, cmake config, .pc) out of our .deb
)
FetchContent_MakeAvailable(ixwebsocket)

# Suppress warnings from third-party ixwebsocket code
if(TARGET ixwebsocket)
    target_compile_options(ixwebsocket PRIVATE -w)
endif()

endif()

# Native low-latency audio output
set(AUDIO_PLATFORM_SOURCES)
set(AUDIO_PLATFORM_LIBRARIES)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(ALSA REQUIRED)
    list(APPEND AUDIO_PLATFORM_SOURCES src/audio/AlsaAudioOutput.cpp)
    list(APPEND AUDIO_PLATFORM_LIBRARIES ${ALSA_LIBRARIES})
elseif(APPLE)
    find_library(AUDIOUNIT_FRAMEWORK AudioUnit REQUIRED)
    find_library(COREAUDIO_FRAMEWORK CoreAudio REQUIRED)
    find_library(COREFOUNDATION_FRAMEWORK CoreFoundation REQUIRED)
    list(APPEND AUDIO_PLATFORM_SOURCES src/audio/CoreAudioOutput.cpp)
    list(APPEND AUDIO_PLATFORM_LIBRARIES
            ${AUDIOUNIT_FRAMEWORK}
            ${COREAUDIO_FRAMEWORK}
            ${COREFOUNDATION_FRAMEWORK}
    )
else()
    message(FATAL_ERROR "Native audio output is only implemented for Linux and macOS")
endif()

# libcurl for HTTP requests
if(CREATURE_BUILD_CONTROLLER)
    find_package(CURL REQUIRED)
endif()

include_directories(
        src/
        PRIVATE ${CMAKE_BINARY_DIR}
)

# Force O3 optimization for Release builds
if(CMAKE_BUILD_TYPE STREQUAL "Release")
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang" OR CMAKE_CXX_COMPILER_ID MATCHES "GNU")
        set(CMAKE_CXX_FLAGS_RELEASE "-O3 -DNDEBUG")
        set(CMAKE_C_FLAGS_RELEASE "-O3 -DNDEBUG")
    endif()
endif()

add_library(creature_audio STATIC
        src/audio/AudioConfig.cpp
        src/audio/AudioEngine.cpp
        src/audio/PacketReceiver.cpp
        src/audio/AlsaMixerControl.cpp
        src/audio/AudioOutputKeepalive.cpp
        src/audio/RoutingMixer.cpp
        src/audio/RtcpTiming.cpp
        src/audio/RtpPacket.cpp
        ${AUDIO_PLATFORM_SOURCES}
)
add_library(creature::audio ALIAS creature_audio)
target_include_directories(creature_audio PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(creature_audio PUBLIC creature::logging creature::rtp creature::thread fmt::fmt opus Threads::Threads PRIVATE ${AUDIO_PLATFORM_LIBRARIES})
if(ALSA_FOUND)
    target_include_directories(creature_audio PRIVATE ${ALSA_INCLUDE_DIRS})
    target_compile_definitions(creature_audio PRIVATE CREATURE_HAS_ALSA=1)
endif()

set(CREATURE_AUDIO_ROUTER_VERSION "0.2.1")
add_library(creature_audio_router_config STATIC src/audio-router/RouterConfig.cpp src/audio-router/RouterMdns.cpp)
target_link_libraries(creature_audio_router_config PUBLIC creature::audio creature::mdns creature::timesync nlohmann_json::nlohmann_json)
add_executable(creature-audio-router src/audio-router/main.cpp)
target_link_libraries(creature-audio-router PRIVATE creature_audio_router_config spdlog::spdlog)
target_compile_definitions(creature-audio-router PRIVATE CREATURE_AUDIO_ROUTER_VERSION="${CREATURE_AUDIO_ROUTER_VERSION}")
install(TARGETS creature-audio-router RUNTIME DESTINATION bin COMPONENT creature-audio-router)
creature_strip_installed_binary(creature-audio-router creature-audio-router)
# Install a reproducible compressed section-1 manual.
configure_file(docs/man/creature-audio-router.1 ${CMAKE_CURRENT_BINARY_DIR}/creature-audio-router.1 COPYONLY)
find_program(CREATURE_MAN_GZIP gzip REQUIRED)
execute_process(COMMAND "${CREATURE_MAN_GZIP}" -9 -n -c "${CMAKE_CURRENT_BINARY_DIR}/creature-audio-router.1"
                OUTPUT_FILE "${CMAKE_CURRENT_BINARY_DIR}/creature-audio-router.1.gz"
                COMMAND_ERROR_IS_FATAL ANY)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/creature-audio-router.1.gz"
        DESTINATION share/man/man1 COMPONENT creature-audio-router)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    install(FILES config/audio-router.json DESTINATION /etc/creature COMPONENT creature-audio-router)
    install(DIRECTORY DESTINATION /etc/creature/audio-router COMPONENT creature-audio-router)
    install(FILES packaging/audio-router/creature-audio-router.service packaging/audio-router/creature-audio-router@.service
            DESTINATION lib/systemd/system COMPONENT creature-audio-router)
    install(FILES packaging/audio-router/creature-audio-router.sysusers
            DESTINATION lib/sysusers.d RENAME creature-audio-router.conf COMPONENT creature-audio-router)
    install(FILES README.md DESTINATION share/doc/creature-audio-router COMPONENT creature-audio-router)
    install(FILES LICENSE DESTINATION share/doc/creature-audio-router RENAME copyright COMPONENT creature-audio-router)
    install(FILES docs/audio-router-setup.md docs/audio-synchronization.md docs/audio-volume.md DESTINATION share/doc/creature-audio-router/docs COMPONENT creature-audio-router)
    install(FILES config/audio-router.json DESTINATION share/doc/creature-audio-router/config COMPONENT creature-audio-router)
    install(FILES config/audio-router-bass-example.json DESTINATION share/doc/creature-audio-router/examples COMPONENT creature-audio-router)
endif()


if(BUILD_TESTING)
    add_executable(creature-audio-test
        tests/audio/AudioOutputKeepalive_test.cpp
        tests/audio/RtcpTiming_test.cpp
        tests/audio/RtpPacket_test.cpp
        tests/audio/RoutingMixer_test.cpp
        tests/audio/RtpJitterBuffer_test.cpp
        tests/audio/AudioEngine_test.cpp
        tests/audio/RouterConfig_test.cpp
        tests/audio/RouterMdns_test.cpp
    )
    target_link_libraries(creature-audio-test PRIVATE creature_audio_router_config gtest_main gmock)
    include(GoogleTest)
    gtest_discover_tests(creature-audio-test)
endif()

if(CREATURE_BUILD_CONTROLLER)
add_library(creature_lib

        # Configuration Sources
        src/config/CommandLine.cpp
        src/config/CommandLine.h
        src/config/Configuration.cpp
        src/config/Configuration.h
        src/config/CreatureBuilder.cpp
        src/config/CreatureBuilder.h


        # Controller Sources
        src/controller/Controller.cpp
        src/controller/StepperHandler.cpp
        src/controller/commands/ICommand.h
        src/controller/commands/SetServoPositions.cpp
        src/controller/commands/SetServoPositions.h
        src/controller/commands/CommandException.h
        src/controller/commands/EmergencyStop.cpp
        src/controller/commands/EmergencyStop.h
        src/controller/commands/Ping.cpp
        src/controller/commands/Ping.h
        src/controller/commands/tokens/ServoPosition.cpp
        src/controller/commands/tokens/ServoPosition.h
        src/controller/commands/tokens/ServoConfig.cpp
        src/controller/commands/tokens/ServoConfig.h
        src/controller/commands/ServoModuleConfiguration.cpp
        src/controller/commands/ServoModuleConfiguration.h
        src/controller/commands/FlushBuffer.cpp
        src/controller/commands/FlushBuffer.h
        src/controller/tasks/PingTask.cpp
        src/controller/tasks/PingTask.h
        src/controller/Input.cpp
        src/controller/Input.h
        src/controller/ControllerException.h
        src/controller/CommandSendException.h

        # Creature Sources
        src/creature/MotorType.h
        src/creature/Creature.cpp
        src/creature/DifferentialHead.cpp
        src/creature/Parrot.cpp
        src/creature/Crow.cpp
        src/creature/CreatureException.h

        # Device Sources
        src/device/Servo.cpp
        src/device/Stepper.cpp
        src/device/ServoException.h

        # DMX Sources
        src/dmx/E131Client.cpp
        src/dmx/E131Exception.h

        # IO Sources
        src/io/SerialHandler.cpp
        src/io/SerialHandler.h
        src/io/SerialException.h
        src/io/MessageProcessor.cpp
        src/io/MessageProcessor.h
        src/io/handlers/IMessageHandler.h
        src/io/handlers/StatsHandler.cpp
        src/io/handlers/StatsHandler.h
        src/io/handlers/LogHandler.cpp
        src/io/handlers/LogHandler.h
        src/io/handlers/StatsMessage.cpp
        src/io/handlers/StatsMessage.h
        src/io/handlers/PongHandler.cpp
        src/io/handlers/PongHandler.h
        src/io/handlers/InitHandler.cpp
        src/io/handlers/InitHandler.h
        src/io/handlers/ReadyHandler.cpp
        src/io/handlers/ReadyHandler.h

        # Logging Sources
        src/logging/SpdlogLogger.h
        src/logging/LoggingException.h

        # Utility Sources
        src/util/fast_hsv2rgb_32bit.cpp
        src/util/ranges.cpp
        src/util/MessageQueue.h
        src/util/string_utils.cpp
        src/util/string_utils.h
        src/util/http_utils.cpp
        src/util/http_utils.h
        src/util/StoppableThread.h
        src/io/SerialReader.h
        src/io/SerialReader.cpp
        src/io/SerialWriter.h
        src/io/SerialWriter.cpp
        src/util/CountingThread.h
        src/config/UARTDevice.h
        src/config/UARTDevice.cpp
        src/config/BaseBuilder.h
        src/config/BaseBuilder.cpp
        src/config/BuilderException.h
        src/config/ConfigurationBuilder.h
        src/config/ConfigurationBuilder.cpp
        src/io/Message.h
        src/io/MessageRouter.h
        src/io/UnknownMessageDestintationException.h
        src/io/MessageRouter.cpp
        src/controller/ServoModuleHandler.h
        src/controller/ServoModuleHandler.cpp
        src/device/ServoSpecifier.h
        src/util/Result.h

        # Creature Server Connection
        src/server/ServerConnection.h
        src/server/ServerConnection.cpp
        src/io/handlers/BoardSensorHandler.h
        src/io/handlers/BoardSensorHandler.cpp
        src/io/handlers/MotorSensorHandler.h
        src/io/handlers/MotorSensorHandler.cpp
        src/io/handlers/DynamixelSensorHandler.h
        src/io/handlers/DynamixelSensorHandler.cpp


        src/server/ServerConnection.h
        src/server/ServerConnection.cpp
        src/server/handlers/ServerMessageHandler.h
        src/server/ServerMessageProcessor.h
        src/server/ServerMessage.h
        src/server/ServerMessage.cpp
        src/server/BoardSensorReportMessage.h
        src/server/HostSensorReportMessage.h
        src/server/MotorSensorReportMessage.h
        src/server/DynamixelSensorReportMessage.h
        src/server/WatchdogWarningMessage.h
        src/server/EstopMessage.h
        src/server/WebsocketWriter.h
        src/server/WebsocketWriter.cpp

        # Watchdog Sources
        src/watchdog/WatchdogGlobals.h
        src/watchdog/WatchdogGlobals.cpp
        src/watchdog/WatchdogThread.h
        src/watchdog/WatchdogThread.cpp
        src/network/MdnsRecords.cpp
        src/network/MdnsRecords.h

        # Host Sensor Sources
        src/sensors/HostSensors.cpp
        src/sensors/HostSensors.h
        src/sensors/HostSensorMonitor.cpp
        src/sensors/HostSensorMonitor.h
)

target_include_directories(creature_lib PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${argparse_SOURCE_DIR}/include
        ${fmt_SOURCE_DIR}/include
        ${CMAKE_CURRENT_SOURCE_DIR}/lib/libe131/src/
        ${nlohmann_json_SOURCE_DIR}/include
        ${spdlog_SOURCE_DIR}/include
        ${ixwebsocket_SOURCE_DIR}
        ${opus_SOURCE_DIR}/include
)

if(ALSA_FOUND)
    target_include_directories(creature_lib PUBLIC ${ALSA_INCLUDE_DIRS})
endif()

target_link_libraries(creature_lib PUBLIC creature::audio creature::mdns creature::thread creature::timesync)

add_executable(creature-controller
        src/main.cpp
        src/audio/audio-config.h
        src/audio/AudioSubsystem.cpp
        src/audio/AudioSubsystem.h
)

target_link_libraries(creature-controller
        PUBLIC
        creature_lib
        libe131
        fmt::fmt
        argparse
        ixwebsocket
        spdlog::spdlog $<$<BOOL:${MINGW}>:ws2_32>
        nlohmann_json::nlohmann_json
        CURL::libcurl
)

if(ALSA_FOUND)
    target_compile_definitions(creature-controller PRIVATE CREATURE_HAS_ALSA=1)
endif()

# Relative, so it lands under the /usr prefix. Debian Policy 10.1 forbids shipping to /bin.
install(TARGETS creature-controller RUNTIME DESTINATION bin COMPONENT creature-controller)
creature_strip_installed_binary(creature-controller creature-controller)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # Section-8 manual: help2man takes the options from --help so they can't drift from
    # the binary, and the include file adds the service, configuration, and file layout.
    find_program(CREATURE_HELP2MAN help2man REQUIRED)
    set(CREATURE_CONTROLLER_MAN "${CMAKE_CURRENT_BINARY_DIR}/creature-controller.8")
    set(CREATURE_CONTROLLER_MAN_INCLUDE "${CMAKE_CURRENT_SOURCE_DIR}/docs/man/creature-controller.h2m")
    add_custom_command(
        OUTPUT "${CREATURE_CONTROLLER_MAN}.gz"
        COMMAND "${CREATURE_HELP2MAN}" --section=8 --no-info
                "--version-string=${PROJECT_VERSION}" "--include=${CREATURE_CONTROLLER_MAN_INCLUDE}"
                "--output=${CREATURE_CONTROLLER_MAN}" "$<TARGET_FILE:creature-controller>"
        # argparse heads its list "Optional arguments:", which help2man doesn't recognize as OPTIONS
        COMMAND sed -i "s/^\\.SS \"Optional arguments:\"$/.SH OPTIONS/" "${CREATURE_CONTROLLER_MAN}"
        COMMAND "${CREATURE_MAN_GZIP}" -9 -n -f "${CREATURE_CONTROLLER_MAN}"
        DEPENDS creature-controller "${CREATURE_CONTROLLER_MAN_INCLUDE}"
        COMMENT "Generating the creature-controller manual"
        VERBATIM)
    add_custom_target(creature-controller-manual ALL DEPENDS "${CREATURE_CONTROLLER_MAN}.gz")
    install(FILES "${CREATURE_CONTROLLER_MAN}.gz" DESTINATION share/man/man8 COMPONENT creature-controller)

    install(DIRECTORY DESTINATION /etc/creature/controller COMPONENT creature-controller)
    install(FILES packaging/controller/creature-controller@.service
            DESTINATION lib/systemd/system COMPONENT creature-controller)
    install(FILES packaging/controller/creature-controller.sysusers
            DESTINATION lib/sysusers.d RENAME creature-controller.conf COMPONENT creature-controller)
    install(FILES packaging/controller/70-creature-controller.rules
            DESTINATION lib/udev/rules.d COMPONENT creature-controller)
    install(FILES packaging/controller/creature-controller-ssh.service
            DESTINATION /etc/avahi/services COMPONENT creature-controller)
    install(PROGRAMS packaging/controller/start-creature
            DESTINATION lib/creature-controller COMPONENT creature-controller)

    # Every creature ships in the package, and the USB board selects which one runs
    set(CREATURE_CONFIG_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../config" CACHE PATH "Directory of creature configurations")
    file(GLOB CREATURE_CONFIGS "${CREATURE_CONFIG_DIR}/*.json")
    list(FILTER CREATURE_CONFIGS EXCLUDE REGEX "/(@[^/]*|upsert-test\\.json)$")
    if(NOT CREATURE_CONFIGS)
        message(FATAL_ERROR "No creature configurations found in ${CREATURE_CONFIG_DIR}")
    endif()
    install(FILES ${CREATURE_CONFIGS} DESTINATION share/creature-controller/creatures COMPONENT creature-controller)

    # Each creature's host settings, chosen by the same board name
    file(GLOB CONTROLLER_CONFIGS "${CREATURE_CONFIG_DIR}/controllers/*.json")
    if(NOT CONTROLLER_CONFIGS)
        message(FATAL_ERROR "No controller configurations found in ${CREATURE_CONFIG_DIR}/controllers")
    endif()
    install(FILES ${CONTROLLER_CONFIGS} DESTINATION share/creature-controller/controllers COMPONENT creature-controller)

    install(FILES README.md DESTINATION share/doc/creature-controller COMPONENT creature-controller)
    install(FILES LICENSE DESTINATION share/doc/creature-controller RENAME copyright COMPONENT creature-controller)
endif()


#
# Set up testing
#

if(BUILD_TESTING)

add_executable(creature-controller-test
        tests/config/CreatureBuilder_test.cpp
        tests/creature_test.cpp
        tests/creature/Crow_test.cpp
        tests/creature/DifferentialHead_test.cpp
        tests/servo_test.cpp
        tests/MessageQueue_test.cpp
        tests/SerialHandler_test.cpp
        tests/MessageProcessor_test.cpp
        tests/LogHandler_test.cpp
        tests/mocks/logging/MockLogger.h
        tests/mocks/io/handlers/MockMessageHandler.cpp
        tests/mocks/io/handlers/MockMessageHandler.h
        tests/controller/commands/tokens/ServoPosition_test.cpp
        tests/controller/Controller_test.cpp
        tests/mocks/controller/commands/MockCommand.h
        tests/controller/commands/ICommand_test.cpp
        tests/controller/commands/SetServoPositions_test.cpp
        tests/controller/commands/ServoModuleConfiguration_test.cpp
        tests/io/handlers/StatsMessage_test.cpp
        tests/string_utils_test.cpp
        tests/io/handlers/StatsHandler_test.cpp
        tests/dmx/E131Server_test.cpp
        tests/mocks/creature/MockCreature.h
        tests/creature/Input_test.cpp
        tests/util/StoppableThread_test.cpp
        tests/config/UARTDevice_test.cpp
        tests/config/Configuation_test.cpp
        tests/io/Message_test.cpp
        tests/io/SerialWriter_test.cpp
        tests/network/MdnsRecords_test.cpp
        tests/controller/ServoModuleHandler_test.cpp
        tests/sensors/HostSensors_test.cpp
)

target_link_libraries(creature-controller-test
        creature_lib
        gtest_main
        gmock_main
        libe131
        nlohmann_json::nlohmann_json
        fmt::fmt
        argparse
        spdlog::spdlog $<$<BOOL:${MINGW}>:ws2_32>
)

# This is to include Google Test and Google Mock headers
target_include_directories(creature-controller-test PRIVATE
        ${googletest_SOURCE_DIR}/include
        ${googlemock_SOURCE_DIR}/include
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/
)

# Tell CMake where our tests are
set_property(TARGET creature-controller-test PROPERTY FOLDER "tests")

# Register the test with CTest
include(GoogleTest)
# The Avahi publisher only builds on Linux, and so does its test
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_sources(creature-controller-test PRIVATE tests/network/AvahiPublisher_test.cpp)
endif()

gtest_discover_tests(creature-controller-test)
add_test(NAME CommandLineDeviceDiscovery
         COMMAND ${CMAKE_COMMAND} -DCONTROLLER=$<TARGET_FILE:creature-controller>
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/config/CommandLineDeviceDiscovery.cmake)

endif() # BUILD_TESTING
endif() # CREATURE_BUILD_CONTROLLER

# where to find our CMake modules
set(CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(Package)
