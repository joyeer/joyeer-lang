# The runtime is Joyeer (docs/impl/runtime.md): "core" modules compiled
# by the just-built compiler into separate archive members, including the core
# (everything but the entry), the entry (the program startup logic and, on Windows, the
# own entry point `joyeer_start`) and the main wrappers (the C `main` / `wmain`). They are
# separate objects so that linking the core into a test executable does not add a second
# entry point to it, and a Windows program that starts at `joyeer_start` leaves the C
# wrappers, and so every reference to the C library, out of the link. The fourth object holds
# the thread, mutex and condition functions (decision 0016): on the links that load archive
# members lazily, a program that never references it never gets its operating-system imports.
# runtime.h and native.h stay as the C declarations of its ABI for native libraries.
#
# The Joyeer sources are listed explicitly; add a file here when adding it.
set(JOYEER_RUNTIME_CORE_SOURCES
        "${CMAKE_CURRENT_SOURCE_DIR}/core/utf8.joyeer"
        "${CMAKE_CURRENT_SOURCE_DIR}/core/strings.joyeer"
        "${CMAKE_CURRENT_SOURCE_DIR}/core/locks.joyeer"
        "${CMAKE_CURRENT_SOURCE_DIR}/core/panic.joyeer"
        "${CMAKE_CURRENT_SOURCE_DIR}/core/streams.joyeer"
        "${CMAKE_CURRENT_SOURCE_DIR}/core/allocator.joyeer"
        "${CMAKE_CURRENT_SOURCE_DIR}/core/text.joyeer"
        "${CMAKE_CURRENT_SOURCE_DIR}/core/print.joyeer"
        "${CMAKE_CURRENT_SOURCE_DIR}/core/arrays.joyeer"
        "${CMAKE_CURRENT_SOURCE_DIR}/core/dictionaries.joyeer"
        "${CMAKE_CURRENT_SOURCE_DIR}/core/floats.joyeer"
)
# The entry logic is shared with the entry encoding tests, a sibling directory.
set(JOYEER_RUNTIME_ENTRY_LOGIC "${CMAKE_CURRENT_SOURCE_DIR}/core/entry.joyeer" CACHE INTERNAL "")
set(JOYEER_RUNTIME_ENTRY_SOURCES
        "${JOYEER_RUNTIME_ENTRY_LOGIC}"
        "${CMAKE_CURRENT_SOURCE_DIR}/core/entry_start.joyeer"
)
# The C `main` / `wmain` wrappers are a third object: a Windows program that starts at
# `joyeer_start` is linked without it, and so without any reference to the C library.
set(JOYEER_RUNTIME_MAIN_SOURCES
        "${CMAKE_CURRENT_SOURCE_DIR}/core/entry_main.joyeer"
)

# The thread functions are a fourth object, referenced only by programs that use threads.
set(JOYEER_RUNTIME_THREADS_SOURCES
        "${CMAKE_CURRENT_SOURCE_DIR}/core/threads.joyeer"
)

# The channel functions are a fifth object, referenced only by programs that create a channel.
set(JOYEER_RUNTIME_CHANNELS_SOURCES
        "${CMAKE_CURRENT_SOURCE_DIR}/core/channels.joyeer"
)

# Compiles Joyeer sources as one runtime core module into OBJECT. Optimized in
# every configuration except Debug, which keeps full debug information so a crash
# inside the runtime shows Joyeer frames.
function(joyeer_runtime_core_object OBJECT MODULE COMMENT)
    add_custom_command(
            OUTPUT "${OBJECT}"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>"
            COMMAND "$<TARGET_FILE:joyeer>"
                    --module-name ${MODULE}
                    --runtime-core-module ${MODULE}
                    "$<IF:$<CONFIG:Debug>,-O0,-O2>"
                    "$<IF:$<CONFIG:Debug>,-gfull,-g0>"
                    --emit-runtime-object "${OBJECT}"
                    -- ${ARGN}
            DEPENDS joyeer JoyeerBackend ${ARGN}
            COMMENT "${COMMENT}"
            VERBATIM)
    set_source_files_properties("${OBJECT}" PROPERTIES GENERATED TRUE EXTERNAL_OBJECT TRUE)
endfunction()

set(JOYEER_RUNTIME_CORE_OBJECT
        "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/runtime-core${CMAKE_C_OUTPUT_EXTENSION}")
set(JOYEER_RUNTIME_ENTRY_OBJECT
        "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/runtime-entry${CMAKE_C_OUTPUT_EXTENSION}")
set(JOYEER_RUNTIME_MAIN_OBJECT
        "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/runtime-main${CMAKE_C_OUTPUT_EXTENSION}")
joyeer_runtime_core_object("${JOYEER_RUNTIME_CORE_OBJECT}" runtime.core
        "Compiling the Joyeer runtime core" ${JOYEER_RUNTIME_CORE_SOURCES})
joyeer_runtime_core_object("${JOYEER_RUNTIME_ENTRY_OBJECT}" runtime.entry
        "Compiling the Joyeer runtime entry" ${JOYEER_RUNTIME_ENTRY_SOURCES})
joyeer_runtime_core_object("${JOYEER_RUNTIME_MAIN_OBJECT}" runtime.main
        "Compiling the Joyeer C entry wrappers" ${JOYEER_RUNTIME_MAIN_SOURCES})
set(JOYEER_RUNTIME_THREADS_OBJECT
        "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/runtime-threads${CMAKE_C_OUTPUT_EXTENSION}")
joyeer_runtime_core_object("${JOYEER_RUNTIME_THREADS_OBJECT}" runtime.threads
        "Compiling the Joyeer runtime threads" ${JOYEER_RUNTIME_THREADS_SOURCES})
set(JOYEER_RUNTIME_CHANNELS_OBJECT
        "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/runtime-channels${CMAKE_C_OUTPUT_EXTENSION}")
joyeer_runtime_core_object("${JOYEER_RUNTIME_CHANNELS_OBJECT}" runtime.channels
        "Compiling the Joyeer runtime channels" ${JOYEER_RUNTIME_CHANNELS_SOURCES})

# The archive holds only these Joyeer objects, so the target needs its linker
# language named (tests/unittests/runtime checks the members).
add_library(JoyeerRuntime STATIC
        "${JOYEER_RUNTIME_CORE_OBJECT}"
        "${JOYEER_RUNTIME_ENTRY_OBJECT}"
        "${JOYEER_RUNTIME_MAIN_OBJECT}"
        "${JOYEER_RUNTIME_THREADS_OBJECT}"
        "${JOYEER_RUNTIME_CHANNELS_OBJECT}"
)
if(JOYEER_WINDOWS_ARCH STREQUAL "arm64")
    set(memory_object "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/runtime-memory-windows-arm64${CMAKE_C_OUTPUT_EXTENSION}")
    joyeer_runtime_core_object("${memory_object}" runtime.windows_memory
            "Compiling the Joyeer Windows ARM64 memory helpers"
            "${CMAKE_CURRENT_SOURCE_DIR}/core/memory_windows_arm64.joyeer")
    target_sources(JoyeerRuntime PRIVATE "${memory_object}")
    set_target_properties(JoyeerRuntime PROPERTIES JOYEER_WINDOWS_MEMORY_OBJECT "${memory_object}")
endif()
target_include_directories(JoyeerRuntime PUBLIC ${JOYEER_RUNTIME_INCLUDE_DIR})
# The symbol gates in tests/unittests/runtime read the object paths from here.
set_target_properties(JoyeerRuntime PROPERTIES
        JOYEER_CORE_OBJECT "${JOYEER_RUNTIME_CORE_OBJECT}"
        JOYEER_ENTRY_OBJECT "${JOYEER_RUNTIME_ENTRY_OBJECT}"
        JOYEER_MAIN_OBJECT "${JOYEER_RUNTIME_MAIN_OBJECT}"
        JOYEER_THREADS_OBJECT "${JOYEER_RUNTIME_THREADS_OBJECT}"
        JOYEER_CHANNELS_OBJECT "${JOYEER_RUNTIME_CHANNELS_OBJECT}")
set_target_properties(JoyeerRuntime PROPERTIES LINKER_LANGUAGE C)

if(JOYEER_SANITIZE_RUNTIME)
    set(sanitized_core "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/runtime-core-asan${CMAKE_C_OUTPUT_EXTENSION}")
    add_custom_command(
        OUTPUT "${sanitized_core}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>"
        COMMAND "$<TARGET_FILE:joyeer>"
            --module-name runtime.core --runtime-core-module runtime.core
            "$<IF:$<CONFIG:Debug>,-O0,-O2>" -gfull
            --emit-asan-runtime-object "${sanitized_core}" -- ${JOYEER_RUNTIME_CORE_SOURCES}
        DEPENDS joyeer JoyeerBackend ${JOYEER_RUNTIME_CORE_SOURCES}
        COMMENT "Compiling the Joyeer runtime core with AddressSanitizer"
        VERBATIM)
    set_source_files_properties("${sanitized_core}" PROPERTIES GENERATED TRUE EXTERNAL_OBJECT TRUE)
    add_library(JoyeerAsanRuntime STATIC "${sanitized_core}")
    set_target_properties(JoyeerAsanRuntime PROPERTIES LINKER_LANGUAGE C)
    target_include_directories(JoyeerAsanRuntime PUBLIC ${JOYEER_RUNTIME_INCLUDE_DIR})
endif()

if(JOYEER_BUILD_IOS_RUNTIME)
    if(NOT APPLE OR CMAKE_CROSSCOMPILING)
        message(FATAL_ERROR "JOYEER_BUILD_IOS_RUNTIME requires a native macOS ARM64 host")
    endif()
    set(JOYEER_IOS_DEPLOYMENT_TARGET "17.0" CACHE STRING
            "Minimum iOS/iPadOS deployment version for Joyeer iOS runtime archives")
    if(NOT JOYEER_IOS_DEPLOYMENT_TARGET MATCHES "^([1-9][0-9]*)(\\.[0-9]+)?(\\.[0-9]+)?$" OR
       CMAKE_MATCH_1 LESS 16)
        message(FATAL_ERROR
                "JOYEER_IOS_DEPLOYMENT_TARGET must be a valid iOS version >= 16.0 (got '${JOYEER_IOS_DEPLOYMENT_TARGET}')")
    endif()

    function(joyeer_ios_runtime_archive TARGET_NAME OUTPUT_NAME TRIPLE TAG)
        set(ios_dir "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/${TAG}")
        set(core_obj "${ios_dir}/runtime-core.o")
        set(entry_obj "${ios_dir}/runtime-entry.o")
        set(threads_obj "${ios_dir}/runtime-threads.o")
        set(channels_obj "${ios_dir}/runtime-channels.o")
        set(archive_path "${JOYEER_LIB_OUTPUT_INTDIR}/${OUTPUT_NAME}")

        foreach(spec
                "core;runtime.core;${core_obj};JOYEER_RUNTIME_CORE_SOURCES"
                "entry;runtime.entry;${entry_obj};JOYEER_RUNTIME_ENTRY_SOURCES"
                "threads;runtime.threads;${threads_obj};JOYEER_RUNTIME_THREADS_SOURCES"
                "channels;runtime.channels;${channels_obj};JOYEER_RUNTIME_CHANNELS_SOURCES")
            list(GET spec 0 part_name)
            list(GET spec 1 module_name)
            list(GET spec 2 obj_path)
            list(GET spec 3 sources_var)
            add_custom_command(
                    OUTPUT "${obj_path}"
                    COMMAND "${CMAKE_COMMAND}" -E make_directory "${ios_dir}"
                    COMMAND "$<TARGET_FILE:joyeer>"
                            --target "${TRIPLE}"
                            --module-name ${module_name}
                            --runtime-core-module ${module_name}
                            "$<IF:$<CONFIG:Debug>,-O0,-O2>"
                            "$<IF:$<CONFIG:Debug>,-gfull,-g0>"
                            --emit-runtime-object "${obj_path}"
                            -- ${${sources_var}}
                    DEPENDS joyeer JoyeerBackend ${${sources_var}}
                    COMMENT "Compiling Joyeer iOS runtime (${TAG}: ${part_name})"
                    VERBATIM)
        endforeach()

        add_custom_command(
                OUTPUT "${archive_path}"
                COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_BINARY_DIR}/lib"
                COMMAND "${CMAKE_COMMAND}" -E rm -f "${archive_path}"
                COMMAND "${CMAKE_AR}" rcs "${archive_path}"
                        "${core_obj}" "${entry_obj}" "${threads_obj}" "${channels_obj}"
                DEPENDS "${core_obj}" "${entry_obj}" "${threads_obj}" "${channels_obj}"
                COMMENT "Archiving ${OUTPUT_NAME} (${TRIPLE})"
                VERBATIM)
        add_custom_target(${TARGET_NAME} ALL DEPENDS "${archive_path}")
        set_target_properties(${TARGET_NAME} PROPERTIES
                JOYEER_IOS_ARCHIVE "${archive_path}"
                JOYEER_IOS_CORE_OBJECT "${core_obj}"
                JOYEER_IOS_ENTRY_OBJECT "${entry_obj}"
                JOYEER_IOS_THREADS_OBJECT "${threads_obj}"
                JOYEER_IOS_CHANNELS_OBJECT "${channels_obj}")
    endfunction()

    joyeer_ios_runtime_archive(JoyeerRuntimeIOS "libJoyeerRuntime-ios.a"
            "arm64-apple-ios${JOYEER_IOS_DEPLOYMENT_TARGET}" "ios")
    joyeer_ios_runtime_archive(JoyeerRuntimeIOSSimulator "libJoyeerRuntime-iossim.a"
            "arm64-apple-ios${JOYEER_IOS_DEPLOYMENT_TARGET}-simulator" "iossim")
endif()
