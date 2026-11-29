configure_file(platform.joyeer.in platform.joyeer @ONLY)
set(JOYEER_FERN_PROJECT_EXTRA_DEPENDENCIES "")
if(JOYEER_BUILD_COMPRESSION)
    set(JOYEER_FERN_REGISTRY_SOURCE registry_zip.joyeer)
    set(JOYEER_FERN_PROJECT_EXTRA_DEPENDENCIES ", 'Compression'")
else()
    set(JOYEER_FERN_REGISTRY_SOURCE registry_unsupported.joyeer)
endif()

# This is the complete bootstrap compilation set, shared with the logic test.
# Do not discover sources: adding a file requires changing this explicit list.
set(JOYEER_FERN_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/common.joyeer"
    "${CMAKE_CURRENT_SOURCE_DIR}/cli.joyeer"
    "${CMAKE_CURRENT_SOURCE_DIR}/manifest.joyeer"
    "${CMAKE_CURRENT_SOURCE_DIR}/remote_format.joyeer"
    "${CMAKE_CURRENT_SOURCE_DIR}/remote_cache.joyeer"
    "${CMAKE_CURRENT_SOURCE_DIR}/remote_transport.joyeer"
    "${CMAKE_CURRENT_SOURCE_DIR}/${JOYEER_FERN_REGISTRY_SOURCE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/project.joyeer"
    "${CMAKE_CURRENT_SOURCE_DIR}/planner.joyeer"
    "${CMAKE_CURRENT_SOURCE_DIR}/build_cache.joyeer"
    "${CMAKE_CURRENT_SOURCE_DIR}/build_cache_artifacts.joyeer"
    "${CMAKE_CURRENT_SOURCE_DIR}/executor.joyeer"
    "${CMAKE_CURRENT_SOURCE_DIR}/output.joyeer"
    "${CMAKE_CURRENT_SOURCE_DIR}/main.joyeer"
    "${CMAKE_CURRENT_BINARY_DIR}/platform.joyeer")

set(JOYEER_FERN_PROJECT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/project")
set(JOYEER_FERN_PROJECT_SOURCES "")
foreach(source IN LISTS JOYEER_FERN_SOURCES)
    get_filename_component(name "${source}" NAME)
    configure_file("${source}" "${JOYEER_FERN_PROJECT_DIRECTORY}/${name}" COPYONLY)
    string(APPEND JOYEER_FERN_PROJECT_SOURCES "    '${name}',\n")
endforeach()
configure_file(project.toml.in "${JOYEER_FERN_PROJECT_DIRECTORY}/project.toml" @ONLY)

if(CMAKE_CONFIGURATION_TYPES)
    set(JOYEER_FERN_EXECUTABLE
        "${CMAKE_BINARY_DIR}/$<CONFIG>/bin/fern${CMAKE_EXECUTABLE_SUFFIX}")
else()
    set(JOYEER_FERN_EXECUTABLE
        "${JOYEER_BIN_OUTPUT_INTDIR}/fern${CMAKE_EXECUTABLE_SUFFIX}")
endif()

# Debug sidecars are optional only when the host cannot produce them. In
# particular, missing dsymutil must not disable ordinary macOS native output.
set(fern_debug_flag -gfull)
if(APPLE AND (NOT JOYEER_DSYMUTIL_EXECUTABLE OR
        NOT EXISTS "${JOYEER_DSYMUTIL_EXECUTABLE}" OR
        IS_DIRECTORY "${JOYEER_DSYMUTIL_EXECUTABLE}"))
    set(fern_debug_flag -g0)
endif()

# CMake 3.20 supports configuration expressions in BYPRODUCTS. Ninja must
# know the Debug sidecar belongs to this edge so deleting it bootstraps again,
# without claiming nonexistent Release sidecars or sharing multi-config paths.
set(fern_bootstrap_byproducts)
if(WIN32)
    get_filename_component(fern_output_directory "${JOYEER_FERN_EXECUTABLE}" DIRECTORY)
    set(fern_pdb "${fern_output_directory}/fern.pdb")
    list(APPEND fern_bootstrap_byproducts "$<$<CONFIG:Debug>:${fern_pdb}>")
elseif(APPLE AND fern_debug_flag STREQUAL "-gfull")
    list(APPEND fern_bootstrap_byproducts
        "$<$<CONFIG:Debug>:${JOYEER_FERN_EXECUTABLE}.dSYM>")
endif()

add_custom_command(
    OUTPUT "${JOYEER_FERN_EXECUTABLE}"
    BYPRODUCTS ${fern_bootstrap_byproducts}
    COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:joyeer>"
    COMMAND "$<TARGET_FILE:joyeer>"
        --module-name fern.app
        "$<IF:$<CONFIG:Debug>,-O0,-O2>"
        "$<IF:$<CONFIG:Debug>,${fern_debug_flag},-g0>"
        -o "${JOYEER_FERN_EXECUTABLE}" -- ${JOYEER_FERN_SOURCES}
    DEPENDS JoyeerToolchain JoyeerStandardLibrary joyeer JoyeerBackend JoyeerRuntime
        "${JOYEER_STDLIB_STAMP}"
        ${JOYEER_FERN_SOURCES}
    COMMENT "Bootstrapping fern with the build-tree Joyeer compiler"
    VERBATIM)
add_custom_target(fern ALL
    DEPENDS "${JOYEER_FERN_EXECUTABLE}" ${JOYEER_FERN_SOURCES}
    SOURCES ${JOYEER_FERN_SOURCES} platform.joyeer.in project.toml.in)
add_dependencies(fern JoyeerToolchain JoyeerStandardLibrary)

install(PROGRAMS "${JOYEER_FERN_EXECUTABLE}"
    DESTINATION . COMPONENT PRODUCT)
add_executable(FernPackageTransport package_transport.cpp)
if(WIN32)
    target_sources(FernPackageTransport PRIVATE package_transport_windows.cpp)
    set_property(TARGET FernPackageTransport PROPERTY MSVC_RUNTIME_LIBRARY MultiThreaded)
endif()
set_target_properties(FernPackageTransport PROPERTIES
    OUTPUT_NAME fern-package-transport
    CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
add_dependencies(fern FernPackageTransport)
install(TARGETS FernPackageTransport RUNTIME DESTINATION . COMPONENT PRODUCT)
if(WIN32)
    install(FILES "${fern_pdb}" DESTINATION .
        CONFIGURATIONS Debug COMPONENT PRODUCT)
endif()

set(JOYEER_FERN_SOURCES "${JOYEER_FERN_SOURCES}" PARENT_SCOPE)
set(JOYEER_FERN_EXECUTABLE "${JOYEER_FERN_EXECUTABLE}" PARENT_SCOPE)
set(JOYEER_FERN_PROJECT_DIRECTORY "${JOYEER_FERN_PROJECT_DIRECTORY}" PARENT_SCOPE)