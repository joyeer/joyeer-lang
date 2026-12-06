if(NOT WIN32 AND NOT APPLE)
    message(FATAL_ERROR
        "JOYEER_BUILD_UI currently supports Windows and Apple (macOS/iOS) only. "
        "Linux PlatformHAL backend is planned for Phase 4 (M4).")
endif()

include(FetchContent)
FetchContent_Declare(joyeer_sokol
    GIT_REPOSITORY https://github.com/floooh/sokol.git
    GIT_TAG 53d67d8a17025a75110f77acc805bfbba05e8e80
    SOURCE_SUBDIR joyeer-no-automatic-add-subdirectory)
FetchContent_MakeAvailable(joyeer_sokol)

# Keep sokol_gfx, OS windowing, and native text private in one optional archive, never JoyeerRuntime.
if(WIN32)
    add_library(JoyeerUI STATIC
        PlatformHAL/native/ui_win32.c
        PlatformHAL/native/ui_sokol.c
        PlatformHAL/native/ui_dwrite.cpp)
    target_compile_definitions(JoyeerUI PRIVATE
        WIN32_LEAN_AND_MEAN
        NOMINMAX
        UNICODE
        _UNICODE)
elseif(APPLE)
    enable_language(OBJC)
    add_library(JoyeerUI STATIC
        PlatformHAL/native/ui_macos.m
        PlatformHAL/native/ui_sokol_metal.m
        PlatformHAL/native/ui_coretext.m)
    # -fmodules emits Mach-O LC_LINKER_OPTION commands for Metal/QuartzCore/CoreText/CoreGraphics/Cocoa
    # so ld64.lld resolves Apple frameworks automatically only for executables that link JoyeerUI.
    target_compile_options(JoyeerUI PRIVATE -fmodules -fno-objc-arc)
    target_link_libraries(JoyeerUI INTERFACE
        "-framework Cocoa"
        "-framework Metal"
        "-framework QuartzCore"
        "-framework CoreText"
        "-framework CoreGraphics"
        "-framework CoreFoundation")
endif()
target_include_directories(JoyeerUI PRIVATE
    "${JOYEER_RUNTIME_INCLUDE_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/PlatformHAL/native"
    "${joyeer_sokol_SOURCE_DIR}")

set(package "${CMAKE_CURRENT_BINARY_DIR}/package/$<CONFIG>")
set_target_properties(JoyeerUI PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED ON
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
    MSVC_RUNTIME_LIBRARY MultiThreaded
    ARCHIVE_OUTPUT_DIRECTORY "${package}/UI.PlatformHAL/native"
    JOYEER_PACKAGE_DIRECTORY "${package}")

file(GENERATE OUTPUT "${package}/UI.PlatformHAL/wire.joyeer"
    INPUT "${CMAKE_CURRENT_SOURCE_DIR}/PlatformHAL/wire.joyeer")
file(GENERATE OUTPUT "${package}/UI.PlatformHAL/window.joyeer"
    INPUT "${CMAKE_CURRENT_SOURCE_DIR}/PlatformHAL/window.joyeer")
file(GENERATE OUTPUT "${package}/UI.PlatformHAL/scene.joyeer"
    INPUT "${CMAKE_CURRENT_SOURCE_DIR}/PlatformHAL/scene.joyeer")
file(GENERATE OUTPUT "${package}/UI.PlatformHAL/text.joyeer"
    INPUT "${CMAKE_CURRENT_SOURCE_DIR}/PlatformHAL/text.joyeer")
file(GENERATE OUTPUT "${package}/UI.PlatformHAL/licenses/sokol-LICENSE"
    INPUT "${joyeer_sokol_SOURCE_DIR}/LICENSE")
file(GENERATE OUTPUT "${package}/UI.PlatformHAL/licenses/Joyeer-LICENSE"
    INPUT "${JOYEER_SOURCE_DIR}/LICENSE")
file(GENERATE OUTPUT "${package}/UI.PlatformHAL/project.toml"
    CONTENT "schema-version = 1\n[module]\nname = 'UI.PlatformHAL'\nkind = 'source'\nsources = ['wire.joyeer', 'window.joyeer', 'scene.joyeer', 'text.joyeer']\ndependencies = []\nnative-bindings = true\nnative-libraries = ['native/$<TARGET_FILE_NAME:JoyeerUI>']\n")

file(GENERATE OUTPUT "${package}/UI/primitives.joyeer"
    INPUT "${CMAKE_CURRENT_SOURCE_DIR}/primitives.joyeer")
file(GENERATE OUTPUT "${package}/UI/scene.joyeer"
    INPUT "${CMAKE_CURRENT_SOURCE_DIR}/scene.joyeer")
file(GENERATE OUTPUT "${package}/UI/window.joyeer"
    INPUT "${CMAKE_CURRENT_SOURCE_DIR}/window.joyeer")
file(GENERATE OUTPUT "${package}/UI/atlas.joyeer"
    INPUT "${CMAKE_CURRENT_SOURCE_DIR}/atlas.joyeer")
file(GENERATE OUTPUT "${package}/UI/text.joyeer"
    INPUT "${CMAKE_CURRENT_SOURCE_DIR}/text.joyeer")
file(GENERATE OUTPUT "${package}/UI/layout.joyeer"
    INPUT "${CMAKE_CURRENT_SOURCE_DIR}/layout.joyeer")
file(GENERATE OUTPUT "${package}/UI/style.joyeer"
    INPUT "${CMAKE_CURRENT_SOURCE_DIR}/style.joyeer")
file(GENERATE OUTPUT "${package}/UI/element.joyeer"
    INPUT "${CMAKE_CURRENT_SOURCE_DIR}/element.joyeer")
file(GENERATE OUTPUT "${package}/UI/retained.joyeer"
    INPUT "${CMAKE_CURRENT_SOURCE_DIR}/retained.joyeer")
file(GENERATE OUTPUT "${package}/UI/app.joyeer"
    INPUT "${CMAKE_CURRENT_SOURCE_DIR}/app.joyeer")
file(GENERATE OUTPUT "${package}/UI/project.toml"
    CONTENT "schema-version = 1\n[module]\nname = 'UI'\nkind = 'source'\nsources = ['primitives.joyeer', 'scene.joyeer', 'window.joyeer', 'atlas.joyeer', 'text.joyeer', 'layout.joyeer', 'style.joyeer', 'element.joyeer', 'retained.joyeer', 'app.joyeer']\ndependencies = ['UI.PlatformHAL']\n")

file(GENERATE OUTPUT "${package}/UITests/main.joyeer"
    INPUT "${JOYEER_TESTS_DIR}/lib/UI/main.joyeer")
file(GENERATE OUTPUT "${package}/UITests/project.toml"
    CONTENT "schema-version = 1\n[module]\nname = 'UITests'\nkind = 'test'\noutput = 'ui-tests'\nsources = ['main.joyeer']\ndependencies = ['UI', 'UI.PlatformHAL']\n")
file(GENERATE OUTPUT "${package}/workspace.toml"
    CONTENT "schema-version = 1\n[workspace]\nmembers = ['UITests']\n")
# The staged toolchain lib/ (see the top-level CMakeLists.txt) installs UI.PlatformHAL and UI.
