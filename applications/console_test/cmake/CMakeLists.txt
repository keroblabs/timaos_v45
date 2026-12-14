cmake_minimum_required(VERSION 3.18)

set(TIMA_TARGET "host_linux" CACHE STRING "Console target: host_linux or stm32h750")
set_property(CACHE TIMA_TARGET PROPERTY STRINGS host_linux stm32h750)

get_filename_component(TIMA_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
if(TIMA_TARGET STREQUAL "host_linux")
    set(TIMA_BOARD_DIR "${TIMA_ROOT}/boards/host_linux")
elseif(TIMA_TARGET STREQUAL "stm32h750")
    set(TIMA_BOARD_DIR "${TIMA_ROOT}/boards/stm32h7")
else()
    message(FATAL_ERROR "TIMA_TARGET must be host_linux or stm32h750")
endif()

include("${TIMA_BOARD_DIR}/cmake/board.cmake")
project(console_test LANGUAGES ${TIMA_BOARD_LANGUAGES})
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
include("${TIMA_ROOT}/fiber/fiber.cmake")

function(configure_console_target target)
    target_sources(${target} PRIVATE
        ${SOURCE_FILES_FIBER}
        "${TIMA_ROOT}/interface/debug.c"
        "${TIMA_ROOT}/interface/heap.c"
        "${TIMA_ROOT}/interface/timer.c"
        "${TIMA_ROOT}/system/device.c"
        "${TIMA_ROOT}/system/system.c"
    )
    set_target_properties(${target} PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
    target_compile_definitions(${target} PRIVATE TIMA_USE_CONFIG USE_FIBER)
    target_include_directories(${target} PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/../source"
        "${FIBER_INCLUDE_PATH}"
        "${TIMA_ROOT}/interface"
        "${TIMA_ROOT}/system"
    )
    if(TIMA_TARGET STREQUAL "host_linux" AND TIMA_HOST_DISK_IMAGE)
        target_sources(${target} PRIVATE
            "${TIMA_ROOT}/fatfs/ff.c"
            "${TIMA_ROOT}/fatfs/ffunicode.c"
        )
        target_include_directories(${target} PRIVATE "${TIMA_ROOT}/fatfs")
    endif()
    board_configure_target(${target})
endfunction()

add_executable(console_test
    "${TIMA_ROOT}/applications/main.c"
    ../source/app_main.c
)
configure_console_target(console_test)

if(TIMA_TARGET STREQUAL "host_linux")
    option(BUILD_TESTING "Build the Linux fiber regression test" OFF)
    if(BUILD_TESTING)
        include(CTest)
        add_executable(tima_host_fiber_test
            "${TIMA_BOARD_DIR}/fiber/tests/fiber_test.c"
            "${TIMA_ROOT}/framework/pipe.c"
        )
        configure_console_target(tima_host_fiber_test)
        target_include_directories(tima_host_fiber_test PRIVATE "${TIMA_ROOT}/framework")
        add_test(NAME tima_host_fiber COMMAND tima_host_fiber_test)
        set_tests_properties(tima_host_fiber PROPERTIES TIMEOUT 10)
    endif()
endif()
