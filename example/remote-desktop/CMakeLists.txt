cmake_minimum_required(VERSION 3.20)
project(JoyeerRemoteDesktopHAL LANGUAGES C)

if(APPLE)
    enable_language(OBJC)
    add_library(JoyeerRemoteDesktopHostMacOS STATIC
        host/hal/native/rd_host_macos.m
        host/hal/native/rd_decoder_macos.m)
    # -fmodules emits Mach-O LC_LINKER_OPTION entries for Apple frameworks so
    # ld64.lld resolves ScreenCaptureKit, VideoToolbox, CoreMedia, CoreVideo,
    # CoreGraphics, AppKit, Foundation, and IOSurface automatically.
    target_compile_options(JoyeerRemoteDesktopHostMacOS PRIVATE
        -fmodules
        -fno-objc-arc
        -Wall
        -Wextra)
    target_include_directories(JoyeerRemoteDesktopHostMacOS PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/host/hal/native")
    set_target_properties(JoyeerRemoteDesktopHostMacOS PROPERTIES
        ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/host/hal/native"
        ARCHIVE_OUTPUT_DIRECTORY_DEBUG "${CMAKE_CURRENT_SOURCE_DIR}/host/hal/native"
        ARCHIVE_OUTPUT_DIRECTORY_RELEASE "${CMAKE_CURRENT_SOURCE_DIR}/host/hal/native")

    # RDP STARTTLS (TLS 1.2/1.3) transport archive bundled with static OpenSSL 3
    # so remote-desktop-rdp-server links self-contained without dylib search issues.
    find_path(JOYEER_OPENSSL_INCLUDE_DIR openssl/ssl.h
        HINTS /opt/homebrew/opt/openssl@3/include /usr/local/opt/openssl@3/include)
    find_library(JOYEER_OPENSSL_SSL_ARCHIVE NAMES libssl.a
        HINTS /opt/homebrew/opt/openssl@3/lib /usr/local/opt/openssl@3/lib)
    find_library(JOYEER_OPENSSL_CRYPTO_ARCHIVE NAMES libcrypto.a
        HINTS /opt/homebrew/opt/openssl@3/lib /usr/local/opt/openssl@3/lib)
    if(JOYEER_OPENSSL_INCLUDE_DIR AND JOYEER_OPENSSL_SSL_ARCHIVE AND JOYEER_OPENSSL_CRYPTO_ARCHIVE)
        add_library(JoyeerRemoteDesktopTlsObj OBJECT
            rdp/tls/native/rd_tls_macos.c)
        target_compile_options(JoyeerRemoteDesktopTlsObj PRIVATE -Wall -Wextra)
        target_include_directories(JoyeerRemoteDesktopTlsObj PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/rdp/tls/native"
            "${JOYEER_OPENSSL_INCLUDE_DIR}")
        set(JOYEER_RDP_TLS_ARCHIVE
            "${CMAKE_CURRENT_SOURCE_DIR}/rdp/tls/native/libJoyeerRemoteDesktopTls.a")
        add_custom_command(
            OUTPUT "${JOYEER_RDP_TLS_ARCHIVE}"
            COMMAND /usr/bin/libtool -static -o "${JOYEER_RDP_TLS_ARCHIVE}"
                $<TARGET_OBJECTS:JoyeerRemoteDesktopTlsObj>
                "${JOYEER_OPENSSL_SSL_ARCHIVE}"
                "${JOYEER_OPENSSL_CRYPTO_ARCHIVE}"
            DEPENDS JoyeerRemoteDesktopTlsObj $<TARGET_OBJECTS:JoyeerRemoteDesktopTlsObj>
            COMMENT "Bundling self-contained libJoyeerRemoteDesktopTls.a with OpenSSL 3")
        add_custom_target(JoyeerRemoteDesktopTls ALL DEPENDS "${JOYEER_RDP_TLS_ARCHIVE}")
    else()
        message(WARNING "OpenSSL 3 static archives not found; skipping JoyeerRemoteDesktopTls.")
    endif()
elseif(WIN32)
    enable_language(CXX)
    add_library(JoyeerRemoteDesktopClientWin32 STATIC
        client/hal/native/rd_client_win32.cpp)
    target_compile_definitions(JoyeerRemoteDesktopClientWin32 PRIVATE
        WIN32_LEAN_AND_MEAN
        NOMINMAX
        UNICODE
        _UNICODE)
    target_include_directories(JoyeerRemoteDesktopClientWin32 PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/client/hal/native")
    set_target_properties(JoyeerRemoteDesktopClientWin32 PROPERTIES
        CXX_STANDARD 20
        CXX_STANDARD_REQUIRED ON
        MSVC_RUNTIME_LIBRARY MultiThreaded
        ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/client/hal/native"
        ARCHIVE_OUTPUT_DIRECTORY_DEBUG "${CMAKE_CURRENT_SOURCE_DIR}/client/hal/native"
        ARCHIVE_OUTPUT_DIRECTORY_RELEASE "${CMAKE_CURRENT_SOURCE_DIR}/client/hal/native")
else()
    message(STATUS "Remote desktop native HALs target macOS (host) and Windows (client).")
endif()
