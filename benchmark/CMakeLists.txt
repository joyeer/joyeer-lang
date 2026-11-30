# Measurement tools, not tests: nothing here is registered with CTest, because
# timings are not pass/fail. See README.md for how to run and compare them.

if(JOYEER_BUILD_UNITTESTS)
    # Micro-benchmarks for the exported runtime ABI. Run in a Release build with
    #   cmake --build <dir> --target runtime-benchmark
    add_executable(RuntimeBenchmarks runtime/runtime_benchmark.cpp)
    target_include_directories(RuntimeBenchmarks PRIVATE ${JOYEER_RUNTIME_INCLUDE_DIR})
    target_link_libraries(RuntimeBenchmarks PRIVATE JoyeerRuntime)
    add_custom_target(runtime-benchmark
        COMMAND RuntimeBenchmarks
        DEPENDS RuntimeBenchmarks
        COMMENT "Running the runtime micro-benchmarks"
        VERBATIM)

    # Builds a program against a library array supplied as a source file
    # (plan 0011 phase 3, decision 0026). Build it explicitly:
    #   cmake --build <dir> --target array-addressor-probe
    add_executable(array-addressor-probe EXCLUDE_FROM_ALL
        workloads/array_addressor_probe.cpp
    )
    target_link_libraries(array-addressor-probe PRIVATE JoyeerCompilerCore)
    target_compile_definitions(array-addressor-probe PRIVATE
        JOYEER_PROBE_RUNTIME_LIBRARY="$<TARGET_FILE:JoyeerRuntime>"
        JOYEER_ROLES_SOURCE="${JOYEER_SOURCE_DIR}/lib/Runtime/roles.joyeer"
    )
    add_dependencies(array-addressor-probe JoyeerRuntime)
endif()

# Measures an indirect call from Joyeer against a C loop. It links the
# optimized Joyeer objects that tests/c-interop builds. Run
#   cmake --build <dir> --target cinterop-indirect-benchmark
# in a Release tree.
if(TARGET CInteropJoyeerOptimized)
    add_executable(CInteropIndirectBenchmark c-interop/indirect-benchmark.c)
    target_link_libraries(CInteropIndirectBenchmark PRIVATE CInteropJoyeerOptimized JoyeerRuntime)
    set_target_properties(CInteropIndirectBenchmark PROPERTIES
        C_STANDARD 11 C_STANDARD_REQUIRED ON MSVC_RUNTIME_LIBRARY MultiThreaded)
    add_custom_target(cinterop-indirect-benchmark
        COMMAND CInteropIndirectBenchmark
        DEPENDS CInteropIndirectBenchmark
        VERBATIM)
endif()
