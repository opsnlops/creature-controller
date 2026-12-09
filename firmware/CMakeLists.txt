cmake_minimum_required(VERSION 3.25)

set(FREERTOS_HEAP "4" CACHE STRING "" FORCE)
set(FREERTOS_PORT "TEMPLATE" CACHE STRING "" FORCE)

# New in SDK 2.1.1, use the fastest supported clock
set(PICO_USE_FASTEST_SUPPORTED_CLOCK 1)

# Which hardware version(s) our code is built for.
#
# By default we build every supported version (2, 3, 4) in a single
# configuration. Set HARDWARE_VERSION (as a CMake -D or an environment
# variable) to narrow the build to a single version - this keeps every
# existing workflow and CLion profile working unchanged.
#
# The CC_VERx defines are intentionally NOT set globally here. They are applied
# per-target in create_firmware() so that multiple versions can coexist in one
# CMake configuration.
if (NOT DEFINED HARDWARE_VERSION AND DEFINED ENV{HARDWARE_VERSION})
    set(HARDWARE_VERSION $ENV{HARDWARE_VERSION})
endif()

if (DEFINED HARDWARE_VERSION)
    set(HARDWARE_VERSIONS ${HARDWARE_VERSION})
    message("HARDWARE_VERSION is set to ${HARDWARE_VERSION}; building only that version")
else()
    set(HARDWARE_VERSIONS 2 3 4)
    message("HARDWARE_VERSION not set; building all supported versions: ${HARDWARE_VERSIONS}")
endif()

foreach(_hw_version IN LISTS HARDWARE_VERSIONS)
    if (NOT _hw_version MATCHES "^[2345]$")
        message(FATAL_ERROR "Unsupported HARDWARE_VERSION '${_hw_version}' (expected 2, 3, 4, or 5)")
    endif()
endforeach()

# HW5 (the Smart Controller, rev E) is an RP2350A board; HW2-4 are RP2350B. The
# chip variant is set by the board header and applies to the whole SDK build, so
# HW5 always gets a configuration of its own (HARDWARE_VERSION=5) and is never
# part of the default build-everything list above.
if ("5" IN_LIST HARDWARE_VERSIONS)
    list(LENGTH HARDWARE_VERSIONS _hw_version_count)
    if (_hw_version_count GREATER 1)
        message(FATAL_ERROR "HARDWARE_VERSION 5 (RP2350A) can't share a configuration with versions 2-4 (RP2350B); configure it on its own")
    endif()
endif()




set(PICO_PLATFORM rp2350)
if (NOT PICO_PLATFORM AND NOT DEFINED ENV{PICO_PLATFORM})
    message("PICO_PLATFORM not defined, defaulting to rp2040")
    set(PICO_PLATFORM rp2040)
endif()
add_compile_definitions(PICO_PLATFORM=${PICO_PLATFORM})

# HW2-4 are custom RP2350B-based boards. Tell the SDK that by pointing
# PICO_BOARD at our local board header (boards/creature_controller.h), which
# sets PICO_RP2350A=0. That gives us NUM_BANK0_GPIOS=48 and the right default
# for PICO_PIO_USE_GPIO_BASE so PIO state machines can actually drive pins above
# 31 (e.g. the HW4 Dynamixel status LED chain on GPIO 34).
#
# HW5 is an RP2350A board with 16 MB of flash and a UART console, described by
# boards/creature_controller_hw5.h.
list(APPEND PICO_BOARD_HEADER_DIRS ${CMAKE_CURRENT_LIST_DIR}/boards)
if ("5" IN_LIST HARDWARE_VERSIONS)
    set(PICO_BOARD creature_controller_hw5)
else()
    set(PICO_BOARD creature_controller)
endif()

# Pull in the Pico SDK
include($ENV{PICO_SDK_PATH}/external/pico_sdk_import.cmake)

# Make sure we have the right version of the SDK
if (PICO_SDK_VERSION_STRING VERSION_LESS "2.2.0")
    message(FATAL_ERROR "Raspberry Pi Pico SDK version 2.2.0 (or later) required. Your version is ${PICO_SDK_VERSION_STRING}")
endif()


# Pull in FreeRTOS from RPI directly so we get the RP2350 support
if(PICO_PLATFORM STREQUAL "rp2040")
    add_compile_definitions(PICO_PLATFORM_IS_RP2350=0)
    include($ENV{PICO_SDK_PATH}/../FreeRTOS-Kernel/portable/ThirdParty/GCC/RP2040/FreeRTOS_Kernel_import.cmake)
else()
    if (PICO_PLATFORM STREQUAL "rp2350-riscv")
        add_compile_definitions(PICO_PLATFORM_IS_RP2350=1)
        include($ENV{PICO_SDK_PATH}/../FreeRTOS-Kernel/portable/ThirdParty/GCC/RP2350_RISC-V/FreeRTOS_Kernel_import.cmake)
    else()
        add_compile_definitions(PICO_PLATFORM_IS_RP2350=1)
        include($ENV{PICO_SDK_PATH}/../FreeRTOS-Kernel/portable/ThirdParty/GCC/RP2350_ARM_NTZ/FreeRTOS_Kernel_import.cmake)
    endif()
endif()

# Log which version we're building
message("Building for platform ${PICO_PLATFORM}")

project(creature-firmware
        VERSION "5.0.0"
        DESCRIPTION "Pi Pico Firmwares for April's Creatures"
        HOMEPAGE_URL https://github.com/opsnlops/creature-controller/firmware
        LANGUAGES C CXX ASM)

set(CMAKE_C_STANDARD 11)


# Initialize the SDK
pico_sdk_init()

# Add FreeRTOS debugging support for CLion
add_compile_definitions(
        FREERTOS_ENABLE_TRACE=1
        configUSE_TRACE_FACILITY=1
        configRECORD_STACK_HIGH_ADDRESS=1
        configGENERATE_RUN_TIME_STATS=1
)

# Ensure we're using the hardware floating point
set(PICO_DEFAULT_FLOAT_IMPL pico_float_pico)
set(PICO_DEFAULT_DOUBLE_IMPL pico_double_pico)

# Set up common includes and libraries
set(COMMON_LIBS
        hardware_dma
        hardware_i2c
        hardware_gpio
        hardware_pio
        hardware_pwm
        hardware_spi
        hardware_uart
        pico_stdlib
        pico_rand
        pico_unique_id
        pico_multicore
        pico_async_context_freertos
        FreeRTOS-Kernel-Heap4
)

set(COMMON_INCLUDES
        src/
        generated/
        ${CMAKE_BINARY_DIR}/generated/
)

set(COMMON_SOURCES
        src/types.h
        src/debug/blinker.h
        src/debug/blinker.c
        src/debug/remote_logging.h
        src/debug/remote_logging.c
        src/debug/sensor_reporter.h
        src/debug/sensor_reporter.c
        src/debug/stats_reporter.h
        src/debug/stats_reporter.c
        src/device/colors.h
        src/device/colors.c
        src/device/eeprom.h
        src/device/eeprom.c
        src/device/eeprom_hours.h
        src/device/eeprom_hours.c
        src/device/mcp3304.h
        src/device/mcp3304.c
        src/device/mcp9808.h
        src/device/mcp9808.c
        src/device/pac1954.h
        src/device/pac1954.c
        src/device/power_control.h
        src/device/power_control.c
        src/device/status_lights.h
        src/device/status_lights.c
        src/freertos_hooks.c
        src/io/i2c.h
        src/io/i2c.c
        src/logging/logging.h
        src/logging/logging.c
        src/sensor/sensor.h
        src/sensor/sensor.c
        src/util/ranges.h
        src/util/ranges.c
        src/util/string_utils.h
        src/util/string_utils.c
        src/watchdog/watchdog.h
        src/watchdog/watchdog.c
)


# Configure version.h from version.h.in
configure_file(src/version.h.in ${CMAKE_BINARY_DIR}/generated/version.h)

#
# Per-binary configuration
#

# Controller
set(CONTROLLER_ADDITIONAL_SOURCES

        # The star of the show
        src/controller/main.c
        src/controller/config.h
        src/controller/controller.h
        src/controller/controller.c
        src/controller/logger_hook.c
        src/io/message_processor.h
        src/io/message_processor.c
        src/io/responsive_analog_read_filter.h
        src/io/responsive_analog_read_filter.c
        src/io/spi.h
        src/io/spi.c
        src/io/uart_serial.h
        src/io/uart_serial.c
        src/io/usb_serial.h
        src/io/usb_serial.c
        src/io/usb_workers.c
        src/messaging/messaging.h
        src/messaging/messaging.c
        src/messaging/processors/config_message.h
        src/messaging/processors/config_message.c
        src/messaging/processors/emergency_stop_message.h
        src/messaging/processors/emergency_stop_message.c
        src/messaging/processors/ping_message.h
        src/messaging/processors/ping_message.c
        src/messaging/processors/position_message.h
        src/messaging/processors/position_message.c
        src/usb/usb.h
        src/usb/usb.c
        src/usb/usb_descriptors.c
)

set(CONTROLLER_ADDITIONAL_LIBS
        tinyusb_device
        tinyusb_board
)

set(CONTROLLER_ADDITIONAL_INCLUDES
)

# USBC-PD Test (usbc_pd)
set(USBC_PD_ADDITIONAL_SOURCES
        src/usbc_pd/main.c

        # We need the controller for the status lights only
        src/controller/controller.h
        src/controller/controller.c
        src/usbc_pd/sensortest.h
        src/usbc_pd/sensortest.c
)

set(USBC_PD_ADDITIONAL_LIBS
)

set(USBC_PD_ADDITIONAL_INCLUDES
)


# i2c EEPROM Programmer
set(PROGRAMMER_ADDITIONAL_SOURCES
        src/programmer/main.c
        src/programmer/i2c_programmer.h
        src/programmer/i2c_programmer.c
        src/programmer/shell.h
        src/programmer/shell.c
        src/programmer/usb.h
        src/programmer/usb.c
        src/programmer/usb_descriptors.c
)

set(PROGRAMMER_ADDITIONAL_LIBS
        tinyusb_device
        tinyusb_board
)

set(PROGRAMMER_ADDITIONAL_INCLUDES
)


# Dynamixel Protocol 2.0 library (shared, reusable by controller later)
set(DYNAMIXEL_SOURCES
        src/dynamixel/dynamixel_protocol.h
        src/dynamixel/dynamixel_protocol.c
        src/dynamixel/dynamixel_registers.h
        src/dynamixel/dynamixel_hal.h
        src/dynamixel/dynamixel_hal.c
        src/dynamixel/dynamixel_servo.h
        src/dynamixel/dynamixel_servo.c
)

# The controller pulls in the Dynamixel stack only on v4 and v5 hardware. This is
# applied per-version inside the firmware-creation loop below, so it cannot be
# appended to the shared source list here.

# Dynamixel Servo Tester
set(DYNAMIXEL_TESTER_ADDITIONAL_SOURCES
        ${DYNAMIXEL_SOURCES}
        src/dynamixel_tester/main.c
        src/dynamixel_tester/config.h
        src/dynamixel_tester/alive_display.h
        src/dynamixel_tester/alive_display.c
        src/dynamixel_tester/shell.h
        src/dynamixel_tester/shell.c
        src/dynamixel_tester/status_led.h
        src/dynamixel_tester/status_led.c
        src/dynamixel_tester/usb.h
        src/dynamixel_tester/usb.c
        src/dynamixel_tester/usb_descriptors.c
)

set(DYNAMIXEL_TESTER_ADDITIONAL_LIBS
        tinyusb_device
        tinyusb_board
)

set(DYNAMIXEL_TESTER_ADDITIONAL_INCLUDES
)


# Function to create firmware targets
function(create_firmware TARGET_NAME HW_VERSION ADDITIONAL_SOURCES ADDITIONAL_LIBS ADDITIONAL_INCLUDES)
    add_executable(${TARGET_NAME}
            ${COMMON_SOURCES}
            ${ADDITIONAL_SOURCES}
            FreeRTOSConfig.h
    )

    # Per-target hardware-version selection. These were previously global
    # add_compile_definitions(); making them per-target is what lets all
    # versions coexist in a single CMake configuration. The semantics are
    # identical to before: v4 hardware is a superset of v3.
    #
    # v5 is NOT a superset of v3 (no PWM servos, no servo power pins), so it
    # defines CC_VER5 alone. Code checks what a board can do through the
    # CC_HAS_* capability macros in src/controller/config.h rather than
    # through the version defines.
    if (HW_VERSION STREQUAL "2")
        target_compile_definitions(${TARGET_NAME} PRIVATE CC_VER2=1)
    elseif (HW_VERSION STREQUAL "3")
        target_compile_definitions(${TARGET_NAME} PRIVATE CC_VER3=1)
    elseif (HW_VERSION STREQUAL "4")
        target_compile_definitions(${TARGET_NAME} PRIVATE CC_VER4=1 CC_VER3=1)
    elseif (HW_VERSION STREQUAL "5")
        target_compile_definitions(${TARGET_NAME} PRIVATE CC_VER5=1)
    else()
        message(FATAL_ERROR "create_firmware: unsupported HW_VERSION '${HW_VERSION}'")
    endif()

    pico_generate_pio_header(${TARGET_NAME} ${CMAKE_CURRENT_LIST_DIR}/src/io/uart_rx.pio OUTPUT_DIR ${CMAKE_CURRENT_LIST_DIR}/generated)
    pico_generate_pio_header(${TARGET_NAME} ${CMAKE_CURRENT_LIST_DIR}/src/io/uart_tx.pio OUTPUT_DIR ${CMAKE_CURRENT_LIST_DIR}/generated)
    pico_generate_pio_header(${TARGET_NAME} ${CMAKE_CURRENT_LIST_DIR}/src/device/ws2812.pio OUTPUT_DIR ${CMAKE_CURRENT_LIST_DIR}/generated)

    target_include_directories(${TARGET_NAME} PRIVATE
            ${COMMON_INCLUDES}
            ${ADDITIONAL_INCLUDES}
            ${CMAKE_CURRENT_LIST_DIR}
    )

    target_link_libraries(${TARGET_NAME}
            ${COMMON_LIBS}
            ${ADDITIONAL_LIBS}
    )

    pico_enable_stdio_usb(${TARGET_NAME} 0)
    pico_enable_stdio_uart(${TARGET_NAME} 1)
    pico_add_extra_outputs(${TARGET_NAME})
endfunction()



# Create the full set of firmware targets for every requested hardware version.
foreach(V IN LISTS HARDWARE_VERSIONS)

    # The controller pulls in the Dynamixel stack only on v4 and v5 hardware.
    set(CONTROLLER_SOURCES_FOR_VERSION ${CONTROLLER_ADDITIONAL_SOURCES})
    if (V STREQUAL "4" OR V STREQUAL "5")
        list(APPEND CONTROLLER_SOURCES_FOR_VERSION ${DYNAMIXEL_SOURCES})
    endif()

    create_firmware("controller-${PICO_PLATFORM}-hw${V}" "${V}"
            "${CONTROLLER_SOURCES_FOR_VERSION}"
            "${CONTROLLER_ADDITIONAL_LIBS}"
            "${CONTROLLER_ADDITIONAL_INCLUDES}"
    )

    create_firmware("usbc_pd-${PICO_PLATFORM}-hw${V}" "${V}"
            "${USBC_PD_ADDITIONAL_SOURCES}"
            "${USBC_PD_ADDITIONAL_LIBS}"
            "${USBC_PD_ADDITIONAL_INCLUDES}"
    )

    create_firmware("programmer-${PICO_PLATFORM}-hw${V}" "${V}"
            "${PROGRAMMER_ADDITIONAL_SOURCES}"
            "${PROGRAMMER_ADDITIONAL_LIBS}"
            "${PROGRAMMER_ADDITIONAL_INCLUDES}"
    )

    create_firmware("dynamixel-tester-${PICO_PLATFORM}-hw${V}" "${V}"
            "${DYNAMIXEL_TESTER_ADDITIONAL_SOURCES}"
            "${DYNAMIXEL_TESTER_ADDITIONAL_LIBS}"
            "${DYNAMIXEL_TESTER_ADDITIONAL_INCLUDES}"
    )

endforeach()

# HW5 PAC1954 step calibration (pac-cal). A bare SDK program with USB stdio
# and no FreeRTOS: it only steps the pixels and the CPU load and reads the
# PAC1954.
if ("5" IN_LIST HARDWARE_VERSIONS)
    set(PAC_CAL_TARGET "pac-cal-${PICO_PLATFORM}-hw5")
    add_executable(${PAC_CAL_TARGET}
            src/pac_cal/main.c
            src/pac_cal/pac_cal_config.h
    )
    target_compile_definitions(${PAC_CAL_TARGET} PRIVATE CC_VER5=1)
    target_include_directories(${PAC_CAL_TARGET} PRIVATE
            src/
            generated/
            ${CMAKE_BINARY_DIR}/generated/
    )
    pico_generate_pio_header(${PAC_CAL_TARGET} ${CMAKE_CURRENT_LIST_DIR}/src/device/ws2812.pio OUTPUT_DIR ${CMAKE_CURRENT_LIST_DIR}/generated)
    target_link_libraries(${PAC_CAL_TARGET}
            pico_stdlib
            pico_multicore
            hardware_i2c
            hardware_pio
    )
    pico_enable_stdio_usb(${PAC_CAL_TARGET} 1)
    pico_enable_stdio_uart(${PAC_CAL_TARGET} 0)
    pico_add_extra_outputs(${PAC_CAL_TARGET})
endif ()
