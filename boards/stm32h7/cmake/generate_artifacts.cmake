foreach(required_variable IN ITEMS OBJDUMP NM OBJCOPY ELF LST VAR BIN)
    if(NOT DEFINED ${required_variable} OR "${${required_variable}}" STREQUAL "")
        message(FATAL_ERROR "generate_artifacts.cmake: ${required_variable} is required")
    endif()
endforeach()

if(NOT EXISTS "${ELF}")
    message(FATAL_ERROR "generate_artifacts.cmake: ELF does not exist: ${ELF}")
endif()

execute_process(
    COMMAND "${OBJDUMP}" -D -t "${ELF}"
    OUTPUT_FILE "${LST}"
    RESULT_VARIABLE result
)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "arm-none-eabi-objdump failed with exit code ${result}")
endif()

execute_process(
    COMMAND "${NM}" --print-size --numeric-sort --radix=x "${ELF}"
    OUTPUT_FILE "${VAR}"
    RESULT_VARIABLE result
)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "arm-none-eabi-nm failed with exit code ${result}")
endif()

execute_process(
    COMMAND "${OBJCOPY}" -O binary "${ELF}" "${BIN}"
    RESULT_VARIABLE result
)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "arm-none-eabi-objcopy failed with exit code ${result}")
endif()

