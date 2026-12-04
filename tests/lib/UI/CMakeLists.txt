get_target_property(ui_package JoyeerUI JOYEER_PACKAGE_DIRECTORY)

add_executable(UIOracle oracle.c)
target_include_directories(UIOracle PRIVATE
    "${JOYEER_SOURCE_DIR}"
    "${JOYEER_SOURCE_DIR}/lib/UI/PlatformHAL/native"
    "${JOYEER_RUNTIME_INCLUDE_DIR}")
target_link_libraries(UIOracle PRIVATE JoyeerUI)
set_target_properties(UIOracle PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED ON
    MSVC_RUNTIME_LIBRARY MultiThreaded)

add_test(NAME UI.NativeOracle
    COMMAND "$<TARGET_FILE:UIOracle>")
set_tests_properties(UI.NativeOracle PROPERTIES LABELS "ui;native" TIMEOUT 90)

set(ui_module_args
    "--module-source;UI.PlatformHAL=${JOYEER_SOURCE_DIR}/lib/UI/PlatformHAL/wire.joyeer;"
    "--module-source;UI.PlatformHAL=${JOYEER_SOURCE_DIR}/lib/UI/PlatformHAL/window.joyeer;"
    "--module-source;UI.PlatformHAL=${JOYEER_SOURCE_DIR}/lib/UI/PlatformHAL/scene.joyeer;"
    "--module-source;UI.PlatformHAL=${JOYEER_SOURCE_DIR}/lib/UI/PlatformHAL/text.joyeer;"
    "--runtime-module;UI.PlatformHAL;"
    "--module-source;UI=${JOYEER_SOURCE_DIR}/lib/UI/primitives.joyeer;"
    "--module-source;UI=${JOYEER_SOURCE_DIR}/lib/UI/window.joyeer;"
    "--module-source;UI=${JOYEER_SOURCE_DIR}/lib/UI/scene.joyeer;"
    "--module-source;UI=${JOYEER_SOURCE_DIR}/lib/UI/atlas.joyeer;"
    "--module-source;UI=${JOYEER_SOURCE_DIR}/lib/UI/text.joyeer;"
    "--module-source;UI=${JOYEER_SOURCE_DIR}/lib/UI/layout.joyeer;"
    "--module-source;UI=${JOYEER_SOURCE_DIR}/lib/UI/style.joyeer;"
    "--module-source;UI=${JOYEER_SOURCE_DIR}/lib/UI/element.joyeer;"
    "--module-source;UI=${JOYEER_SOURCE_DIR}/lib/UI/retained.joyeer;"
    "--module-source;UI=${JOYEER_SOURCE_DIR}/lib/UI/app.joyeer;"
    "--link-library;$<TARGET_FILE:JoyeerUI>;")

foreach(profile IN ITEMS Debug Optimized)
    if(profile STREQUAL Debug)
        set(flags -O0 ${joyeer_test_native_debug})
    else()
        set(flags -O2 -g0)
    endif()
    add_test(NAME "UI.Tests${profile}"
        COMMAND "${CMAKE_COMMAND}"
            "-DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>"
            "-DINPUT_FILE=${CMAKE_CURRENT_SOURCE_DIR}/main.joyeer"
            "-DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/ui-tests-${profile}${CMAKE_EXECUTABLE_SUFFIX}"
            "-DCOMPILER_ARGS=--no-stdlib;--module-name;UITests;${ui_module_args}${flags}"
            "-DEXPECTED_OUTPUT=UI M3 tests passed\n"
            -P "${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeExecutable.cmake")
    set_tests_properties("UI.Tests${profile}" PROPERTIES LABELS "ui;native" TIMEOUT 90)
endforeach()

if(JOYEER_BUILD_FERN)
    add_test(NAME UI.Fern
        COMMAND "${JOYEER_FERN_EXECUTABLE}" test
            --compiler "$<TARGET_FILE:joyeer>"
            --workspace "${ui_package}/workspace.toml")
    set_tests_properties(UI.Fern PROPERTIES LABELS "ui;native;fern" TIMEOUT 90)
endif()
