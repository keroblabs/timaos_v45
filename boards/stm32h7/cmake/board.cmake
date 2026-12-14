set(TIMA_BOARD_LANGUAGES C ASM)

if(NOT CMAKE_TOOLCHAIN_FILE)
    set(CMAKE_TOOLCHAIN_FILE "${CMAKE_CURRENT_LIST_DIR}/toolchain.cmake" CACHE FILEPATH
        "STM32H750 GNU Arm toolchain")
endif()

function(board_configure_target target)
    if(NOT CMAKE_CROSSCOMPILING OR NOT CMAKE_SYSTEM_PROCESSOR STREQUAL "arm")
        message(FATAL_ERROR "Configure the STM32H750 board in a fresh build directory with the Arm toolchain")
    endif()

    get_filename_component(board_dir "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/.." ABSOLUTE)
    get_filename_component(framework_dir "${board_dir}/../../framework" ABSOLUTE)
    set(hal_dir "${board_dir}/stm32h7xx-hal-driver")
    set(linker_script "${board_dir}/link/STM32H750VBTX_FLASH.ld")
    if(NOT EXISTS "${linker_script}")
        message(FATAL_ERROR "Required linker script is missing: ${linker_script}")
    endif()

    target_sources(${target} PRIVATE
        "${framework_dir}/buffer.c"
        "${board_dir}/boot/Startup/startup_stm32h750vbtx.s"
        "${board_dir}/boot/Startup/startup.c"
        "${board_dir}/boot/Startup/system_stm32h7xx.c"
        "${board_dir}/boot/Startup/stm32h7xx_hal_msp.c"
        "${board_dir}/boot/Startup/stm32h7xx_it.c"
        "${board_dir}/fiber/fiber_port.c"
        "${board_dir}/fiber/fiber_switch.s"
        "${board_dir}/library/ms_timer.c"
        "${board_dir}/library/uart_driver.c"
        "${board_dir}/library/system_heap.c"
        "${hal_dir}/Src/stm32h7xx_hal.c"
        "${hal_dir}/Src/stm32h7xx_hal_cortex.c"
        "${hal_dir}/Src/stm32h7xx_hal_gpio.c"
        "${hal_dir}/Src/stm32h7xx_hal_rcc.c"
        "${hal_dir}/Src/stm32h7xx_hal_rcc_ex.c"
        "${hal_dir}/Src/stm32h7xx_hal_uart.c"
    )
    target_include_directories(${target} PRIVATE
        "${framework_dir}"
        "${board_dir}/boot/Startup"
        "${board_dir}/fiber"
    )
    target_include_directories(${target} SYSTEM PRIVATE
        "${board_dir}/boot/CMSIS/Include"
        "${board_dir}/boot/CMSIS/Device/ST/STM32H7xx/Include"
        "${hal_dir}/Inc"
    )

    target_compile_definitions(${target} PRIVATE
        ARM STM32H750xx CORE_CM7 STM32H7 USE_HAL_DRIVER USE_SECTIONS
        STM32H7_USE_RESET_CLOCKS ENABLE_UART_1A
    )

    set(cpu_flags -mcpu=cortex-m7 -mthumb -mfpu=fpv5-d16 -mfloat-abi=hard)
    set_target_properties(${target} PROPERTIES SUFFIX ".elf" LINK_DEPENDS "${linker_script}")
    target_compile_options(${target} PRIVATE ${cpu_flags} -ffunction-sections -fdata-sections)
    target_link_options(${target} PRIVATE
        ${cpu_flags} -nostartfiles --specs=nano.specs --specs=nosys.specs
        "-T${linker_script}"
        "-Wl,--gc-sections,--print-memory-usage,-Map=${CMAKE_CURRENT_BINARY_DIR}/${target}.map"
    )

    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND "${CMAKE_OBJCOPY}" -O binary "$<TARGET_FILE:${target}>"
                "${CMAKE_CURRENT_BINARY_DIR}/${target}.bin"
        BYPRODUCTS "${CMAKE_CURRENT_BINARY_DIR}/${target}.bin"
        VERBATIM
    )
endfunction()
