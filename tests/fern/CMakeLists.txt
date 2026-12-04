# Tool acceptance is independent of GoogleTest and JOYEER_BUILD_UNITTESTS.
set(fern_fixture_dir "${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
set(fern_test_bin "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/bin")
set(fern_spy "${fern_test_bin}/compiler-spy${CMAKE_EXECUTABLE_SUFFIX}")
set(fern_no_output "${fern_test_bin}/compiler-no-output${CMAKE_EXECUTABLE_SUFFIX}")
set(fern_forwarder "${fern_test_bin}/forwarding-driver${CMAKE_EXECUTABLE_SUFFIX}")
set(fern_logic "${fern_test_bin}/logic${CMAKE_EXECUTABLE_SUFFIX}")
set(fern_input_writer "${fern_test_bin}/cmake-input-writer${CMAKE_EXECUTABLE_SUFFIX}")

add_executable(FernHostFixture "${fern_fixture_dir}/host-fixture.c")
set_target_properties(FernHostFixture PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${fern_test_bin}")
if(WIN32)
    target_link_libraries(FernHostFixture PRIVATE advapi32)
endif()

foreach(fixture IN ITEMS compiler-spy compiler-no-output forwarding-driver)
    add_custom_command(
        OUTPUT "${fern_test_bin}/${fixture}${CMAKE_EXECUTABLE_SUFFIX}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${fern_test_bin}"
        COMMAND "$<TARGET_FILE:joyeer>" -O0 -g0
            -o "${fern_test_bin}/${fixture}${CMAKE_EXECUTABLE_SUFFIX}"
            -- "${fern_fixture_dir}/${fixture}.joyeer"
        DEPENDS joyeer JoyeerBackend JoyeerRuntime "${JOYEER_STDLIB_STAMP}"
            "${fern_fixture_dir}/${fixture}.joyeer"
        VERBATIM)
endforeach()

set(fern_input_writer_sources
    "${JOYEER_SOURCE_DIR}/tools/fern/common.joyeer"
    "${fern_fixture_dir}/cmake-input-writer.joyeer")
add_custom_command(
    OUTPUT "${fern_input_writer}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${fern_test_bin}"
    COMMAND "$<TARGET_FILE:joyeer>" --module-name fern.app -O0 -g0
        -o "${fern_input_writer}" -- ${fern_input_writer_sources}
    DEPENDS joyeer JoyeerBackend JoyeerRuntime "${JOYEER_STDLIB_STAMP}" ${fern_input_writer_sources}
    VERBATIM)

set(fern_logic_sources ${JOYEER_FERN_SOURCES})
list(REMOVE_ITEM fern_logic_sources "${JOYEER_SOURCE_DIR}/tools/fern/main.joyeer")
list(APPEND fern_logic_sources "${fern_fixture_dir}/logic.joyeer")
add_custom_command(
    OUTPUT "${fern_logic}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${fern_test_bin}"
    COMMAND "$<TARGET_FILE:joyeer>" --module-name fern.app -O0 -g0
        -o "${fern_logic}" -- ${fern_logic_sources}
    DEPENDS joyeer JoyeerBackend JoyeerRuntime "${JOYEER_STDLIB_STAMP}" ${fern_logic_sources}
    VERBATIM)
add_custom_target(FernAcceptanceTools ALL
    DEPENDS "${fern_spy}" "${fern_no_output}" "${fern_forwarder}" "${fern_logic}"
        "${fern_input_writer}"
    SOURCES "${fern_fixture_dir}/compiler-spy.joyeer"
        "${fern_fixture_dir}/compiler-no-output.joyeer"
        "${fern_fixture_dir}/forwarding-driver.joyeer" ${fern_logic_sources}
        ${fern_input_writer_sources})
add_dependencies(FernAcceptanceTools fern)
add_dependencies(FernAcceptanceTools FernHostFixture)
add_dependencies(FernAcceptanceTools CInteropNamedLibrary)

if(Python3_Interpreter_FOUND)
    set(publication_fixture "${fern_test_bin}/file-publication${CMAKE_EXECUTABLE_SUFFIX}")
    add_custom_command(
        OUTPUT "${publication_fixture}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${fern_test_bin}"
        COMMAND "$<TARGET_FILE:joyeer>" -O2 -g0 -o "${publication_fixture}"
            -- "${fern_fixture_dir}/file-publication.joyeer"
        DEPENDS joyeer JoyeerBackend JoyeerRuntime "${JOYEER_STDLIB_STAMP}"
            "${fern_fixture_dir}/file-publication.joyeer"
        VERBATIM)
    add_custom_target(FernPublicationFixture ALL DEPENDS "${publication_fixture}")
    add_dependencies(FernAcceptanceTools FernPublicationFixture)
    add_test(NAME System.ConcurrentFilePublication
        COMMAND "${Python3_EXECUTABLE}" "${JOYEER_TESTS_DIR}/scripts/verify_file_publication.py"
            "${publication_fixture}")
    set_tests_properties(System.ConcurrentFilePublication PROPERTIES LABELS "system;native" TIMEOUT 30)
endif()

function(fern_add_acceptance name script labels timeout)
    add_test(NAME "Fern.${name}"
        COMMAND "${CMAKE_COMMAND}"
            "-DFERN_EXECUTABLE=${JOYEER_FERN_EXECUTABLE}"
            "-DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>"
            "-DCOMPILER_SPY=${fern_spy}"
            "-DCOMPILER_NO_OUTPUT=${fern_no_output}"
            "-DFORWARDING_DRIVER=${fern_forwarder}"
            "-DLOGIC_EXECUTABLE=${fern_logic}"
            "-DINPUT_WRITER=${fern_input_writer}"
            "-DHOST_FIXTURE=$<TARGET_FILE:FernHostFixture>"
            "-DSELF_BUILD_PROJECT=${JOYEER_FERN_PROJECT_DIRECTORY}"
            "-DBUILD_DIRECTORY=${CMAKE_BINARY_DIR}"
            "-DTEST_CONFIGURATION=$<CONFIG>"
            "-DDSYMUTIL_EXECUTABLE=${JOYEER_DSYMUTIL_EXECUTABLE}"
            "-DCOMPILER_FILE_NAME=$<TARGET_FILE_NAME:joyeer>"
            "-DRUNTIME_ROOT_FILE_NAMES=$<TARGET_FILE_NAME:joyeer>;$<TARGET_FILE_NAME:JoyeerBackend>"
            "-DRUNTIME_ARCHIVE_NAME=$<TARGET_FILE_NAME:JoyeerRuntime>"
            "-DJOYEER_BUILD_COMPRESSION=${JOYEER_BUILD_COMPRESSION}"
            "-DJOYEER_BUILD_MOSS=${JOYEER_BUILD_MOSS}"
            "-DJOYEER_BUILD_UI=${JOYEER_BUILD_UI}"
            "-DJOYEER_SOURCE_DIR=${JOYEER_SOURCE_DIR}"
            "-DNAMED_NATIVE_PROVIDER=$<TARGET_FILE:CInteropNamedLibrary>"
            "-DNAMED_NATIVE_FIXTURE=${JOYEER_SOURCE_DIR}/tests/c-interop/named-library.joyeer"
            "-DLICENSE_SOURCE=${JOYEER_SOURCE_DIR}/LICENSE"
            "-DFIXTURE_DIR=${fern_fixture_dir}"
            "-DTEST_ROOT=${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/runs/${name}"
            "-DEXECUTABLE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/${script}")
    set_tests_properties("Fern.${name}" PROPERTIES
        LABELS "fern;native;acceptance;${labels}"
        TIMEOUT "${timeout}")
endfunction()

fern_add_acceptance(Cli verifyCli.cmake "cli" 90)
fern_add_acceptance(CompilerDiscovery verifyCompilerDiscovery.cmake "cli;filesystem;compiler" 120)
fern_add_acceptance(Init verifyInit.cmake "cli;filesystem" 120)
fern_add_acceptance(Manifest verifyManifest.cmake "manifest" 180)
fern_add_acceptance(ManifestLimits verifyManifestLimits.cmake "manifest;logic;limits" 240)
fern_add_acceptance(Plans verifyPlans.cmake "planner" 180)
fern_add_acceptance(Workspace verifyWorkspace.cmake "workspace;manifest;planner" 240)
fern_add_acceptance(LocalDependencies verifyLocalDependencies.cmake "workspace;manifest;filesystem" 240)
fern_add_acceptance(Workflow verifyFern.cmake "compiler;filesystem;process" 300)
fern_add_acceptance(TestRunner verifyTestRunner.cmake "compiler;process" 300)
fern_add_acceptance(Unicode verifyUnicode.cmake "compiler;process;unicode" 180)
fern_add_acceptance(Logic verifyLogic.cmake "cli;manifest;logic" 60)
fern_add_acceptance(Concurrent verifyConcurrent.cmake "compiler;filesystem;process" 180)
if(WIN32 AND Python3_Interpreter_FOUND)
    add_test(NAME Fern.Clean
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/verifyCleanWindows.py"
            "${JOYEER_FERN_EXECUTABLE}" "$<TARGET_FILE:joyeer>" "$<TARGET_FILE:FernHostFixture>")
    set_tests_properties(Fern.Clean PROPERTIES LABELS "fern;native;acceptance;filesystem;process" TIMEOUT 120)
endif()
if(APPLE OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
    fern_add_acceptance(Clean verifyClean.cmake "filesystem;process" 120)
    if(Python3_Interpreter_FOUND)
        set(package_registry_option)
        if(JOYEER_BUILD_COMPRESSION)
            set(package_registry_option --registry)
        endif()
        add_test(NAME Fern.LockedPackages
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/verifyLockedPackages.py"
                "${JOYEER_FERN_EXECUTABLE}" "$<TARGET_FILE:joyeer>" ${package_registry_option})
        set_tests_properties(Fern.LockedPackages PROPERTIES LABELS "fern;native;acceptance;packages" TIMEOUT 120)
        set(cache_debug_option)
        if(APPLE)
            if(JOYEER_DSYMUTIL_EXECUTABLE)
                set(cache_debug_option --debug-bundle)
            else()
                set(cache_debug_option --debug-without-bundle)
            endif()
        endif()
        add_test(NAME Fern.BuildCache
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/verifyBuildCache.py"
                "${JOYEER_FERN_EXECUTABLE}" "$<TARGET_FILE:joyeer>" ${cache_debug_option})
        set_tests_properties(Fern.BuildCache PROPERTIES LABELS "fern;native;acceptance;cache" TIMEOUT 300)
        find_program(JOYEER_PACKAGE_TEST_OPENSSL openssl)
        if(JOYEER_PACKAGE_TEST_OPENSSL AND EXISTS "/usr/bin/git" AND EXISTS "/usr/bin/curl")
            add_test(NAME Fern.PackageTransportHttps
                COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/verifyPackageTransport.py"
                    "$<TARGET_FILE:FernPackageTransport>" /usr/bin/git "${JOYEER_PACKAGE_TEST_OPENSSL}"
                    --fern "${JOYEER_FERN_EXECUTABLE}" --compiler "$<TARGET_FILE:joyeer>" ${package_registry_option})
            set_tests_properties(Fern.PackageTransportHttps PROPERTIES LABELS "fern;native;acceptance;packages" TIMEOUT 120)
        endif()
    endif()
endif()
if(WIN32 AND Python3_Interpreter_FOUND)
    set(package_registry_option)
    if(JOYEER_BUILD_COMPRESSION)
        set(package_registry_option --registry)
    endif()
    set(transport_driver "${fern_test_bin}/package-transport-driver.exe")
    add_custom_command(
        OUTPUT "${transport_driver}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${fern_test_bin}"
        COMMAND "$<TARGET_FILE:joyeer>" -O0 -g0 -o "${transport_driver}"
            -- "${fern_fixture_dir}/package-transport-driver.joyeer"
        DEPENDS joyeer JoyeerBackend JoyeerRuntime "${JOYEER_STDLIB_STAMP}"
            "${fern_fixture_dir}/package-transport-driver.joyeer"
        VERBATIM)
    add_custom_target(FernTransportFixture DEPENDS "${transport_driver}")
    add_dependencies(FernAcceptanceTools FernTransportFixture)
    add_test(NAME Fern.LockedPackages
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/verifyLockedPackages.py"
            "${JOYEER_FERN_EXECUTABLE}" "$<TARGET_FILE:joyeer>"
            --transport-driver "${transport_driver}" ${package_registry_option})
    set_tests_properties(Fern.LockedPackages PROPERTIES LABELS "fern;native;acceptance;packages" TIMEOUT 120)
    find_program(JOYEER_FERN_READOBJ NAMES llvm-readobj HINTS "${JOYEER_LLVM_ROOT}/bin")
    find_program(JOYEER_FERN_PDBUTIL NAMES llvm-pdbutil HINTS "${JOYEER_LLVM_ROOT}/bin")
    set(cache_debug_tools)
    if(JOYEER_FERN_READOBJ AND JOYEER_FERN_PDBUTIL)
        list(APPEND cache_debug_tools --readobj "${JOYEER_FERN_READOBJ}" --pdbutil "${JOYEER_FERN_PDBUTIL}")
    endif()
    add_test(NAME Fern.BuildCache
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/verifyBuildCache.py"
            "${JOYEER_FERN_EXECUTABLE}" "$<TARGET_FILE:joyeer>" --debug-pdb ${cache_debug_tools})
    set_tests_properties(Fern.BuildCache PROPERTIES LABELS "fern;native;acceptance;cache" TIMEOUT 300)
    find_package(Git QUIET)
    find_program(JOYEER_PACKAGE_TEST_OPENSSL openssl)
    if(Git_FOUND AND JOYEER_PACKAGE_TEST_OPENSSL)
        add_test(NAME Fern.PackageTransportHttps
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/verifyPackageTransport.py"
                "$<TARGET_FILE:FernPackageTransport>" "${GIT_EXECUTABLE}" "${JOYEER_PACKAGE_TEST_OPENSSL}"
                --fern "${JOYEER_FERN_EXECUTABLE}" --compiler "$<TARGET_FILE:joyeer>" ${package_registry_option})
        set_tests_properties(Fern.PackageTransportHttps PROPERTIES LABELS "fern;native;acceptance;packages" TIMEOUT 120)
    endif()
endif()
fern_add_acceptance(HostFailures verifyHostFailures.cmake "compiler;filesystem;process" 240)
fern_add_acceptance(SelfBuild verifySelfBuild.cmake "compiler;self-build" 300)
fern_add_acceptance(Installed verifyInstalled.cmake "compiler;packaging" 300)
fern_add_acceptance(Bootstrap verifyBootstrap.cmake "bootstrap;debug-info" 180)
set_tests_properties(Fern.Bootstrap PROPERTIES RUN_SERIAL TRUE)