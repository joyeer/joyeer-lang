# Pass/fail unit tests for the Benchmark standard module and benchmark/driver.py.
# These are tests, NOT timed benchmarks.

add_test(NAME BenchmarkModule.UnitTests
    COMMAND "${CMAKE_COMMAND}"
        "-DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>"
        "-DINPUT_FILE=${CMAKE_CURRENT_SOURCE_DIR}/benchmark_module_test.joyeer"
        "-DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/benchmark-module-test${CMAKE_EXECUTABLE_SUFFIX}"
        "-DCOMPILER_ARGS=-O0;-g0"
        "-DEXPECTED_OUTPUT=Benchmark module tests passed\n"
        -P "${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeExecutable.cmake")
set_tests_properties(BenchmarkModule.UnitTests PROPERTIES
    LABELS "benchmark;stdlib;e2e" TIMEOUT 60)

add_test(NAME BenchmarkModule.ListCases
    COMMAND "${CMAKE_COMMAND}"
        "-DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>"
        "-DINPUT_FILE=${CMAKE_CURRENT_SOURCE_DIR}/benchmark_cli_fixture.joyeer"
        "-DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/benchmark-cli-list${CMAKE_EXECUTABLE_SUFFIX}"
        "-DCOMPILER_ARGS=-O0;-g0"
        "-DPROGRAM_ARGUMENT_1=--list"
        "-DEXPECTED_OUTPUT=sum_100\nbad_checksum\n"
        -P "${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeExecutable.cmake")
set_tests_properties(BenchmarkModule.ListCases PROPERTIES
    LABELS "benchmark;stdlib;e2e" TIMEOUT 60)

add_test(NAME BenchmarkModule.InvalidFlag
    COMMAND "${CMAKE_COMMAND}"
        "-DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>"
        "-DINPUT_FILE=${CMAKE_CURRENT_SOURCE_DIR}/benchmark_cli_fixture.joyeer"
        "-DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/benchmark-cli-invalid${CMAKE_EXECUTABLE_SUFFIX}"
        "-DCOMPILER_ARGS=-O0;-g0"
        "-DPROGRAM_ARGUMENT_1=--does-not-exist"
        "-DEXPECTED_EXIT_CODE=2"
        "-DEXPECTED_ERROR_PATTERN=unknown flag: --does-not-exist"
        "-DEXPECTED_OUTPUT="
        -P "${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeExecutable.cmake")
set_tests_properties(BenchmarkModule.InvalidFlag PROPERTIES
    LABELS "benchmark;stdlib;e2e" TIMEOUT 60)

add_test(NAME BenchmarkModule.ChecksumMismatch
    COMMAND "${CMAKE_COMMAND}"
        "-DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>"
        "-DINPUT_FILE=${CMAKE_CURRENT_SOURCE_DIR}/benchmark_cli_fixture.joyeer"
        "-DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/benchmark-cli-mismatch${CMAKE_EXECUTABLE_SUFFIX}"
        "-DCOMPILER_ARGS=-O0;-g0"
        "-DPROGRAM_ARGUMENT_1=--filter"
        "-DPROGRAM_ARGUMENT_2=bad_checksum"
        "-DEXPECTED_EXIT_CODE=1"
        "-DEXPECTED_ERROR_PATTERN=checksum mismatch"
        "-DEXPECTED_OUTPUT="
        -P "${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeExecutable.cmake")
set_tests_properties(BenchmarkModule.ChecksumMismatch PROPERTIES
    LABELS "benchmark;stdlib;e2e" TIMEOUT 60)

if(Python3_Interpreter_FOUND)
    add_test(NAME BenchmarkDriverTests
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/test_driver.py")
    set_tests_properties(BenchmarkDriverTests PROPERTIES
        LABELS "benchmark;tooling" TIMEOUT 30)
endif()
