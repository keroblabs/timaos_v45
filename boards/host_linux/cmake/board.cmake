set(TIMA_BOARD_LANGUAGES C)
option(FIBER_USE_LIBUCONTEXT "Use libucontext instead of the C library's ucontext" OFF)
set(TIMA_HOST_DISK_IMAGE "" CACHE FILEPATH "Optional existing 16 MiB raw disk image")

function(board_configure_target target)
    if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR CMAKE_CROSSCOMPILING)
        message(FATAL_ERROR "The host_linux board requires a native Linux build directory")
    endif()

    get_filename_component(board_dir "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/.." ABSOLUTE)
    target_sources(${target} PRIVATE
        "${board_dir}/fiber/fiber_port.c"
        "${board_dir}/fiber/intr_handler.c"
        "${board_dir}/library/console_driver.c"
        "${board_dir}/library/ms_timer.c"
        "${board_dir}/library/system_heap.c"
    )
    target_compile_definitions(${target} PRIVATE
        FIBER_HOST_LINUX FIBER_DEFAULT_STACK=65536u FIBER_MIN_STACK=16384u FIBER_STACK_ALIGNMENT=16u
    )
    target_include_directories(${target} PRIVATE "${board_dir}/fiber")

    if(FIBER_USE_LIBUCONTEXT)
        find_path(LIBUCONTEXT_INCLUDE_DIR libucontext/libucontext.h)
        find_library(LIBUCONTEXT_LIBRARY ucontext)
        if(NOT LIBUCONTEXT_INCLUDE_DIR OR NOT LIBUCONTEXT_LIBRARY)
            message(FATAL_ERROR "FIBER_USE_LIBUCONTEXT needs the libucontext header and library")
        endif()
        target_compile_definitions(${target} PRIVATE FIBER_USE_LIBUCONTEXT)
        target_include_directories(${target} PRIVATE "${LIBUCONTEXT_INCLUDE_DIR}")
        target_link_libraries(${target} PRIVATE "${LIBUCONTEXT_LIBRARY}")
    endif()

    if(TIMA_HOST_DISK_IMAGE)
        target_sources(${target} PRIVATE "${board_dir}/library/file_disc.c")
        target_compile_definitions(${target} PRIVATE TIMA_HOST_DISK_IMAGE="${TIMA_HOST_DISK_IMAGE}")
    endif()
endfunction()
