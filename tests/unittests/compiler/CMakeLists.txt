add_executable(CompilerLexerTests
        lexer_test.cpp
)

add_executable(CompilerDiagnosticTests
        diagnostic_test.cpp
)

target_link_libraries(CompilerDiagnosticTests
        GTest::gtest_main
        JoyeerCompilerCore
)

joyeer_discover_tests(CompilerDiagnosticTests
        PROPERTIES LABELS diagnostics
)

target_link_libraries(CompilerLexerTests
        GTest::gtest_main
        JoyeerCompilerCore
)

joyeer_discover_tests(CompilerLexerTests
        PROPERTIES LABELS lexer
)

add_executable(CompilerParserTests
        parser_test.cpp
)

target_link_libraries(CompilerParserTests
        GTest::gtest_main
        JoyeerCompilerCore
)

target_compile_definitions(CompilerParserTests PRIVATE
        JOYEER_TESTS_DIR="${JOYEER_TESTS_DIR}"
)

joyeer_discover_tests(CompilerParserTests
        PROPERTIES LABELS parser TIMEOUT 30
)

add_executable(CompilerNameResolutionTests
        nameresolution_test.cpp
        module_test.cpp
)

target_link_libraries(CompilerNameResolutionTests
        GTest::gtest_main
        JoyeerCompilerCore
)

target_compile_definitions(CompilerNameResolutionTests PRIVATE
        JOYEER_TESTS_DIR="${JOYEER_TESTS_DIR}"
)

joyeer_discover_tests(CompilerNameResolutionTests
        PROPERTIES LABELS name-resolution
)

add_executable(CompilerModuleServiceTests moduleservice.cpp)
target_link_libraries(CompilerModuleServiceTests PRIVATE
        GTest::gtest_main
        JoyeerCompilerCore
)
target_compile_definitions(CompilerModuleServiceTests PRIVATE
        JOYEER_LIBRARY_SOURCES="${JOYEER_SOURCE_DIR}/lib"
)
joyeer_discover_tests(CompilerModuleServiceTests
        PROPERTIES LABELS modules
)

add_executable(CompilerModuleArgumentsTests modulearguments_test.cpp)
target_link_libraries(CompilerModuleArgumentsTests PRIVATE
        GTest::gtest_main
        JoyeerCompilerCore
)
joyeer_discover_tests(CompilerModuleArgumentsTests
        PROPERTIES LABELS modules
)

add_executable(CompilerTypeCheckingTests
        typechecking_test.cpp
)

target_link_libraries(CompilerTypeCheckingTests
        GTest::gtest_main
        JoyeerCompilerCore
)

target_compile_definitions(CompilerTypeCheckingTests PRIVATE
        JOYEER_TESTS_DIR="${JOYEER_TESTS_DIR}"
)

joyeer_discover_tests(CompilerTypeCheckingTests
        PROPERTIES LABELS type-checking
)

add_executable(CompilerCInteropTests cinterop_test.cpp)
target_link_libraries(CompilerCInteropTests PRIVATE GTest::gtest_main JoyeerCompilerCore)
joyeer_discover_tests(CompilerCInteropTests
        PROPERTIES LABELS c-interop
)

add_executable(CompilerCollectionRoleTests collection_roles_test.cpp)
target_link_libraries(CompilerCollectionRoleTests PRIVATE GTest::gtest_main JoyeerCompilerCore)
joyeer_discover_tests(CompilerCollectionRoleTests
        PROPERTIES LABELS collection-roles
)

add_executable(CompilerDictRoleTests dict_roles_test.cpp)
target_link_libraries(CompilerDictRoleTests PRIVATE GTest::gtest_main JoyeerCompilerCore)
joyeer_discover_tests(CompilerDictRoleTests
        PROPERTIES LABELS collection-roles
)

add_executable(CompilerArrayCharacterizationTests array_characterization_test.cpp)
target_link_libraries(CompilerArrayCharacterizationTests PRIVATE GTest::gtest_main JoyeerCompilerCore)
joyeer_discover_tests(CompilerArrayCharacterizationTests
        PROPERTIES LABELS array-characterization
)

add_executable(CompilerDictCharacterizationTests dict_characterization_test.cpp)
target_link_libraries(CompilerDictCharacterizationTests PRIVATE GTest::gtest_main JoyeerCompilerCore)
joyeer_discover_tests(CompilerDictCharacterizationTests
        PROPERTIES LABELS dict-characterization
)

add_executable(CompilerPlatformTests platform_test.cpp)
target_link_libraries(CompilerPlatformTests PRIVATE GTest::gtest_main JoyeerCompilerCore)
joyeer_discover_tests(CompilerPlatformTests
        PROPERTIES LABELS platform
)

add_executable(CompilerSemanticAnalysisTests
        semanticanalysis_test.cpp
)

target_link_libraries(CompilerSemanticAnalysisTests
        GTest::gtest_main
        JoyeerCompilerCore
)

joyeer_discover_tests(CompilerSemanticAnalysisTests
        PROPERTIES LABELS semantic-analysis
)

add_executable(IRModelTests
        ir_test.cpp
        opcode_test.cpp
)

target_link_libraries(IRModelTests
        GTest::gtest_main
        JoyeerCompilerCore
)

joyeer_discover_tests(IRModelTests
        PROPERTIES LABELS ir
)

add_executable(IRLoweringTests
        irlowering_test.cpp
)

target_link_libraries(IRLoweringTests
        GTest::gtest_main
        JoyeerCompilerCore
)

target_compile_definitions(IRLoweringTests PRIVATE
        JOYEER_TESTS_DIR="${JOYEER_TESTS_DIR}"
)

joyeer_discover_tests(IRLoweringTests
        PROPERTIES LABELS ir-lowering
)

add_executable(LLVMBackendTests
        llvm_test.cpp
        hostbuiltins_test.cpp
)

target_link_libraries(LLVMBackendTests
        GTest::gtest_main
        JoyeerCompilerCore
)
target_compile_definitions(LLVMBackendTests PRIVATE
        JOYEER_TEST_RUNTIME_LIBRARY="$<TARGET_FILE:JoyeerRuntime>"
)
add_dependencies(LLVMBackendTests JoyeerRuntime)

joyeer_discover_tests(LLVMBackendTests
        PROPERTIES LABELS llvm-backend
)

add_executable(BackendAbiTests
        backend_abi_test.c
)
target_link_libraries(BackendAbiTests
        JoyeerBackend
)
add_test(NAME BackendAbiTests COMMAND BackendAbiTests)
set_tests_properties(BackendAbiTests PROPERTIES
        LABELS "llvm-backend;native;abi"
)

if(JOYEER_CLANG_EXECUTABLE)
        get_filename_component(JOYEER_LLVM_BIN_DIR "${JOYEER_CLANG_EXECUTABLE}" DIRECTORY)
        find_program(JOYEER_LLVM_READOBJ_EXECUTABLE
                        NAMES
                                        llvm-readobj llvm-readobj.exe
                                        llvm-readobj-22 llvm-readobj-21 llvm-readobj-20
                                        llvm-readobj-19 llvm-readobj-18 llvm-readobj-17
                        HINTS "${JOYEER_LLVM_BIN_DIR}"
        )
        if(APPLE)
                set(JOYEER_DWARF_LINE_SECTION __debug_line)
        else()
                set(JOYEER_DWARF_LINE_SECTION .debug_line)
        endif()

    add_executable(LLVMFixtureGenerator
            llvm_fixture.cpp
    )
    find_program(JOYEER_LLVM_PDBUTIL_EXECUTABLE
            NAMES llvm-pdbutil llvm-pdbutil.exe
            HINTS "${JOYEER_LLVM_BIN_DIR}"
    )
    target_link_libraries(LLVMFixtureGenerator
            JoyeerCompilerCore
    )

    add_test(NAME LLVMBackendClangValidation
            COMMAND ${CMAKE_COMMAND}
                    -DGENERATOR=$<TARGET_FILE:LLVMFixtureGenerator>
                    -DCLANG=${JOYEER_CLANG_EXECUTABLE}
                    -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/joyeer-llvm-validation.ll
                    -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyLLVMIR.cmake
    )
    set_tests_properties(LLVMBackendClangValidation PROPERTIES
            LABELS llvm-backend
    )

    add_test(NAME LLVMBackendDebugInfoClangValidation
            COMMAND ${CMAKE_COMMAND}
                    -DGENERATOR=$<TARGET_FILE:LLVMFixtureGenerator>
                    -DGENERATOR_ARGS=--debug-dwarf
                    -DCLANG=${JOYEER_CLANG_EXECUTABLE}
                    -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/joyeer-llvm-debug-validation.ll
                    -DEXPECTED_IR_PATTERN=!llvm.dbg.cu
                    -DLLVM_READOBJ=${JOYEER_LLVM_READOBJ_EXECUTABLE}
                    -DEXPECTED_OBJECT_PATTERNS=${JOYEER_DWARF_LINE_SECTION}
                    -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyLLVMIR.cmake
    )
    set_tests_properties(LLVMBackendDebugInfoClangValidation PROPERTIES
            LABELS "llvm-backend;debug-info"
    )

    if(WIN32)
        add_test(NAME LLVMBackendCodeViewClangValidation
                COMMAND ${CMAKE_COMMAND}
                        -DGENERATOR=$<TARGET_FILE:LLVMFixtureGenerator>
                        -DGENERATOR_ARGS=--debug-codeview
                        -DCLANG=${JOYEER_CLANG_EXECUTABLE}
                        -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/joyeer-llvm-codeview-validation.ll
                        "-DEXPECTED_IR_PATTERN=!\"CodeView\""
                        -DLLVM_READOBJ=${JOYEER_LLVM_READOBJ_EXECUTABLE}
                        -DREADOBJ_CODEVIEW=ON
                        "-DEXPECTED_OBJECT_PATTERNS=.debug$S;SubSectionType: Lines;clang-validation.joyeer;LinkageName: joyeer_fn_0;LineNumberStart: 1"
                        -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyLLVMIR.cmake
        )
        set_tests_properties(LLVMBackendCodeViewClangValidation PROPERTIES
                LABELS "llvm-backend;debug-info"
        )
    endif()

    add_test(NAME LLVMBackendCompilerJsonMvpValidation
            COMMAND ${CMAKE_COMMAND}
                    -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                    -DCLANG=${JOYEER_CLANG_EXECUTABLE}
                    -DINPUT_FILE=${JOYEER_TESTS_DIR}/parser/ok/json_mvp.joyeer
                    -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/joyeer-json-mvp.ll
                    "-DUNEXPECTED_IR_PATTERNS=!llvm.dbg.cu;!DILocation"
                    -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyCompilerLLVMOutput.cmake
    )
    set_tests_properties(LLVMBackendCompilerJsonMvpValidation PROPERTIES
            LABELS "llvm-backend;ir-lowering;type-checking"
    )

    add_test(NAME LLVMBackendCompilerDwarfO0Validation
            COMMAND ${CMAKE_COMMAND}
                    -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                    -DCLANG=${JOYEER_CLANG_EXECUTABLE}
                    -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/hello.joyeer
                    -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/joyeer-debug-dwarf-o0.ll
                    "-DCOMPILER_ARGS=-O0;-gdwarf"
                    "-DEXPECTED_IR_PATTERNS=!llvm.dbg.cu;Dwarf Version;isOptimized: false;!DILocation"
                    "-DUNEXPECTED_IR_PATTERNS=CodeView;DISPFlagOptimized"
                    -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyCompilerLLVMOutput.cmake
    )
    set_tests_properties(LLVMBackendCompilerDwarfO0Validation PROPERTIES
            LABELS "llvm-backend;debug-info;optimization"
    )

    add_test(NAME LLVMBackendCompilerDwarfO2Validation
            COMMAND ${CMAKE_COMMAND}
                    -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                    -DCLANG=${JOYEER_CLANG_EXECUTABLE}
                    -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/hello.joyeer
                    -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/joyeer-debug-dwarf-o2.ll
                    "-DCOMPILER_ARGS=-O2;-gdwarf"
                    "-DEXPECTED_IR_PATTERNS=!llvm.dbg.cu;Dwarf Version;isOptimized: true;DISPFlagOptimized"
                    -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyCompilerLLVMOutput.cmake
    )
    set_tests_properties(LLVMBackendCompilerDwarfO2Validation PROPERTIES
            LABELS "llvm-backend;debug-info;optimization"
    )

    # Derived Equatable witnesses call other witnesses; every such call carries a debug location (decision 0031). The
    # container fixture adds witnesses located in the role prelude and the presence test.
    foreach(variant IN ITEMS "O0Dwarf;-O0;-gdwarf" "O2Dwarf;-O2;-gdwarf" "O0CodeView;-O0;-gfull;-gcodeview")
        list(GET variant 0 suffix)
        # CodeView is a Windows native format: the compiler rejects -gcodeview elsewhere.
        if(suffix STREQUAL "O0CodeView" AND NOT WIN32)
            continue()
        endif()
        list(SUBLIST variant 1 -1 arguments)
        list(JOIN arguments ";" compiler_arguments)
        add_test(NAME LLVMBackendContainerEqualityDebug${suffix}Validation
                COMMAND ${CMAKE_COMMAND}
                        -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                        -DCLANG=${JOYEER_CLANG_EXECUTABLE}
                        -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/equatable_containers.joyeer
                        -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/joyeer-container-equality-${suffix}.ll
                        "-DCOMPILER_ARGS=${compiler_arguments}"
                        "-DEXPECTED_IR_PATTERNS=!llvm.dbg.cu;!DILocation"
                        -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyCompilerLLVMOutput.cmake
        )
        set_tests_properties(LLVMBackendContainerEqualityDebug${suffix}Validation PROPERTIES
                LABELS "llvm-backend;debug-info;equatable"
        )
        add_test(NAME LLVMBackendDerivedEqualityDebug${suffix}Validation
                COMMAND ${CMAKE_COMMAND}
                        -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                        -DCLANG=${JOYEER_CLANG_EXECUTABLE}
                        -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/equatable_derived.joyeer
                        -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/joyeer-derived-equality-${suffix}.ll
                        "-DCOMPILER_ARGS=${compiler_arguments}"
                        "-DEXPECTED_IR_PATTERNS=!llvm.dbg.cu;!DILocation"
                        -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyCompilerLLVMOutput.cmake
        )
        set_tests_properties(LLVMBackendDerivedEqualityDebug${suffix}Validation PROPERTIES
                LABELS "llvm-backend;debug-info;equatable"
        )
    endforeach()

    add_test(NAME LLVMBackendCompilerFullDebugValidation
            COMMAND ${CMAKE_COMMAND}
                    -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                    -DCLANG=${JOYEER_CLANG_EXECUTABLE}
                    -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/full_debug.joyeer
                    -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/joyeer-full-debug.ll
                    "-DCOMPILER_ARGS=-O0;-gfull;-gdwarf"
                    "-DEXPECTED_IR_PATTERNS=emissionKind: FullDebug;llvm.dbg.declare;DILocalVariable;DILexicalBlock;DIBasicType;DICompositeType"
                    "-DUNEXPECTED_IR_PATTERNS=emissionKind: LineTablesOnly;#dbg_declare"
                    -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyCompilerLLVMOutput.cmake
    )
    set_tests_properties(LLVMBackendCompilerFullDebugValidation PROPERTIES
            LABELS "llvm-backend;debug-info"
    )

    if(WIN32)
        add_test(NAME LLVMBackendCompilerPlatformDebugValidation
                COMMAND ${CMAKE_COMMAND}
                        -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                        -DCLANG=${JOYEER_CLANG_EXECUTABLE}
                        -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/hello.joyeer
                        -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/joyeer-debug-platform.ll
                        -DCOMPILER_ARGS=-g
                        "-DEXPECTED_IR_PATTERNS=!llvm.dbg.cu;CodeView;!DILocation"
                        "-DUNEXPECTED_IR_PATTERNS=Dwarf Version"
                        -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyCompilerLLVMOutput.cmake
        )
        set_tests_properties(LLVMBackendCompilerPlatformDebugValidation PROPERTIES
                LABELS "llvm-backend;debug-info"
        )
    endif()

    add_test(NAME E2EExecutableHello
            COMMAND ${CMAKE_COMMAND}
                    -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                    -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/hello.joyeer
                    -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/joyeer-native-hello${CMAKE_EXECUTABLE_SUFFIX}
                    -DEXPECTED_OUTPUT=42\nnative\n8\n42\n
                    -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeExecutable.cmake
    )
    set_tests_properties(E2EExecutableHello PROPERTIES
            LABELS "e2e;llvm-backend;runtime"
    )

    set(module_sources
            "${JOYEER_TESTS_DIR}/modules/root/main.joyeer"
            "${JOYEER_TESTS_DIR}/modules/root/implementation files/helper.joyeer"
    )
    set(module_dependency_args
            --module-source "project.config=${JOYEER_TESTS_DIR}/modules/config/entry.joyeer"
            --module-source "project.config=${JOYEER_TESTS_DIR}/modules/config/types/record.joyeer"
    )
    foreach(level IN ITEMS 0 1 2 3)
        add_test(NAME E2EExecutableCompilationUnitsO${level}
                COMMAND ${CMAKE_COMMAND}
                        -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                        -DMODULE_NAME=project.app
                        "-DINPUT_FILES=${module_sources}"
                        "-DCOMPILER_ARGS=-O${level};${module_dependency_args}"
                        -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/joyeer-native-modules-O${level}${CMAKE_EXECUTABLE_SUFFIX}
                        -DEXPECTED_OUTPUT=42\n
                        -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeExecutable.cmake
        )
        set_tests_properties(E2EExecutableCompilationUnitsO${level} PROPERTIES
                LABELS "modules;e2e;llvm-backend"
        )
        add_test(NAME E2EExecutableUnqualifiedImportsO${level}
                COMMAND ${CMAKE_COMMAND}
                        -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                        -DMODULE_NAME=project.app
                        "-DINPUT_FILES=${JOYEER_TESTS_DIR}/modules/unqualified/main.joyeer"
                        "-DCOMPILER_ARGS=-O${level};--module-source;project.model=${JOYEER_TESTS_DIR}/modules/unqualified/model.joyeer;--module-source;project.other=${JOYEER_TESTS_DIR}/modules/unqualified/other.joyeer"
                        -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/joyeer-native-unqualified-O${level}${CMAKE_EXECUTABLE_SUFFIX}
                        -DEXPECTED_OUTPUT=42\n42\n42\n42\nowned\n
                        -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeExecutable.cmake
        )
        set_tests_properties(E2EExecutableUnqualifiedImportsO${level} PROPERTIES
                LABELS "modules;e2e;llvm-backend;ownership"
        )
    endforeach()

    if(WIN32 AND JOYEER_LLVM_READOBJ_EXECUTABLE)
        add_test(NAME E2EExecutableArchitecture
                COMMAND ${CMAKE_COMMAND}
                        -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                        -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/hello.joyeer
                        -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/joyeer-native-architecture${CMAKE_EXECUTABLE_SUFFIX}
                        -DLLVM_READOBJ=${JOYEER_LLVM_READOBJ_EXECUTABLE}
                        -DEXPECTED_MACHINE=${JOYEER_WINDOWS_MACHINE}
                        -DEXPECTED_OUTPUT=42\nnative\n8\n42\n
                        -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeExecutable.cmake
        )
        set_tests_properties(E2EExecutableArchitecture PROPERTIES
                LABELS "e2e;llvm-backend;runtime;architecture"
        )
    endif()

    add_test(NAME InstalledCompilerNativeHello
            COMMAND ${CMAKE_COMMAND}
                    -DBUILD_DIR=${CMAKE_BINARY_DIR}
                    -DSTAGING_DIR=${CMAKE_CURRENT_BINARY_DIR}/installed-compiler
                    "-DRUNTIME_ARCHIVE_NAME=$<TARGET_FILE_NAME:JoyeerRuntime>"
                    -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/hello.joyeer
                    -DEXECUTABLE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}
                    -DEXPECTED_OUTPUT=42\nnative\n8\n42\n
                    -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyInstalledCompiler.cmake
    )
    set_tests_properties(InstalledCompilerNativeHello PROPERTIES
            LABELS "e2e;llvm-backend;runtime;packaging"
    )

    add_test(NAME E2EExecutableNoDebugArtifact
            COMMAND ${CMAKE_COMMAND}
                    -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                    -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/hello.joyeer
                    -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/joyeer-native-no-debug${CMAKE_EXECUTABLE_SUFFIX}
                    "-DCOMPILER_ARGS=-O0;-g0"
                    -DEXPECT_NO_DEBUG_ARTIFACT=ON
                    -DEXPECTED_OUTPUT=42\nnative\n8\n42\n
                    -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeExecutable.cmake
    )
    set_tests_properties(E2EExecutableNoDebugArtifact PROPERTIES
            LABELS "e2e;llvm-backend;runtime;debug-info;optimization"
    )

    add_test(NAME E2EExecutableMetacharacterPath
            COMMAND ${CMAKE_COMMAND}
                    -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                    -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/hello.joyeer
                    "-DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/joyeer native $() %PATH% & safe${CMAKE_EXECUTABLE_SUFFIX}"
                    -DEXPECT_NO_DEBUG_ARTIFACT=ON
                    -DEXPECTED_OUTPUT=42\nnative\n8\n42\n
                    -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeExecutable.cmake
    )
    set_tests_properties(E2EExecutableMetacharacterPath PROPERTIES
            LABELS "e2e;llvm-backend;runtime;security"
    )

    add_test(NAME E2ELinkerPreservesOutputDirectory
            COMMAND ${CMAKE_COMMAND}
                    -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                    -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/hello.joyeer
                    -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/joyeer-protected-output
                    -DARTIFACT_KIND=OUTPUT
                    -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeArtifactDirectoryRejected.cmake
    )
    set_tests_properties(E2ELinkerPreservesOutputDirectory PROPERTIES
            LABELS "e2e;llvm-backend;security"
    )

    add_test(NAME E2ELinkerRejectsSourceOutputCollision
            COMMAND ${CMAKE_COMMAND}
                    -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                    -DSOURCE_TEMPLATE=${JOYEER_TESTS_DIR}/e2e/hello.joyeer
                    -DTEST_DIRECTORY=${CMAKE_CURRENT_BINARY_DIR}/source-output-collision
                    -DCOLLISION_KIND=OUTPUT
                    -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifySourceOutputCollisionRejected.cmake
    )
    set_tests_properties(E2ELinkerRejectsSourceOutputCollision PROPERTIES
            LABELS "e2e;llvm-backend;security"
    )

    add_test(NAME LLVMEmitterRejectsSourceOutputCollision
            COMMAND ${CMAKE_COMMAND}
                    -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                    -DSOURCE_TEMPLATE=${JOYEER_TESTS_DIR}/e2e/hello.joyeer
                    -DTEST_DIRECTORY=${CMAKE_CURRENT_BINARY_DIR}/source-llvm-collision
                    -DCOLLISION_KIND=LLVM
                    -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifySourceOutputCollisionRejected.cmake
    )
    set_tests_properties(LLVMEmitterRejectsSourceOutputCollision PROPERTIES
            LABELS "llvm-backend;security"
    )

        if(WIN32 AND JOYEER_LLVM_READOBJ_EXECUTABLE AND JOYEER_LLVM_PDBUTIL_EXECUTABLE)
        add_test(NAME E2EExecutableCompilationUnitsDebug
                COMMAND ${CMAKE_COMMAND}
                        -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                        -DMODULE_NAME=project.app
                        "-DINPUT_FILES=${module_sources}"
                        "-DCOMPILER_ARGS=-O0;-gfull;-gcodeview;${module_dependency_args}"
                        -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/joyeer-native-modules-debug${CMAKE_EXECUTABLE_SUFFIX}
                        -DEXPECT_PDB=ON
                        -DLLVM_PDBUTIL=${JOYEER_LLVM_PDBUTIL_EXECUTABLE}
                        "-DEXPECTED_PDB_PATTERNS=main.joyeer;helper.joyeer;record.joyeer;Lines"
                        -DEXPECTED_OUTPUT=42\n
                        -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeExecutable.cmake
        )
        set_tests_properties(E2EExecutableCompilationUnitsDebug PROPERTIES
                LABELS "modules;e2e;llvm-backend;debug-info"
        )

        add_test(NAME E2EExecutableCodeViewPdb
                COMMAND ${CMAKE_COMMAND}
                        -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                        -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/hello.joyeer
                        -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/joyeer-native-codeview${CMAKE_EXECUTABLE_SUFFIX}
                        "-DCOMPILER_ARGS=-O0;-gcodeview"
                        -DEXPECT_PDB=ON
                        -DLLVM_READOBJ=${JOYEER_LLVM_READOBJ_EXECUTABLE}
                        -DREADOBJ_COFF_DEBUG_DIRECTORY=ON
                        "-DEXPECTED_DEBUG_PATTERNS=Type: CodeView;PDBFileName:"
                        -DLLVM_PDBUTIL=${JOYEER_LLVM_PDBUTIL_EXECUTABLE}
                        "-DEXPECTED_PDB_PATTERNS=hello.joyeer;Lines"
                        -DEXPECTED_OUTPUT=42\nnative\n8\n42\n
                        -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeExecutable.cmake
        )
        set_tests_properties(E2EExecutableCodeViewPdb PROPERTIES
                LABELS "e2e;llvm-backend;runtime;debug-info"
        )

        add_test(NAME E2EExecutableFullDebugPdb
                COMMAND ${CMAKE_COMMAND}
                        -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                        -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/full_debug.joyeer
                        -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/joyeer-native-full-debug${CMAKE_EXECUTABLE_SUFFIX}
                        "-DCOMPILER_ARGS=-O0;-gfull;-gcodeview"
                        -DEXPECT_PDB=ON
                        -DLLVM_READOBJ=${JOYEER_LLVM_READOBJ_EXECUTABLE}
                        -DREADOBJ_COFF_DEBUG_DIRECTORY=ON
                        "-DEXPECTED_DEBUG_PATTERNS=Type: CodeView;PDBFileName:"
                        -DLLVM_PDBUTIL=${JOYEER_LLVM_PDBUTIL_EXECUTABLE}
                        "-DEXPECTED_PDB_PATTERNS=full_debug.joyeer;S_LOCAL;`plain`;`target`;`payload`;LF_STRUCTURE;`Pair`"
                        -DEXPECTED_OUTPUT=3\n7\n5\n5\n
                        -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeExecutable.cmake
        )
        set_tests_properties(E2EExecutableFullDebugPdb PROPERTIES
                LABELS "e2e;llvm-backend;runtime;debug-info"
        )

        add_test(NAME E2ELinkerPreservesPdbDirectory
                COMMAND ${CMAKE_COMMAND}
                        -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                        -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/hello.joyeer
                        -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/joyeer-protected-pdb.exe
                        -DARTIFACT_KIND=PDB
                        -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeArtifactDirectoryRejected.cmake
        )
        set_tests_properties(E2ELinkerPreservesPdbDirectory PROPERTIES
                LABELS "e2e;llvm-backend;debug-info;security"
        )

        add_test(NAME E2ELinkerRejectsSourcePdbCollision
                COMMAND ${CMAKE_COMMAND}
                        -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                        -DSOURCE_TEMPLATE=${JOYEER_TESTS_DIR}/e2e/hello.joyeer
                        -DTEST_DIRECTORY=${CMAKE_CURRENT_BINARY_DIR}/source-pdb-collision
                        -DCOLLISION_KIND=PDB
                        -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifySourceOutputCollisionRejected.cmake
        )
        set_tests_properties(E2ELinkerRejectsSourcePdbCollision PROPERTIES
                LABELS "e2e;llvm-backend;debug-info;security"
        )

        add_test(NAME E2ELinkerRejectsNoDebugSourcePdbCollision
                COMMAND ${CMAKE_COMMAND}
                        -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                        -DSOURCE_TEMPLATE=${JOYEER_TESTS_DIR}/e2e/hello.joyeer
                        -DTEST_DIRECTORY=${CMAKE_CURRENT_BINARY_DIR}/source-nodebug-pdb-collision
                        -DCOLLISION_KIND=PDB_NODEBUG
                        -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifySourceOutputCollisionRejected.cmake
        )
        set_tests_properties(E2ELinkerRejectsNoDebugSourcePdbCollision PROPERTIES
                LABELS "e2e;llvm-backend;security"
        )

        add_test(NAME E2ELinkerRemovesStalePdb
                COMMAND ${CMAKE_COMMAND}
                        -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                        -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/hello.joyeer
                        -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/joyeer-debug-transition.exe
                        -DARTIFACT_KIND=PDB
                        -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeDebugArtifactTransition.cmake
        )
        set_tests_properties(E2ELinkerRemovesStalePdb PROPERTIES
                LABELS "e2e;llvm-backend;debug-info"
        )

        add_test(NAME E2ELinkerRejectsPdbOutputCollision
                COMMAND ${CMAKE_COMMAND}
                        -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                        -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/hello.joyeer
                        -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/joyeer-output-collision.PDB
                        -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativePdbCollisionRejected.cmake
        )
        set_tests_properties(E2ELinkerRejectsPdbOutputCollision PROPERTIES
                LABELS "e2e;llvm-backend;debug-info;security"
        )

        add_test(NAME E2ELinkerRejectsTrailingSpacePdbAlias
                COMMAND ${CMAKE_COMMAND}
                        -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                        -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/hello.joyeer
                        "-DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/joyeer-output-alias.pdb "
                        -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativePdbCollisionRejected.cmake
        )
        set_tests_properties(E2ELinkerRejectsTrailingSpacePdbAlias PROPERTIES
                LABELS "e2e;llvm-backend;debug-info;security"
        )

        add_test(NAME E2ELinkerRejectsAlternateDataStreamOutput
                COMMAND ${CMAKE_COMMAND}
                        -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                        -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/hello.joyeer
                        "-DEXTRA_ARGS=-o;${CMAKE_CURRENT_BINARY_DIR}/joyeer-output.exe:stream"
                        "-DEXPECTED_PATTERN=alternate data streams"
                        -P ${JOYEER_SOURCE_DIR}/scripts/cmake/expectCompilerFailure.cmake
        )
        set_tests_properties(E2ELinkerRejectsAlternateDataStreamOutput PROPERTIES
                LABELS "e2e;llvm-backend;security"
        )
        endif()

        if(WIN32 AND JOYEER_LLVM_READOBJ_EXECUTABLE)
        add_test(NAME E2EExecutableDwarfArtifact
                COMMAND ${CMAKE_COMMAND}
                        -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                        -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/hello.joyeer
                        -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/joyeer-native-dwarf${CMAKE_EXECUTABLE_SUFFIX}
                        "-DCOMPILER_ARGS=-O2;-gdwarf"
                        -DLLVM_READOBJ=${JOYEER_LLVM_READOBJ_EXECUTABLE}
                        "-DEXPECTED_DEBUG_PATTERNS=.debug_info;.debug_line"
                        -DEXPECTED_OUTPUT=42\nnative\n8\n42\n
                        -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeExecutable.cmake
        )
        set_tests_properties(E2EExecutableDwarfArtifact PROPERTIES
                LABELS "e2e;llvm-backend;runtime;debug-info;optimization"
        )
        elseif(APPLE AND JOYEER_LLVM_READOBJ_EXECUTABLE AND JOYEER_DSYMUTIL_EXECUTABLE)
        add_test(NAME E2EExecutableDwarfArtifact
                COMMAND ${CMAKE_COMMAND}
                        -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                        -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/hello.joyeer
                        -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/joyeer-native-dwarf${CMAKE_EXECUTABLE_SUFFIX}
                        "-DCOMPILER_ARGS=-O2;-gdwarf"
                        -DEXPECT_DSYM=ON
                        -DLLVM_READOBJ=${JOYEER_LLVM_READOBJ_EXECUTABLE}
                        -DEXPECTED_DEBUG_PATTERNS=__debug_line
                        -DEXPECTED_OUTPUT=42\nnative\n8\n42\n
                        -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeExecutable.cmake
        )
        set_tests_properties(E2EExecutableDwarfArtifact PROPERTIES
                LABELS "e2e;llvm-backend;runtime;debug-info;optimization"
        )

        add_test(NAME E2ELinkerRemovesStaleDsym
                COMMAND ${CMAKE_COMMAND}
                        -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                        -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/hello.joyeer
                        -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/joyeer-debug-transition
                        -DARTIFACT_KIND=DSYM
                        -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeDebugArtifactTransition.cmake
        )
        set_tests_properties(E2ELinkerRemovesStaleDsym PROPERTIES
                LABELS "e2e;llvm-backend;debug-info"
        )
        elseif(UNIX AND NOT APPLE AND JOYEER_LLVM_READOBJ_EXECUTABLE)
        add_test(NAME E2EExecutableDwarfArtifact
                COMMAND ${CMAKE_COMMAND}
                        -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                        -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/hello.joyeer
                        -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/joyeer-native-dwarf${CMAKE_EXECUTABLE_SUFFIX}
                        "-DCOMPILER_ARGS=-O2;-gdwarf"
                        -DLLVM_READOBJ=${JOYEER_LLVM_READOBJ_EXECUTABLE}
                        -DEXPECTED_DEBUG_PATTERNS=.debug_line
                        -DEXPECTED_OUTPUT=42\nnative\n8\n42\n
                        -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeExecutable.cmake
        )
        set_tests_properties(E2EExecutableDwarfArtifact PROPERTIES
                LABELS "e2e;llvm-backend;runtime;debug-info;optimization"
        )
    endif()

    add_test(NAME E2EExecutableOwnership
            COMMAND ${CMAKE_COMMAND}
                    -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                    -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/ownership.joyeer
                    -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/joyeer-native-ownership${CMAKE_EXECUTABLE_SUFFIX}
                    -DEXPECTED_OUTPUT=left!\nleft!\nbeta\nvalue\nsame\n
                    -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeExecutable.cmake
    )
    set_tests_properties(E2EExecutableOwnership PROPERTIES
            LABELS "e2e;llvm-backend;runtime;ownership"
    )

    add_test(NAME E2EExecutableTrailingReturn
            COMMAND ${CMAKE_COMMAND}
                    -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                    -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/trailing_return.joyeer
                    -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/joyeer-native-trailing-return${CMAKE_EXECUTABLE_SUFFIX}
                    -DEXPECTED_OUTPUT=42\ntrailing\n
                    -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeExecutable.cmake
    )
    set_tests_properties(E2EExecutableTrailingReturn PROPERTIES
            LABELS "e2e;llvm-backend;runtime;semantic-analysis"
    )
endif()

# These fixtures use Joyeer's embedded linker, not the optional Clang oracle.
function(joyeer_add_entry_case name fixture expected_output expected_exit)
    add_test(NAME ${name}
            COMMAND ${CMAKE_COMMAND}
                    -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                    -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/${fixture}.joyeer
                    -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/${name}${CMAKE_EXECUTABLE_SUFFIX}
                    "-DEXPECTED_OUTPUT=${expected_output}"
                    -DEXPECTED_EXIT_CODE=${expected_exit}
                    ${ARGN}
                    -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeExecutable.cmake
    )
    set_tests_properties(${name} PROPERTIES
            LABELS "e2e;llvm-backend;runtime;entry"
            TIMEOUT 60)
endfunction()

joyeer_add_entry_case(E2EEntryNoArguments entry_arguments "0\n" 0)
joyeer_add_entry_case(E2EEntryEmptyAndWhitespace entry_arguments
        "2\n0\n\n5\n a b \n" 73
        "-DPROGRAM_ARGUMENT_1=" "-DPROGRAM_ARGUMENT_2=a b"
        -DPROGRAM_ARGUMENT_2_SURROUND_SPACES=ON)
string(ASCII 195 169 entry_accent)
joyeer_add_entry_case(E2EEntryUnicodeArgument entry_arguments
        "2\n0\n\n3\nh${entry_accent}\n" 73
        "-DPROGRAM_ARGUMENT_1=" "-DPROGRAM_ARGUMENT_2=h${entry_accent}")
joyeer_add_entry_case(E2EEntryUnoptimizedArguments entry_arguments
        "2\n0\n\n3\na b\n" 73
        "-DPROGRAM_ARGUMENT_1=" "-DPROGRAM_ARGUMENT_2=a b"
        -DCOMPILER_ARGS=-O0)
# Quotes and backslashes survive the trip through the command line (the rules of the C
# runtime and CommandLineToArgvW, which the Windows entry point implements itself).
joyeer_add_entry_case(E2EEntryQuotesAndBackslashes entry_arguments
        "2\n8\nsay \"hi\"\n7\nC:\\dir\\\n" 73
        "-DPROGRAM_ARGUMENT_1=say \"hi\"" "-DPROGRAM_ARGUMENT_2=C:\\dir\\")
joyeer_add_entry_case(E2EEntryLegacyIgnoresArguments hello
        "42\nnative\n8\n42\n" 0
        "-DPROGRAM_ARGUMENT_1=" "-DPROGRAM_ARGUMENT_2=ignored")
if(UNIX)
    joyeer_add_entry_case(E2EEntryPosixRawBytes entry_argument_bytes
            "1\n1\n255\n" 0
            -DPROGRAM_ARGUMENT_1_NON_UTF8=ON)
endif()
joyeer_add_entry_case(E2EEntryExitZero entry_exit_status "cleanup\n" 0)
joyeer_add_entry_case(E2EEntryExitOne entry_exit_status "cleanup\n" 1
        -DPROGRAM_ARGUMENT_1=one)
joyeer_add_entry_case(E2EEntryExitMaximum entry_exit_status "cleanup\n" 255
        -DPROGRAM_ARGUMENT_1=max)
joyeer_add_entry_case(E2EEntryExitNegative entry_exit_status "cleanup\n" 1
        -DPROGRAM_ARGUMENT_1=negative
        "-DEXPECTED_ERROR_PATTERN=entry returned exit code -1 outside 0")
joyeer_add_entry_case(E2EEntryExitOverflow entry_exit_status "cleanup\n" 1
        -DPROGRAM_ARGUMENT_1=overflow
        "-DEXPECTED_ERROR_PATTERN=entry returned exit code 256 outside 0")

add_test(NAME E2EEntryRejectsInvalidSignature
        COMMAND ${CMAKE_COMMAND}
                -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/err/invalid_entry_signature.joyeer
                "-DEXTRA_ARGS=-o;${CMAKE_CURRENT_BINARY_DIR}/invalid-entry${CMAKE_EXECUTABLE_SUFFIX}"
                -DEXPECTED_PATTERN=llvm.invalid-entry-point
                -P ${JOYEER_SOURCE_DIR}/scripts/cmake/expectCompilerFailure.cmake
)
set_tests_properties(E2EEntryRejectsInvalidSignature PROPERTIES
        LABELS "e2e;llvm-backend;entry;diagnostics")

add_test(NAME E2EEntryRejectsDuplicate
        COMMAND ${CMAKE_COMMAND}
                -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/err/duplicate_entry.joyeer
                "-DEXTRA_ARGS=-o;${CMAKE_CURRENT_BINARY_DIR}/duplicate-entry${CMAKE_EXECUTABLE_SUFFIX}"
                -DEXPECTED_PATTERN=name-resolution.duplicate-declaration
                -P ${JOYEER_SOURCE_DIR}/scripts/cmake/expectCompilerFailure.cmake
)
set_tests_properties(E2EEntryRejectsDuplicate PROPERTIES
        LABELS "e2e;name-resolution;entry;diagnostics")

add_test(NAME E2EEntryRejectsMissing
        COMMAND ${CMAKE_COMMAND}
                -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/err/missing_entry.joyeer
                "-DEXTRA_ARGS=-o;${CMAKE_CURRENT_BINARY_DIR}/missing-entry${CMAKE_EXECUTABLE_SUFFIX}"
                -DEXPECTED_PATTERN=linker.missing-entry-point
                -P ${JOYEER_SOURCE_DIR}/scripts/cmake/expectCompilerFailure.cmake
)
set_tests_properties(E2EEntryRejectsMissing PROPERTIES
        LABELS "e2e;llvm-backend;entry;diagnostics")

if(JOYEER_CLANG_EXECUTABLE)
    add_test(NAME E2EExecutableDeferredInitialization
            COMMAND ${CMAKE_COMMAND}
                    -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                    -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/deferred_initialization.joyeer
                    -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/joyeer-native-deferred-initialization${CMAKE_EXECUTABLE_SUFFIX}
                    -DEXPECTED_OUTPUT=42\ninitialized\n
                    -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeExecutable.cmake
    )
    set_tests_properties(E2EExecutableDeferredInitialization PROPERTIES
            LABELS "e2e;llvm-backend;runtime;semantic-analysis;ownership"
    )

    add_test(NAME E2EExecutableReadFile
            COMMAND ${CMAKE_COMMAND}
                    -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                    -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/read_file.joyeer
                    -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/joyeer-native-read-file${CMAKE_EXECUTABLE_SUFFIX}
                    "-DEXPECTED_OUTPUT=file contents\nnot found\ntrue\n"
                    -DPROGRAM_WORKING_DIRECTORY=${JOYEER_TESTS_DIR}/e2e
                    -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeExecutable.cmake
    )
    set_tests_properties(E2EExecutableReadFile PROPERTIES
            LABELS "e2e;llvm-backend;runtime;ownership;file-io"
    )

    foreach(level IN ITEMS 0 2)
        add_test(NAME E2EExecutableStdinLinesO${level}
                COMMAND ${CMAKE_COMMAND}
                        -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                        -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/stdin_lines.joyeer
                        -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/joyeer-native-stdin-lines-O${level}${CMAKE_EXECUTABLE_SUFFIX}
                        -DCOMPILER_ARGS=-O${level}
                        -DPROGRAM_STDIN_FILE=${JOYEER_TESTS_DIR}/e2e/stdin_lines_input.txt
                        "-DEXPECTED_OUTPUT=[alpha]\ntoo long\n[]\ntoo long\n[ok]\n[last]\nend\n"
                        -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeExecutable.cmake
        )
        set_tests_properties(E2EExecutableStdinLinesO${level} PROPERTIES
                LABELS "e2e;llvm-backend;runtime;ownership;stdin"
                TIMEOUT 60
        )
    endforeach()

    add_test(NAME E2EExecutableArrayAppend
            COMMAND ${CMAKE_COMMAND}
                    -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                    -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/array_append.joyeer
                    -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/joyeer-native-array-append${CMAKE_EXECUTABLE_SUFFIX}
                    -DEXPECTED_OUTPUT=3\n30\nfirst!\nsecond\nsecond\n2\n6\n
                    -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeExecutable.cmake
    )
    set_tests_properties(E2EExecutableArrayAppend PROPERTIES
            LABELS "e2e;llvm-backend;runtime;ownership;array"
    )

    set(dictionary_set_output
            "3\nupdated!\ntwo\nretained\nretained\n2\n6\n2\n40\n30\n2\n40\n30\n2\nlast\nkept\n2\nlast\nkept\n")
    add_test(NAME E2EExecutableDictionarySet
            COMMAND ${CMAKE_COMMAND}
                    -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                    -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/dictionary_set.joyeer
                    -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/joyeer-native-dictionary-set${CMAKE_EXECUTABLE_SUFFIX}
                    "-DEXPECTED_OUTPUT=${dictionary_set_output}"
                    -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeExecutable.cmake
    )
    set_tests_properties(E2EExecutableDictionarySet PROPERTIES
            LABELS "e2e;llvm-backend;runtime;ownership;dictionary"
    )

    add_test(NAME E2EExecutableByteConversion
            COMMAND ${CMAKE_COMMAND}
                    -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                    -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/byte_conversion.joyeer
                    -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/joyeer-native-byte-conversion${CMAKE_EXECUTABLE_SUFFIX}
                    -DEXPECTED_OUTPUT=7\nJ\nJoy\n
                    -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeExecutable.cmake
    )
    set_tests_properties(E2EExecutableByteConversion PROPERTIES
            LABELS "e2e;llvm-backend;runtime;ownership;byte-conversion"
    )

    # The compiler targets its host, so each host expects its own variants.
    if(WIN32)
        set(platform_selection_output "windows\n\\\n")
    elseif(APPLE)
        set(platform_selection_output "macos\n/\n")
    else()
        set(platform_selection_output "linux\n/\n")
    endif()
    add_test(NAME E2EExecutablePlatformSelection
            COMMAND ${CMAKE_COMMAND}
                    -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                    -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/platform_selection.joyeer
                    -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/joyeer-native-platform-selection${CMAKE_EXECUTABLE_SUFFIX}
                    "-DEXPECTED_OUTPUT=${platform_selection_output}"
                    -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeExecutable.cmake
    )
    set_tests_properties(E2EExecutablePlatformSelection PROPERTIES
            LABELS "e2e;llvm-backend;platform"
    )

    add_test(NAME E2EExecutableStringUtf8
            COMMAND ${CMAKE_COMMAND}
                    -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                    -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/string_utf8.joyeer
                    -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/joyeer-native-string-utf8${CMAKE_EXECUTABLE_SUFFIX}
                    -DEXPECTED_OUTPUT=Joy\n3\n66\n111\n121\n0\n3\n104\n195\n169\n
                    -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeExecutable.cmake
    )
    set_tests_properties(E2EExecutableStringUtf8 PROPERTIES
            LABELS "e2e;llvm-backend;runtime;ownership;string;utf8"
    )

    add_test(NAME E2EExecutableStringIndex
            COMMAND ${CMAKE_COMMAND}
                    -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                    -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/string_index.joyeer
                    -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/joyeer-native-string-index${CMAKE_EXECUTABLE_SUFFIX}
                    -DEXPECTED_OUTPUT=5\n97\n0\n195\n122\n
                    -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeExecutable.cmake
    )
    set_tests_properties(E2EExecutableStringIndex PROPERTIES
            LABELS "e2e;llvm-backend;runtime;string"
    )

    add_test(NAME E2EExecutableJsonParser
            COMMAND ${CMAKE_COMMAND}
                    -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                    -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/json_parser.joyeer
                    -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/joyeer-native-json-parser${CMAKE_EXECUTABLE_SUFFIX}
                    "-DEXPECTED_OUTPUT=true\njoyeer\ntrue\n4\n10\nok\ntrue\n-7\nline\nquote: \"ok\"\ntrue\n"
                    -DPROGRAM_WORKING_DIRECTORY=${JOYEER_TESTS_DIR}/e2e
                    -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeExecutable.cmake
    )
    set_tests_properties(E2EExecutableJsonParser PROPERTIES
            LABELS "e2e;llvm-backend;runtime;ownership;file-io;array;dictionary;byte-conversion;json-parser"
    )

    add_test(NAME E2EExecutableConsuming
            COMMAND ${CMAKE_COMMAND}
                    -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                    -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/consuming.joyeer
                    -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/joyeer-native-consuming${CMAKE_EXECUTABLE_SUFFIX}
                    -DEXPECTED_OUTPUT=first!\nsecond\nsecond\ntemporary!\nforwarded!\n2\nreinitialized\n
                    -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeExecutable.cmake
    )
    set_tests_properties(E2EExecutableConsuming PROPERTIES
            LABELS "e2e;llvm-backend;runtime;ownership;consuming"
    )

    add_test(NAME E2EExecutableInitializing
            COMMAND ${CMAKE_COMMAND}
                    -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                    -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/initializing.joyeer
                    -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/joyeer-native-initializing${CMAKE_EXECUTABLE_SUFFIX}
                    -DEXPECTED_OUTPUT=created!\ncreated!\nforwarded!\n2\nfirst\nsecond\n
                    -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeExecutable.cmake
    )
    set_tests_properties(E2EExecutableInitializing PROPERTIES
            LABELS "e2e;llvm-backend;runtime;ownership;initializing"
    )

    add_test(NAME E2EExecutableProjectionConsume
            COMMAND ${CMAKE_COMMAND}
                    -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                    -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/projection_consume.joyeer
                    -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/joyeer-native-projection-consume${CMAKE_EXECUTABLE_SUFFIX}
                    -DEXPECTED_OUTPUT=left\nright\nnew-left\nfirst\nnew-first\nsecond\nold\nnew\n
                    -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeExecutable.cmake
    )
    set_tests_properties(E2EExecutableProjectionConsume PROPERTIES
            LABELS "e2e;llvm-backend;runtime;ownership;consuming;projection-consume"
    )

    add_test(NAME E2EExecutableDeinit
            COMMAND ${CMAKE_COMMAND}
                    -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                    -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/deinit.joyeer
                    -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/joyeer-native-deinit${CMAKE_EXECUTABLE_SUFFIX}
                    -DEXPECTED_OUTPUT=10\n2\n1\n20\n100\n3\n100\n4\n200\n200\n5\n6\n30\n40\n8\n7\n
                    -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeExecutable.cmake
    )
    set_tests_properties(E2EExecutableDeinit PROPERTIES
            LABELS "e2e;llvm-backend;runtime;ownership;consuming;deinit"
    )

    # The destroy helper that runs a `deinit` carries an artificial debug scope of its own (it was once kept
    # out of line instead); at -O1 and above with full debug info this must not crash the optimizer.
    foreach(level 0 1 2)
        add_test(NAME E2EExecutableDeinitFullDebugO${level}
                COMMAND ${CMAKE_COMMAND}
                        -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                        -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/deinit.joyeer
                        -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/joyeer-native-deinit-gfull-O${level}${CMAKE_EXECUTABLE_SUFFIX}
                        "-DCOMPILER_ARGS=-O${level};${joyeer_test_native_debug}"
                        -DEXPECTED_OUTPUT=10\n2\n1\n20\n100\n3\n100\n4\n200\n200\n5\n6\n30\n40\n8\n7\n
                        -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeExecutable.cmake
        )
        set_tests_properties(E2EExecutableDeinitFullDebugO${level} PROPERTIES
                LABELS "e2e;llvm-backend;runtime;ownership;deinit;debug"
        )
    endforeach()

    function(add_joyeer_native_regression name fixture expected_output)
        set(levels 0 2)
        if(ARGC GREATER 3)
            set(levels ${ARGN})
        endif()
        foreach(level IN LISTS levels)
            add_test(NAME ${name}O${level}
                    COMMAND ${CMAKE_COMMAND}
                            -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                            -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/${fixture}.joyeer
                            -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/${fixture}-O${level}${CMAKE_EXECUTABLE_SUFFIX}
                            -DCOMPILER_ARGS=-O${level}
                            "-DEXPECTED_OUTPUT=${expected_output}"
                            -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeExecutable.cmake
            )
            set_tests_properties(${name}O${level} PROPERTIES
                    LABELS "e2e;llvm-backend;runtime;ownership;safety;regression"
                    TIMEOUT 60
            )
        endforeach()
    endfunction()

    if(WIN32 OR CMAKE_SYSTEM_NAME STREQUAL "Linux" OR APPLE)
        add_joyeer_native_regression(E2ETcpReadQueueTransfer tcp_read_queue_transfer
                "TCP read queue transfer passed\n")
        add_joyeer_native_regression(E2EUdp udp
                "UDP loopback passed\n")
    endif()
    if(WIN32)
        file(GLOB tcp_queue_system_sources "${JOYEER_SOURCE_DIR}/lib/System/*.joyeer")
        foreach(level IN ITEMS 0 2)
            add_test(NAME E2ETcpReadQueueWindowsO${level}
                    COMMAND ${CMAKE_COMMAND}
                            -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                            "-DINPUT_FILES=${tcp_queue_system_sources};${JOYEER_TESTS_DIR}/e2e/stdlib/system_read_queue_windows.joyeer"
                            -DMODULE_NAME=System
                            -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/tcp-read-queue-windows-O${level}.exe
                            "-DCOMPILER_ARGS=-O${level};--runtime-module;System"
                            "-DEXPECTED_OUTPUT=TCP read queue failure paths passed\n"
                            -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeExecutable.cmake)
            set_tests_properties(E2ETcpReadQueueWindowsO${level} PROPERTIES LABELS "e2e;network;ownership" TIMEOUT 60)
        endforeach()
    endif()

    add_joyeer_native_regression(
            E2EDeinitMoves deinit_moves
            "10\n20\n30\n40\n5\n50\n60\n7\n6\n4\n3\n2\n1\n")
    # A discarded noncopyable place is read, never copied; a discarded `if` or `match` has no result.
    add_joyeer_native_regression(
            E2EDiscardedNoncopyableTail discarded_noncopyable_tail
            "1\n10\n21\n22\n2\n30\n3\n40\n41\n4\n41\n42\n4\n51\n5\n50\n51\n5\n1\n")
    # A discarded parenthesized `if` names its linear places without moving or dropping them.
    add_joyeer_native_regression(
            E2EDiscardedLinearBranch discarded_linear_branch
            "9\n16\n")
    add_joyeer_native_regression(
            E2EArrayRemoveLast array_remove_last
            "3\n2\n-1\nbb\n1\n2\n3\n2\n1\n")
    add_joyeer_native_regression(
            E2EArrayConsumeEmpty array_consume_empty
            "bb\na\n1\n3\n2\n1\n6\n0\n2\n1\n0\n"
            0 1 2 3)
    # Characterization of the builtin array (plan 0011 phase 3, decision 0026): the library array must
    # reproduce each output exactly. The differential check below also runs every fixture at -O0 to -O3.
    add_joyeer_native_regression(
            E2EArrayDestroyOrder array_destroy_order
            "100\n3\n2\n1\n101\n5\n4\n102\n6\n7\n-2\n9\n7\n2\n21\n20\n2\n103\n21\n20\n0\n30\n-3\n3\n32\n9\n30\n241\n41\n104\n42\n40\n"
            0 1 2 3)
    add_joyeer_native_regression(
            E2EArrayElementClasses array_element_classes
            "7\nde\n2\n3\n2\n2\n8\n204\n3\n6\n2\n6\n0\n"
            0 1 2 3)
    add_joyeer_native_regression(
            E2EArrayZeroState array_zero_state
            "2\n51\n50\n2\n61\n60\n0\n1\n70\n71\n381\n81\n380\n80\n82\n"
            0 1 2 3)
    add_joyeer_native_regression(
            E2EArrayRecursiveTypes array_recursive_types
            "15\n12\n10\n11\n"
            0 1 2 3)
    add_joyeer_native_regression(
            E2EArrayDictionaryInterplay array_dictionary_interplay
            "2\n3\n2\n3\n"
            0 1 2 3)
    add_joyeer_native_regression(
            E2EArrayConstantUses array_constant_uses
            "6\n8\n9\n17\n2\ncde\n6\n"
            0 1 2 3)
    add_joyeer_native_regression(
            E2EArrayEvaluationOrder array_evaluation_order
            "0\n40\n2\n42\n4\n4\n2\n5\n8\n1\n0\n30\n30\n"
            0 1 2 3)
    add_joyeer_native_regression(
            E2EArrayTaskTransfer array_task_transfer
            "25\n25\n0\n"
            0 1 2 3)
    add_joyeer_native_regression(
            E2EArrayLibraryEdges array_library_edges
            "4\n1\n3\n"
            0 1 2 3)
    # Dictionary characterization (plan 0011 phase 4, decision 0027 stage 1); outputs derived from the runtime
    # source (lib/Runtime/core/dictionaries.joyeer), not taken from the compiler.
    add_joyeer_native_regression(
            E2EDictOwnershipOrder dict_ownership_order
            "10\n1\n11\n4\n2\n12\n5\n6\n2\n3\n"
            0 1 2 3)
    add_joyeer_native_regression(
            E2EDictSetOrder dict_set_order
            "first\n2\nlate\nnone\n0\n2\n3\n7\n1\n11\n11\n1\n0\n2\n"
            0 1 2 3)
    add_joyeer_native_regression(
            E2EDictLibraryEdges dict_library_edges
            "2\n2\nsome\nnone\n32\nb\n1\n2\n"
            0 1 2 3)
    # Key operands of a nested target or read are evaluated, and owned, before the right side and later indexes (spec
    # 4.4.3); outputs from the spec's order, not from a compiler.
    add_joyeer_native_regression(
            E2EDictKeyAliasing dict_key_aliasing
            "41\n7\n2\n2\n1\n7\n2\n41\n300\n42\n300\n"
            0 1 2 3)
    # A String byte read whose index reassigns the string reads the new string ('b' is 98); from the spec's order.
    add_joyeer_native_regression(
            E2EStringIndexAliasing string_index_aliasing
            "98\n98\n98\n98\n"
            0 1 2 3)
    # An early exit inside a literal drops the evaluated entries once; output of the builtin baseline (939d210).
    add_joyeer_native_regression(
            E2EDictLiteralEarlyExit dict_literal_early_exit
            "1\nnone\n3\n3\n9\n1\n"
            0 1 2 3)
    # Sendability (decision 0027): a dictionary moves into a task and comes back as a result.
    add_joyeer_native_regression(
            E2EDictTaskTransfer dict_task_transfer
            "25
3
4
9
"
            0 1 2 3)
    # Allocation differential (decision 0027): the live-block counts of the builtin dictionary at every checkpoint.
    foreach(level IN ITEMS 0 1 2 3)
        add_test(NAME E2EDictAllocationsO${level}
                COMMAND ${CMAKE_COMMAND}
                        -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                        -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/dict_allocations.joyeer
                        -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/dict_allocations-O${level}${CMAKE_EXECUTABLE_SUFFIX}
                        "-DCOMPILER_ARGS=--module-name;app;--runtime-module;app;-O${level}"
                        "-DEXPECTED_OUTPUT=11
14
19
26
27
37
38
w1v1
v1
none
9
"
                        -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeExecutable.cmake
        )
        set_tests_properties(E2EDictAllocationsO${level} PROPERTIES
                LABELS "e2e;llvm-backend;runtime;ownership;regression"
                TIMEOUT 60)
    endforeach()
    # The String destroy helper skips the runtime for the zero value only (plan 0011, 0027 stage 3).
    add_joyeer_native_regression(
            E2EStringMovedDrop string_moved_drop
            "0\n14\nacccc\nreplaced\naccc\n0\n0\nxy\n7\nmn\nzw\ntu\n0\n9\n"
            0 1 2 3)
    add_joyeer_native_regression(
            E2EArrayDivergingArgument array_diverging_argument
            "7\n10\n10\n11\n12\n42\n"
            0 1 2 3)
    add_joyeer_native_regression(
            E2EManyBlocksDominance many_blocks_dominance
            "10000\n199\n"
            0 1 2 3)
    add_joyeer_native_regression(
            E2ETaskBasic task_basic
            "99\n49\nhi!\njob\n4\n5\n8\n8\n10\n"
            0 1 2 3)
    add_joyeer_native_regression(
            E2ETaskFanout task_fanout
            "338350\n37\n60\n3\n3\n9\n"
            0 1 2 3)
    add_joyeer_native_regression(
            E2ETaskLayout task_layout
            "200\n7\n4\n9\n-5\nfalse\n10\n"
            0 1 2 3)
    add_joyeer_native_regression(
            E2ETaskUnitLayout task_unit_layout
            "after unit\n12\ndone\n"
            0 1 2 3)
    add_joyeer_native_regression(
            E2ETaskHandleInputs task_handle_inputs
            "37\n25\n3\n65\n"
            0 1 2 3)
    add_joyeer_native_regression(
            E2ELibraryNameShadowing library_name_shadowing
            "3\n8\n3\n10\n77\n3\n4\n1\n2\n3\n4\n5\n6\n42\nsent\nhi\n"
            0 1 2 3)
    add_joyeer_native_regression(
            E2EChannelEndOnly channel_end_only
            "no channel created\n"
            0 1 2 3)
    add_joyeer_native_regression(
            E2EFunctionValues function_values
            "9\n-4\n25\n2\nmade?\nhello!\n11\n-7\n81\n-2\n8\n121\n3\n36\n-12\n"
            0 1 2 3)
    add_joyeer_native_regression(
            E2EExclusiveAddressParameters exclusive_address_parameters
            "2\n2\n5\n0\n22\n8\n10\n5\ntag!\n9\n"
            0 1 2 3)
    add_joyeer_native_regression(
            E2EGenerics generics
            "14\n36\n1\n10\ndropping\n2\nafter drop\n3\ntally=seen\nticket\n14\nhihi\nhi\nempty\n1\n4\n3\n"
            0 1 2 3)
    add_joyeer_native_regression(
            E2EGenericsPropagation generics_propagation
            "ok\n10\nerr\n20\nhello\n31\ncloned\n30\n"
            0 1 2 3)
    add_joyeer_native_regression(
            E2EOptionalNestedLayers optional_nested_layers
            "0\n0\n0\n2\n1\n2\n3\n0\n"
            0 1 2 3)
    add_joyeer_native_regression(
            E2EGenericTypes generic_types
            "6\nbox\n2\n7\ntwo\n9\nfalse\nstr\n"
            0 1 2 3)
    add_joyeer_native_regression(
            E2EGenericDeinit generic_deinit
            "1\n300\ns\n400\n400\n7\n200\n100\n"
            0 1 2 3)
    add_joyeer_native_regression(
            E2EGenericCases generic_cases
            "7\n0\n"
            0 1 2 3)
    foreach(level 0 2)
        add_test(NAME E2EGenericDependencyO${level}
                COMMAND ${CMAKE_COMMAND}
                        -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                        -DMODULE_NAME=generic.app
                        -DINPUT_FILES=${JOYEER_TESTS_DIR}/modules/generics/main.joyeer
                        "-DCOMPILER_ARGS=-O${level};--module-source;generic.library=${JOYEER_TESTS_DIR}/modules/generics/library.joyeer"
                        -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/generics-dependency-O${level}${CMAKE_EXECUTABLE_SUFFIX}
                        "-DEXPECTED_OUTPUT=7\n99\n"
                        -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeExecutable.cmake)
        set_tests_properties(E2EGenericDependencyO${level} PROPERTIES
                LABELS "e2e;generics;modules;ownership" TIMEOUT 60)
    endforeach()
    add_joyeer_native_regression(
            E2EChannelBasic channel_basic
            "10\n20\nclosed\nhello\n3\ngone\n100\n1\n2\n3\n9\nrefused\n"
            0 1 2 3)
    add_joyeer_native_regression(
            E2EChannelTasks channel_tasks
            "500500\n1000\n10100\n100\n100\n"
            0 1 2 3)
    add_joyeer_native_regression(
            E2EChannelCycle channel_cycle
            "built\n"
            0 1 2 3)
    add_joyeer_native_regression(
            E2EChannelReadiness channel_readiness "1\n7\n1\ntrue\n1\n" 0 1 2 3)
    add_joyeer_native_regression(
            E2EMatchMoves match_moves
            "1\n1\n9\n9\n20\n30\n3\n41\n2\n")
    add_joyeer_native_regression(
            E2EMatchMovesOnward match_moves_onward
            "100\n1\n1\nname\n3\n2\n")
    add_joyeer_native_regression(
            E2EMatchArmsAfterCatchAll match_arms_after_catch_all
            "10\n20\n20\nyes\nother\nnone\nheld kept!\n1\n7\n1\n9\n5\n0\n")
    add_joyeer_native_regression(
            E2EConstArrayConsume const_array_consume
            "41\n41\n58\n6\n")
    add_joyeer_native_regression(
            E2ERegressionShortCircuit regression_lowering_short_circuit
            "false\n0\ntrue\n1\nfalse\nfalse\ntrue\nfalse\ntrue\nfalse\n")
    add_joyeer_native_regression(
            E2ERegressionCapture regression_lowering_capture
            "true\nreplacement\ntrue\nbefore\nafter\nafter\nafter\n")
    add_joyeer_native_regression(
            E2ERegressionPendingOperands regression_lowering_pending_operands
            "ab\n7\nab\nc\nvalue\nab\n42\nbeforebefore\ntrue\nfalse\nearly\nbefore!\npayload\npayload\nnested\narray\nnested\narray\n")
    add_joyeer_native_regression(
            E2ERegressionDictionaryDuplicates dictionary_set "${dictionary_set_output}" 0)
    add_joyeer_native_regression(
            E2ERegressionPatterns regression_backend_patterns
            "30\n10\n20\n3\n1\n2\n4\n")
    add_joyeer_native_regression(
            E2ERegressionLoopStack regression_backend_loop_stack
            "100000\n")
    add_joyeer_native_regression(
            E2ERegressionEnumInstances regression_backend_enum_instances
            "42\nhello\n7\n9\n")
    add_joyeer_native_regression(
            E2ERegressionPayloadCoverage regression_type_payload_coverage
            "0\n0\n1\n2\n3\n3\n4\n7\n10\n11\n12\n20\n21\n22\n23\n24\n")
    add_joyeer_native_regression(
            E2ERegressionNilPatternCoverage regression_type_nil_pattern_coverage
            "0\n5\n1\n2\n9\n3\n6\n10\n")
    add_joyeer_native_regression(
            E2ERegressionEvaluationAccesses regression_type_evaluation_accesses
            "2\n7\n4\nupdated\n7\nchanged\n7\n10\n5\n")
    add_joyeer_native_regression(
            E2ERegressionFlowReinitialization regression_flow_reinitialization
            "ready\nready\nold\nnew\niteration\niteration\n")
    set(methods_output "1\n7\n14\ntrue\n0\n15\n1000\n2\n8\n")
    add_joyeer_native_regression(E2EMethods methods "${methods_output}")
    add_joyeer_native_regression(
            E2EMethodsOwnership methods_ownership
            "abcd\nabcdef\n3\n2\n6\nabcdef\n5\n9\nxyz\nxyxyzz\n")
    set_tests_properties(
            E2EMethodsO0 E2EMethodsO2
            E2EMethodsOwnershipO0 E2EMethodsOwnershipO2
            PROPERTIES LABELS "e2e;llvm-backend;runtime;ownership;safety;regression;methods")
    add_test(NAME E2EMethodsFullDebug
            COMMAND ${CMAKE_COMMAND}
                    -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                    -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/methods.joyeer
                    -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/methods-debug${CMAKE_EXECUTABLE_SUFFIX}
                    "-DCOMPILER_ARGS=-O0;${joyeer_test_native_debug}"
                    "-DEXPECTED_OUTPUT=${methods_output}"
                    -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeExecutable.cmake
    )
    set_tests_properties(E2EMethodsFullDebug PROPERTIES
            LABELS "e2e;llvm-backend;runtime;ownership;debug-info;methods"
            TIMEOUT 60)

    set(propagation_output
            "local!\nready!\nok\n1\nlocal!\nfailed!\n2\nfailed!\n3\nfirst!\nready!\n4\nheld!\npresent!\nheld!\nmissing\nunit some\nunit none\n7\nunit!\nscope!\n9\narray ok\narray!\nouter\ninner\n42\nouter\ninner\n42\nkept!\nkept!\nborrowed error!\nborrowed error!\n3\nnever success\n9\nnever none\nfalse\n0\ntrue\n1\nguard failed\n2\n")
    add_joyeer_native_regression(
            E2EPropagation propagation "${propagation_output}")
    set_tests_properties(E2EPropagationO0 E2EPropagationO2 PROPERTIES
            LABELS "e2e;llvm-backend;runtime;ownership;safety;regression;propagation")

    add_test(NAME E2EPropagationFullDebug
            COMMAND ${CMAKE_COMMAND}
                    -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                    -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/propagation.joyeer
                    -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/propagation-debug${CMAKE_EXECUTABLE_SUFFIX}
                    "-DCOMPILER_ARGS=-O0;${joyeer_test_native_debug}"
                    "-DEXPECTED_OUTPUT=${propagation_output}"
                    -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeExecutable.cmake
    )
    set_tests_properties(E2EPropagationFullDebug PROPERTIES
            LABELS "e2e;llvm-backend;runtime;ownership;propagation;debug-info")

    add_test(NAME E2EPropagationFile
            COMMAND ${CMAKE_COMMAND}
                    -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                    -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/propagation_file.joyeer
                    -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/propagation-file${CMAKE_EXECUTABLE_SUFFIX}
                    "-DEXPECTED_OUTPUT=file contents\nmissing\n"
                    -DPROGRAM_WORKING_DIRECTORY=${JOYEER_TESTS_DIR}/e2e
                    -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeExecutable.cmake
    )
    set_tests_properties(E2EPropagationFile PROPERTIES
            LABELS "e2e;llvm-backend;runtime;ownership;file-io;propagation")

    set(unit_values_output
            "true\ntrue\n2\ntrue\nbranch!\ntrue\n3\ntemporary!\n4\ntemporary!\n3\ntrue\n5\n2\ntrue\n6\ntrue\nowned!\nevent\nsome\nnone\nunit error\n100\n")
    add_joyeer_native_regression(
            E2EUnitValues unit_values "${unit_values_output}")
    add_joyeer_native_regression(
            E2EDictionaryGet dictionary_get "dictionary get ok\n" 0 1 2 3)
    add_joyeer_native_regression(
            E2EControlFlowArithmetic control_flow_arithmetic "control flow arithmetic ok\n" 0 1 2 3)
    add_test(NAME E2EControlFlowArithmeticFullDebug
            COMMAND ${CMAKE_COMMAND}
                    -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                    -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/control_flow_arithmetic.joyeer
                    -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/control-flow-arithmetic-debug${CMAKE_EXECUTABLE_SUFFIX}
                    "-DCOMPILER_ARGS=-O0;${joyeer_test_native_debug}"
                    "-DEXPECTED_OUTPUT=control flow arithmetic ok\n"
                    -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeExecutable.cmake
    )
    set_tests_properties(E2EControlFlowArithmeticFullDebug PROPERTIES
            LABELS "e2e;llvm-backend;runtime;ownership;debug-info"
            TIMEOUT 60)
    add_test(NAME E2EDictionaryGetFullDebug
            COMMAND ${CMAKE_COMMAND}
                    -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                    -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/dictionary_get.joyeer
                    -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/dictionary-get-debug${CMAKE_EXECUTABLE_SUFFIX}
                    "-DCOMPILER_ARGS=-O0;${joyeer_test_native_debug}"
                    "-DEXPECTED_OUTPUT=dictionary get ok\n"
                    -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeExecutable.cmake
    )
    set_tests_properties(E2EDictionaryGetFullDebug PROPERTIES
            LABELS "e2e;llvm-backend;runtime;ownership;debug-info"
            TIMEOUT 60)
    # The debug-scope prerequisite of the dictionary switch (decision 0027): every dictionary operation inlined at
    # -O1 and -O2 with full debug info, which a test build verifies again after the optimization pipeline.
    foreach(level IN ITEMS 1 2)
        add_test(NAME E2EDictDebugScopesO${level}
                COMMAND ${CMAKE_COMMAND}
                        -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                        -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/dict_debug_scopes.joyeer
                        -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/dict-debug-scopes-O${level}${CMAKE_EXECUTABLE_SUFFIX}
                        "-DCOMPILER_ARGS=-O${level};${joyeer_test_native_debug}"
                        "-DEXPECTED_OUTPUT=6\nagain\n2\none\nchanged\nv\nnone\n29\n3\n"
                        -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeExecutable.cmake
        )
        set_tests_properties(E2EDictDebugScopesO${level} PROPERTIES
                LABELS "e2e;llvm-backend;runtime;debug-info;optimization"
                TIMEOUT 60)
    endforeach()
    # The executable fixture deliberately tests full native debug information.
    # IR-only and non-debug configurations cannot exercise this injection.
    if(JOYEER_BACKEND_TEST_HOOKS AND (NOT APPLE OR JOYEER_DSYMUTIL_EXECUTABLE))
        add_test(NAME E2EOptimizedDebugInfoIsVerified
                COMMAND ${CMAKE_COMMAND}
                        -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                        -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/dict_debug_scopes.joyeer
                        "-DEXTRA_ARGS=-O2;-gfull;-o;${CMAKE_CURRENT_BINARY_DIR}/dict-debug-corrupted${CMAKE_EXECUTABLE_SUFFIX}"
                        -DOUTPUT_TO_REMOVE=${CMAKE_CURRENT_BINARY_DIR}/dict-debug-corrupted${CMAKE_EXECUTABLE_SUFFIX}
                        "-DEXPECTED_PATTERN=after optimization"
                        -P ${JOYEER_SOURCE_DIR}/scripts/cmake/expectCompilerFailure.cmake
        )
        set_tests_properties(E2EOptimizedDebugInfoIsVerified PROPERTIES
                ENVIRONMENT "JOYEER_BACKEND_TEST_CORRUPT_DEBUG_INFO=1"
                LABELS "e2e;llvm-backend;debug-info;optimization"
                TIMEOUT 60)
    endif()
    add_test(NAME E2EUnitValuesFullDebug
            COMMAND ${CMAKE_COMMAND}
                    -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                    -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/unit_values.joyeer
                    -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/unit-values-debug${CMAKE_EXECUTABLE_SUFFIX}
                    "-DCOMPILER_ARGS=-O0;${joyeer_test_native_debug}"
                    "-DEXPECTED_OUTPUT=${unit_values_output}"
                    -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeExecutable.cmake
    )
    set_tests_properties(E2EUnitValuesFullDebug PROPERTIES
            LABELS "e2e;llvm-backend;ownership;debug-info;unit"
            TIMEOUT 60)

    add_joyeer_native_regression(
            E2ECheckedArithmetic checked_arithmetic
            "9223372036854775807\n-9223372036854775808\n-9223372036854775808\n9223372036854775807\n-9223372036854775808\n0\n21\n2\n49995000\n"
            0 1 2 3)
    add_joyeer_native_regression(
            E2EBitwiseOperators bitwise_operators
            "15728880
4293984240
4278255360
252645135
64
2
126
-4
-64
8
9223372036854775808
252645135
true
6
-1
"
            0 1 2 3)
    add_joyeer_native_regression(
            E2EFloatingComparisons floating_comparisons
            "false
true
false
false
false
false
false
true
false
false
false
false
false
true
true
true
false
false
true
false
false
true
false
true
"
            0 1 2 3)
    # Equality through `Equatable` (decision 0031, plan 0012 phase 2): builtin conformers, hand-written witnesses
    # and generic `==`, one expected output at every level.
    add_joyeer_native_regression(
            E2EEquatableBuiltins equatable_builtins
            "true
true
true
false
false
true
true
false
true
false
true
false
true
true
true
false
true
true
"
            0 1 2 3)
    # Witness instances of generic conformances, temporary operands and Void operands (decision 0031).
    add_joyeer_native_regression(
            E2EEquatableWitnessInstances equatable_witness_instances
            "true
false
true
false
false
left
right
true
2
1
"
            0 1 2 3)
    # Derived Equatable conformances (decision 0031, plan 0012 phase 3).
    add_joyeer_native_regression(
            E2EEquatableDerived equatable_derived
            "true
true
true
false
true
false
false
false
true
false
1
false
4
5
true
"
            0 1 2 3)
    # Edge cases of derived Equatable conformances (decision 0031, plan 0012 phase 3 review).
    add_joyeer_native_regression(
            E2EEquatableDerivedEdges equatable_derived_edges
            "true
true
true
true
true
false
true
false
false
true
true
true
"
            0 1 2 3)
    # Optional, Result and array equality, the presence test and recursive types (decision 0031, plan 0012 phase 4).
    add_joyeer_native_regression(
            E2EEquatableContainers equatable_containers
            "true
false
true
true
true
false
true
true
true
false
false
true
false
true
true
false
true
false
false
"
            0 1 2 3)
    # Equality borrows: noncopyable array elements and a compared temporary are each destroyed once (decision 0031).
    add_joyeer_native_regression(
            E2EEquatableOwnership equatable_ownership
            "3
1
2
1
false
false
end
7
"
            0 1 2 3)
    # String operations through the collections prelude's String roles (decision 0028 stage 3), one expected
    # output at every level.
    add_joyeer_native_regression(
            E2EStringOperations string_operations
            "joyful
6
0
joy
joy
aa
true
false
true
true
true
true
false
true
true
false
106
121
108
6
102
0
false
false
"
            0 1 2 3)
    add_joyeer_native_regression(
            E2EIntegerConversions integer_conversions
            "300
200
-5
251
4294967291
69
9029
74565
-1
18446744073709551615
43981
255
"
            0 1 2 3)
    add_joyeer_native_regression(
            E2EConstantTables constant_tables
            "3421780262
256
755167117
17
6
beta
6
hello, constants
true
100000
99
2
42
3
114
"
            0 1 2 3)
    add_joyeer_native_regression(
            E2ECompoundAssignment compound_assignment
            "3
680
abcdabcd
101
1
42
255
9
3
1099511627776
"
            0 1 2 3)
    add_joyeer_native_regression(
            E2EAssignmentOrder assignment_order
            "2\n102\n11\n202\na!\n52\n6\n65\n30\n60\n7\n"
            0 1 2 3)
    # A right side that initializes the target's root (spec 4.4.3): the replaced element is destroyed once; a
    # dictionary drops its values in its slot order, an array from the last element to the first.
    add_joyeer_native_regression(
            E2EAssignmentInitializingRhs assignment_initializing_rhs
            "1\n100\n3\n2\n1\n200\n3\n2\n1\n300\n2\n"
            0 1 2 3)
    add_joyeer_native_regression(
            E2ECompoundAssignmentIndexOnce compound_assignment_index_once
            "index\nrhs\n9\nindex\nrhs\n6\nindex\nrhs\n20\n11\n20\n1\n"
            0 1 2 3)
    add_joyeer_native_regression(
            E2EForIn for_in
            "10\na\nbc\nx\ny\n17\n0\n1\n2\n10\n20\n30\n-2\n-1\n255\n0\n1\n2\n16\ntick\ntick\n104\n105\n10\n20\n30\n6\n0\n1\n10\n11\np\nq\npq\n"
            0 1 2 3)
    add_joyeer_native_regression(
            E2ETryConversions conversion_try
            "true\ntrue\nfalse\nfalse\ntrue\ntrue\nfalse\nfalse\ntrue\ntrue\nfalse\nfalse\ntrue\ntrue\nfalse\nfalse\ntrue\ntrue\nfalse\nfalse\ntrue\ntrue\nfalse\nfalse\ntrue\ntrue\nfalse\ntrue\ntrue\nfalse\nfalse\nfalse\ntrue\ntrue\ntrue\ntrue\nfalse\nfalse\ntrue\nfalse\nfalse\ntrue\ntrue\ntrue\nfalse\n200\n-1\n-3\n"
            0 1 2 3)
    add_joyeer_native_regression(
            E2EFloatConversions float_conversions
            "42\n-2147483648\nok\n"
            0 1 2 3)
    add_joyeer_native_regression(
            E2EExpectedReturnInference expected_return_inference
            "16\n3\n3\n77\n"
            0 1 2 3)
    add_joyeer_native_regression(
            E2EDefaultParameters default_parameters
            "arg-a\ndef-b\narg-c\ndef-d\n40\nmake-token\ndrop-token\n7\n10\n"
            0 1 2 3)
    add_joyeer_native_regression(
            E2ENilCoalescing nil_coalescing
            "5\neval:taken\n42\n5\nmk:fb1\n11\ndrop:some\ndrop:fb1\nmk:fb2\n33\ndrop:fb2\ndrop:err\neval:after-err\n64\n"
            0 1 2 3)
    add_joyeer_native_regression(
            E2ECollectBlocks collect_blocks
            "11\ntop\nmid\nm2a\nm2b\nf0\nf1\nsplice1\nsplice2\nextra1\nextra2\nlit1\n0\n0\n60\n101\n-1\n204\n203\n202\n201\n4\n1\n77\n"
            0 1 2 3)
    add_joyeer_native_regression(
            E2EStringInterpolation string_interpolation
            "Hello Joyeer! n=42, sq=1764\nneg=-123456 min=-9223372036854775808 u64=18446744073709551615 byte=65\nwidths=-128/-32000/100000/65000/4000000000\nf=3.5 d=2.25 b=true/false\nescaped=\\(n) lit-bs=\\42\nnested=inner:43\nyes:7\nbefore\nbefore->after\nbump=11 now=11\nerr:nope\nowned-42-99-suffix\n"
            0 1 2 3)
    add_joyeer_native_regression(
            E2EQualifiedBuiltinCases qualified_builtin_cases "7\nrange\n" 0 1 2 3)
    add_joyeer_native_regression(
            E2EConsumeQualifiedCase consume_qualified_case "end\nendend\n" 0 1 2 3)
    add_joyeer_native_regression(
            E2EOwnedMatchPayloads owned_match_payloads
            "unbound guard\nowned\ndynamic text\nempty\nreceived array\nclosed\n9\n"
            0 1 2 3)
    add_joyeer_native_regression(
            E2ELinearAggregateCommit linear_aggregate_commit "5\n11\n7\n15\n9\n19\n23\n"
            0 1 2 3)
    add_joyeer_native_regression(
            E2ERadixLiterals radix_literals
            "255
3988292384
165
493
18446744073709551615
1000000
-16
1000.5
"
            0 1 2 3)
    set(typed_array_output
            "2\n40\n50\n30\n122\nfalse\ntrue\ntrue\nsecond\nchanged\n2\n9\n121\n9\ntrue\n11\nowned\n2\ntrue\n")
    add_joyeer_native_regression(
            E2ETypedArrayAccess typed_array_access "${typed_array_output}"
            0 1 2 3)
    add_test(NAME E2ECheckedAccessDebugInfo
            COMMAND ${CMAKE_COMMAND}
                    -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                    -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/typed_array_access.joyeer
                    -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/joyeer-checked-debug${CMAKE_EXECUTABLE_SUFFIX}
                    "-DCOMPILER_ARGS=-O3;${joyeer_test_native_debug}"
                    "-DEXPECTED_OUTPUT=${typed_array_output}"
                    -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeExecutable.cmake
    )
    set_tests_properties(E2ECheckedAccessDebugInfo PROPERTIES
            LABELS "e2e;llvm-backend;optimization;safety;debug-info")

    function(add_joyeer_native_checked_trap name fixture diagnostic)
        foreach(level IN ITEMS 0 1 2 3)
            add_test(NAME ${name}O${level}
                    COMMAND ${CMAKE_COMMAND}
                            -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                            -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/${fixture}.joyeer
                            -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/${fixture}-trap-O${level}${CMAKE_EXECUTABLE_SUFFIX}
                            -DCOMPILER_ARGS=-O${level}
                            "-DEXPECTED_PATTERN=${diagnostic}"
                            -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyOptimizedNativeFailure.cmake
            )
            set_tests_properties(${name}O${level} PROPERTIES
                    LABELS "e2e;llvm-backend;runtime;optimization;safety"
                    TIMEOUT 60)
        endforeach()
    endfunction()
    add_joyeer_native_checked_trap(
            E2EUnitArrayBounds unit_array_bounds "array index out of bounds")
    foreach(level IN ITEMS 0 2)
        add_test(NAME E2EContractsO${level}
                COMMAND ${CMAKE_COMMAND}
                        -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                        -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/stdlib/contracts.joyeer
                        -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/contracts-O${level}${CMAKE_EXECUTABLE_SUFFIX}
                        -DOPTIMIZATION=-O${level}
                        -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyContracts.cmake)
        set_tests_properties(E2EContractsO${level} PROPERTIES LABELS "e2e;runtime;safety" TIMEOUT 60)
        add_test(NAME E2ESystemQueriesO${level}
                COMMAND ${CMAKE_COMMAND}
                        -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                        -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/stdlib/system_queries.joyeer
                        -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/system-queries-O${level}${CMAKE_EXECUTABLE_SUFFIX}
                        -DOPTIMIZATION=-O${level}
                        -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifySystemQueries.cmake)
        set_tests_properties(E2ESystemQueriesO${level} PROPERTIES LABELS "e2e;runtime;system" TIMEOUT 60)
    endforeach()
    file(GLOB joyeer_system_sources "${JOYEER_SOURCE_DIR}/lib/System/*.joyeer")
    add_test(NAME E2ESystemClockMath
            COMMAND ${CMAKE_COMMAND}
                    -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                    "-DINPUT_FILES=${joyeer_system_sources};${JOYEER_TESTS_DIR}/e2e/stdlib/system_clock_math.joyeer"
                    -DMODULE_NAME=System
                    -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/system-clock-math${CMAKE_EXECUTABLE_SUFFIX}
                    "-DCOMPILER_ARGS=--runtime-module;System;-O2;-g0"
                    "-DEXPECTED_OUTPUT=clock math passed\n"
                    -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyNativeExecutable.cmake)
    set_tests_properties(E2ESystemClockMath PROPERTIES LABELS "e2e;runtime;system" TIMEOUT 60)
    add_joyeer_native_checked_trap(
            E2EArrayConsumeEmptyTrap array_consume_empty_trap "array not empty")
    # The index operand is evaluated, then the access traps before the later argument: 7 is printed, 20 is not.
    add_joyeer_native_checked_trap(
            E2EArrayTrapOrder array_trap_order "^7[^0-9a-zA-Z]+Joyeer runtime error: array index out of bounds")
    add_joyeer_native_checked_trap(
            E2ETaskTrap task_trap "array index out of bounds")
    add_joyeer_native_checked_trap(
            E2ETaskLimit task_limit "too many tasks")
    add_joyeer_native_checked_trap(
            E2EChannelTrap channel_trap "array index out of bounds")
    add_joyeer_native_checked_trap(
            E2EChannelDeadlock channel_deadlock "channel deadlock")
    add_joyeer_native_checked_trap(
            E2EUnitDictionaryMissing unit_dictionary_missing "dictionary key not found")
    add_joyeer_native_checked_trap(
            E2EDictTrapOrder dict_trap_order "^x[^0-9a-zA-Z]+Joyeer runtime error: dictionary key not found")
    # CHANGED WITH 0027: the value is evaluated before the base is addressed, so `rhs` prints before the trap.
    add_joyeer_native_checked_trap(
            E2EDictNestedMissingTrap dict_nested_missing_trap
            "^rhs[^0-9a-zA-Z]+Joyeer runtime error: dictionary key not found")

    # Runtime-loaded operands keep these checks from folding to unconditional
    # panic calls; E2EOptimizedOverflowTrap still covers constant overflow.
    add_joyeer_native_checked_trap(
            E2ECheckedAddOverflow checked_add_overflow "integer addition overflow")
    add_joyeer_native_checked_trap(
            E2ECheckedSubtractOverflow checked_subtract_overflow "integer subtraction overflow")
    add_joyeer_native_checked_trap(
            E2ECheckedMultiplyOverflow checked_multiply_overflow "integer multiplication overflow")
    add_joyeer_native_checked_trap(
            E2ECheckedMinMultiplyOverflow checked_min_multiply_overflow "integer multiplication overflow")
    add_joyeer_native_checked_trap(
            E2ECheckedDivideZero checked_divide_zero "integer division by zero")
    add_joyeer_native_checked_trap(
            E2EBitwiseShiftOverflow bitwise_shift_overflow "integer shift count out of range")
    add_joyeer_native_checked_trap(
            E2EBitwiseShiftNegative bitwise_shift_negative "integer shift count out of range")
    add_joyeer_native_checked_trap(
            E2EConversionNegative conversion_negative "integer conversion out of range")
    add_joyeer_native_checked_trap(
            E2EConversionNarrow conversion_narrow "integer conversion out of range")
    add_joyeer_native_checked_trap(
            E2EConversionUnsignedHigh conversion_unsigned_high "integer conversion out of range")
    add_joyeer_native_checked_trap(
            E2EFloatConversionNaN float_conversion_nan "float conversion out of range")
    add_joyeer_native_checked_trap(
            E2EFloatConversionOverflow float_conversion_overflow "float conversion out of range")
    add_joyeer_native_checked_trap(
            E2EFloatConversionNegativeUnsigned float_conversion_negative_unsigned "float conversion out of range")
    add_joyeer_native_checked_trap(
            E2ECompoundOverflow compound_overflow "integer addition overflow")
    add_joyeer_native_checked_trap(
            E2ECompoundShiftRange compound_shift_range "integer shift count out of range")
    add_joyeer_native_checked_trap(
            E2ECheckedRemainderZero checked_remainder_zero "integer remainder by zero")
    add_joyeer_native_checked_trap(
            E2ECheckedDivideOverflow checked_divide_overflow "integer division overflow")
    add_joyeer_native_checked_trap(
            E2ECheckedRemainderOverflow checked_remainder_overflow "integer remainder overflow")
    add_joyeer_native_checked_trap(
            E2ECheckedArrayUpper optimized_bounds "array index out of bounds")
    add_joyeer_native_checked_trap(
            E2ECheckedArrayNegative checked_array_negative_index "array index out of bounds")
    add_joyeer_native_checked_trap(
            E2ECheckedArrayEmpty checked_array_empty_index "array index out of bounds")
    add_joyeer_native_checked_trap(
            E2ECheckedArrayWrite checked_array_write_index "array index out of bounds")
    add_joyeer_native_checked_trap(
            E2ECheckedArrayMax checked_array_max_index "array index out of bounds")
    add_joyeer_native_checked_trap(
            E2ECheckedStringNegative checked_string_negative_index "string index out of bounds")
    add_joyeer_native_checked_trap(
            E2ECheckedStringPastEnd checked_string_index_past_end "string index out of bounds")
    add_joyeer_native_checked_trap(
            E2ECheckedStringEmpty checked_string_empty_index "string index out of bounds")
    add_joyeer_native_checked_trap(
            E2ECheckedIndexOverflow checked_index_overflow "integer addition overflow")
    add_joyeer_native_checked_trap(
            E2ECheckedBoundsBeforeOverflow checked_bounds_before_overflow "array index out of bounds")

    add_test(NAME E2EOptimizedOverflowTrap
            COMMAND ${CMAKE_COMMAND}
                    -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                    -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/optimized_overflow.joyeer
                    -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/joyeer-native-optimized-overflow${CMAKE_EXECUTABLE_SUFFIX}
                    "-DEXPECTED_PATTERN=integer addition overflow"
                    -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyOptimizedNativeFailure.cmake
    )
    set_tests_properties(E2EOptimizedOverflowTrap PROPERTIES
            LABELS "e2e;llvm-backend;runtime;optimization;safety"
    )

    add_test(NAME E2EOptimizedBoundsTrap
            COMMAND ${CMAKE_COMMAND}
                    -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                    -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/optimized_bounds.joyeer
                    -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/joyeer-native-optimized-bounds${CMAKE_EXECUTABLE_SUFFIX}
                    "-DEXPECTED_PATTERN=array index out of bounds"
                    -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyOptimizedNativeFailure.cmake
    )
    set_tests_properties(E2EOptimizedBoundsTrap PROPERTIES
            LABELS "e2e;llvm-backend;runtime;optimization;safety"
    )

    # Differential check: every self-contained native fixture must behave the
    # same (exit status, stdout, stderr) at -O0 through -O3. Fixtures that need
    # program arguments, a working directory, input files, or that are meant to
    # fail compilation are excluded, as is dict_allocations, which needs runtime-module flags and is compared at
    # every level by its own registration.
    file(GLOB joyeer_native_fixtures "${JOYEER_TESTS_DIR}/e2e/*.joyeer")
    set(joyeer_equivalence_excluded
            entry_argument_bytes entry_arguments entry_exit_status
            filesystem file-kind-device process read_file propagation_file
            json_parser missing_main full_debug dict_allocations)
    foreach(fixture_path IN LISTS joyeer_native_fixtures)
        get_filename_component(fixture "${fixture_path}" NAME_WE)
        if(fixture IN_LIST joyeer_equivalence_excluded)
            continue()
        endif()
        set(equivalence_args)
        if(fixture STREQUAL "stdin_lines")
            list(APPEND equivalence_args "-DPROGRAM_STDIN_FILE=${JOYEER_TESTS_DIR}/e2e/stdin_lines_input.txt")
        endif()
        add_test(NAME E2EOptimizationEquivalence_${fixture}
                COMMAND ${CMAKE_COMMAND}
                        -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                        -DINPUT_FILE=${fixture_path}
                        -DOUTPUT_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/equivalence-${fixture}
                        -DCMAKE_EXECUTABLE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}
                        ${equivalence_args}
                        -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyOptimizationEquivalence.cmake
        )
        set_tests_properties(E2EOptimizationEquivalence_${fixture} PROPERTIES
                LABELS "e2e;llvm-backend;optimization;differential"
                TIMEOUT 240)
    endforeach()
endif()

function(add_joyeer_rejected_regression name stage fixture diagnostic)
    add_test(NAME ${name}
            COMMAND ${CMAKE_COMMAND}
                    -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                    -DINPUT_FILE=${JOYEER_TESTS_DIR}/${stage}/err/${fixture}.joyeer
                    -DEXPECTED_PATTERN=${diagnostic}
                    -P ${JOYEER_SOURCE_DIR}/scripts/cmake/expectCompilerFailure.cmake
    )
    set_tests_properties(${name} PROPERTIES LABELS "${stage};safety;regression" TIMEOUT 30)
endfunction()

add_joyeer_rejected_regression(ParserGenericsRejectsMissingConstraint parser
        generic_constraint parser.expected-type)
function(add_joyeer_deferred_regression fixture stage diagnostic)
    add_joyeer_rejected_regression("DiagnosticsRejectsDeferred.${fixture}" "${stage}"
            "deferred_${fixture}" "${diagnostic}")
endfunction()

add_joyeer_deferred_regression(optional_chaining parser "lexer[.]unsupported-syntax.*'[?][.]'")
add_joyeer_deferred_regression(import_alias parser "parser[.]same-line-items")
add_joyeer_deferred_regression(import_wildcard parser "parser[.]expected-token.*module name component")
add_joyeer_deferred_regression(import_reexport parser "parser[.]expected-declaration.*'import'")
add_joyeer_deferred_regression(init parser "lexer[.]unsupported-syntax.*'init'")
add_joyeer_deferred_regression(enum_deinit parser "parser[.]invalid-deinit.*not in an enum")
add_joyeer_deferred_regression(inout_iteration parser "parser[.]unsupported-syntax.*inout iteration")
add_joyeer_deferred_regression(labeled_loop parser "parser[.]same-line-items")
add_joyeer_deferred_regression(protocol_refinement parser "parser[.]expected-block.*protocol body")
add_joyeer_deferred_regression(conditional_conformance parser "lexer[.]unsupported-syntax.*'where'")
add_joyeer_deferred_regression(explicit_type_arguments parser "parser[.]chained-comparison")
add_joyeer_deferred_regression(record_literal parser "parser[.]same-line-items")
add_joyeer_deferred_regression(wrapping_arithmetic parser "parser[.]expected-expression.*after '&'")
add_joyeer_deferred_regression(logical_compound_assignment parser "lexer[.]unsupported-syntax.*'&&='")
add_joyeer_deferred_regression(trailing_closure parser "type-checking[.]unexpected-trailing-block")
add_joyeer_deferred_regression(match_guard parser "lexer[.]unsupported-syntax.*'where'")
add_joyeer_deferred_regression(range_pattern parser "parser[.]expected-token.*after the match pattern")
add_joyeer_deferred_regression(alternative_pattern parser "parser[.]expected-token.*after the match pattern")
add_joyeer_deferred_regression(cast_pattern parser "parser[.]expected-token.*after the match pattern, found 'as'")
add_joyeer_deferred_regression(contract_clauses parser "parser[.]expected-block.*'requires'")
add_joyeer_deferred_regression(tuple_binding parser "parser[.]expected-token.*expected a binding name")
add_joyeer_deferred_regression(tuple_expression parser "parser[.]expected-token.*to close the parenthesized expression")
add_joyeer_deferred_regression(tuple_pattern parser "parser[.]expected-pattern.*expected a match pattern")
add_joyeer_deferred_regression(existential parser "parser[.]missing-comma.*between function parameters")
add_joyeer_deferred_regression(top_level_expression parser "parser[.]expected-declaration.*top-level declaration")
add_joyeer_deferred_regression(extension_field parser "parser[.]unsupported-syntax.*only methods")
add_joyeer_deferred_regression(implicit_self name-resolution "name-resolution[.]undefined-name.*'count'")
add_joyeer_deferred_regression(builtin_extension name-resolution "name-resolution[.]invalid-extension-target")
add_joyeer_deferred_regression(foreign_extension name-resolution "name-resolution[.]invalid-extension-target.*same module")
add_joyeer_deferred_regression(non_numeric_cast type-checking "type-checking[.]invalid-operator-operands.*'as'.*'Bool'")

foreach(annotation IN ITEMS spec property)
    add_joyeer_rejected_regression(TypeRejectsDeferredAnnotation_${annotation} type-checking
            deferred_contract_annotations "type-checking[.]invalid-annotation[]]: unknown annotation '@${annotation}'")
endforeach()
add_joyeer_rejected_regression(NameResolutionGenericsRejectsEscapedParameter name-resolution
        generic_scope name-resolution.undefined-type)
add_joyeer_rejected_regression(TypeGenericsRejectsUnboundedCopy type-checking
        generic_copy type-checking.copy-of-noncopyable)
add_joyeer_rejected_regression(TypeGenericsRejectsExpandingRecursion type-checking
        generic_recursion type-checking.expanding-generic-recursion)
add_joyeer_rejected_regression(TypeGenericTypesRejectExpandingRecursion type-checking
        generic_type_recursion type-checking.expanding-generic-recursion)
add_joyeer_rejected_regression(TypeGenericTypesRejectExpandingRecursionWithUse type-checking
        generic_type_recursion_use type-checking.expanding-generic-recursion)
add_joyeer_rejected_regression(TypeChannelRejectsOwnReceiver type-checking
        channel_self_receiver type-checking.channel-receiver-cycle)
add_test(NAME TypeJoinTemporaryNeedsStoredHandle
        COMMAND "${CMAKE_COMMAND}"
            "-DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>"
            "-DINPUT_FILE=${JOYEER_TESTS_DIR}/type-checking/err/join_temporary.joyeer"
            "-DEXPECTED_PATTERN='join' needs a value stored"
            "-DFORBIDDEN_PATTERN=consuming method call requires"
            -P "${JOYEER_SOURCE_DIR}/scripts/cmake/expectCompilerFailure.cmake")
set_tests_properties(TypeJoinTemporaryNeedsStoredHandle PROPERTIES LABELS "type-checking;tasks;regression" TIMEOUT 30)
add_joyeer_rejected_regression(DiagnosticsCliRejectsStartProcessValueWithTasks semantic-analysis
        start_process_value_with_tasks semantic-analysis.run-process-with-tasks)
add_joyeer_rejected_regression(NameResolutionRejectsFabricatedFileOwner name-resolution
        construct_file_owner name-resolution.inaccessible-declaration)
add_joyeer_rejected_regression(SemanticAnalysisRejectsReuseOfClosedFileOwner semantic-analysis
        reuse_closed_file_owner semantic-analysis.use-after-consume)
add_joyeer_rejected_regression(SemanticAnalysisRejectsADroppedRemoveLastPayload semantic-analysis
        match_linear_remove_last_drop semantic-analysis.linear-result-dropped)

add_test(NAME GenericsInstantiationReport
        COMMAND ${CMAKE_COMMAND}
                -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                -DINPUT_FILE=${JOYEER_TESTS_DIR}/type-checking/generics_report.joyeer
                -DEXPECTED_FILE=${JOYEER_TESTS_DIR}/type-checking/generics_report.txt
                -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyInstantiationReport.cmake)
set_tests_properties(GenericsInstantiationReport PROPERTIES
        LABELS "diagnostics;generics;ir-lowering" TIMEOUT 60)

add_test(NAME GenericTypesInstantiationReport
        COMMAND ${CMAKE_COMMAND}
                -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                -DINPUT_FILE=${JOYEER_TESTS_DIR}/type-checking/generic_types_report.joyeer
                -DEXPECTED_FILE=${JOYEER_TESTS_DIR}/type-checking/generic_types_report.txt
                -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyInstantiationReport.cmake)
set_tests_properties(GenericTypesInstantiationReport PROPERTIES
        LABELS "diagnostics;generics;ir-lowering" TIMEOUT 60)

add_test(NAME LibraryArrayInstantiationReport
        COMMAND ${CMAKE_COMMAND}
                -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                -DINPUT_FILE=${JOYEER_TESTS_DIR}/type-checking/library_array_report.joyeer
                -DEXPECTED_FILE=${JOYEER_TESTS_DIR}/type-checking/library_array_report.txt
                -P ${JOYEER_SOURCE_DIR}/scripts/cmake/verifyInstantiationReport.cmake)
set_tests_properties(LibraryArrayInstantiationReport PROPERTIES
        LABELS "diagnostics;generics;ir-lowering;library-containers" TIMEOUT 60)

add_test(NAME DiagnosticsCliRejectsUnsatisfiedGenericConstraint
        COMMAND ${CMAKE_COMMAND}
                -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                -DINPUT_FILE=${JOYEER_TESTS_DIR}/type-checking/err/generic_constraint.joyeer
                "-DEXPECTED_HEADER=generic_constraint.joyeer:8:5: error[type-checking.unsatisfied-constraint]"
                "-DEXPECTED_SOURCE=    inspect(value: 7)"
                "-DEXPECTED_HELP=help: declare 'extension Int: Readable"
                -P ${JOYEER_SOURCE_DIR}/scripts/cmake/expectRichCompilerDiagnostic.cmake)
set_tests_properties(DiagnosticsCliRejectsUnsatisfiedGenericConstraint PROPERTIES
        LABELS "diagnostics;generics;type-checking")

add_joyeer_rejected_regression(TypeRegressionPayloadCoverage type-checking
        regression_type_payload_nonexhaustive type-checking.non-exhaustive-match)
add_joyeer_rejected_regression(TypeDictionaryGetWrongKey type-checking
        dictionary_get_key type-checking.type-mismatch)
add_joyeer_rejected_regression(TypeDictionaryGetNoFlatten type-checking
        dictionary_get_flatten type-checking.type-mismatch)
add_joyeer_rejected_regression(TypeDictionaryGetExclusivity type-checking
        dictionary_get_exclusivity type-checking.overlapping-access)
add_joyeer_rejected_regression(TypeDictionaryGetArguments type-checking
        dictionary_get_arguments type-checking.invalid-call-arguments)
add_joyeer_rejected_regression(TypeStringByteAssignment type-checking
        string_byte_assignment type-checking.assignment-to-immutable)
add_joyeer_rejected_regression(TypeStringByteConsume type-checking
        string_byte_consume type-checking.invalid-consume-argument)
add_joyeer_rejected_regression(TypeLoopControlOutside type-checking
        loop_control_outside type-checking.invalid-loop-control)
add_joyeer_rejected_regression(TypeForInNotIterable type-checking
        for_in_not_iterable type-checking.not-iterable)
add_joyeer_rejected_regression(TypeForInDictionary type-checking
        for_in_dictionary type-checking.not-iterable)
add_joyeer_rejected_regression(TypeControlFlowOperands type-checking
        control_flow_operands type-checking.invalid-operator-operands)
add_joyeer_rejected_regression(FlowLoopContinueConsumed semantic-analysis
        loop_continue_consumed semantic-analysis.use-after-consume)
add_joyeer_rejected_regression(FlowLoopBreakConsumed semantic-analysis
        loop_break_consumed semantic-analysis.use-after-consume)
add_joyeer_rejected_regression(FlowLogicalOrInitialization semantic-analysis
        logical_or_initialization semantic-analysis.use-before-initialization)
add_joyeer_rejected_regression(TypePropagationWrongReturn type-checking
        propagation_wrong_return type-checking.invalid-propagation-context)
add_joyeer_rejected_regression(TypePropagationWrongError type-checking
        propagation_wrong_error type-checking.mismatched-propagation-error)
set_tests_properties(TypePropagationWrongReturn TypePropagationWrongError PROPERTIES
        LABELS "type-checking;safety;regression;propagation")
add_joyeer_rejected_regression(TypeOptionalEqualityRejected type-checking
        optional_equality type-checking.invalid-operator-operands)
add_joyeer_rejected_regression(TypeResultEqualityRejected type-checking
        result_equality type-checking.invalid-operator-operands)
add_joyeer_rejected_regression(TypeOptionalLiteralPatternRejected type-checking
        optional_literal_pattern type-checking.type-mismatch)
set_tests_properties(TypeOptionalEqualityRejected TypeResultEqualityRejected TypeOptionalLiteralPatternRejected PROPERTIES
        LABELS "type-checking;regression;library-containers")
add_joyeer_rejected_regression(TypeNilPatternNotOptionalRejected type-checking
        nil_pattern_not_optional type-checking.type-mismatch)
add_joyeer_rejected_regression(TypeGenericEqualityUnconstrained type-checking
        generic_equality_unconstrained type-checking.invalid-operator-operands)
add_joyeer_rejected_regression(TypeEquatableLinear type-checking
        equatable_linear type-checking.invalid-conformance)
add_joyeer_rejected_regression(TypeEquatableDerivedMember type-checking
        equatable_derived_member type-checking.non-equatable-member)
set_tests_properties(TypeGenericEqualityUnconstrained TypeEquatableLinear TypeEquatableDerivedMember PROPERTIES
        LABELS "type-checking;regression;equatable")
add_joyeer_rejected_regression(TypeRegressionConditionalExclusivity type-checking
        regression_type_conditional_exclusivity type-checking.overlapping-access)
add_joyeer_rejected_regression(TypeRegressionReceiverExclusivity type-checking
        regression_type_receiver_exclusivity type-checking.overlapping-access)
add_joyeer_rejected_regression(FlowRegressionInitializingEarlyReturn semantic-analysis
        regression_flow_initializing_early_return semantic-analysis.initializing-parameter-not-initialized)
add_joyeer_rejected_regression(FlowRegressionWrongElement semantic-analysis
        regression_flow_wrong_element semantic-analysis.use-after-consume)
add_joyeer_rejected_regression(FlowRegressionLoopCondition semantic-analysis
        regression_flow_loop_condition semantic-analysis.use-after-consume)
add_joyeer_rejected_regression(FlowRegressionProjectionIndex semantic-analysis
        regression_flow_projection_index semantic-analysis.use-before-initialization)
add_joyeer_rejected_regression(FlowRegressionPossibleInitialization semantic-analysis
        regression_flow_possible_initialization semantic-analysis.initializing-initialized-storage)
add_joyeer_rejected_regression(FlowRegressionCompoundTargetConsumed semantic-analysis
        regression_flow_compound_target_consumed semantic-analysis.use-after-consume)
add_joyeer_rejected_regression(FlowRegressionAssignmentTargetConsumed semantic-analysis
        regression_flow_assignment_target_consumed semantic-analysis.use-after-consume)
add_joyeer_rejected_regression(FlowRegressionVoidIfLinearTail semantic-analysis
        regression_flow_void_if_linear_tail semantic-analysis.linear-result-dropped)

add_test(NAME NameResolutionCliRejectsUndefinedName
        COMMAND ${CMAKE_COMMAND}
                -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                -DINPUT_FILE=${JOYEER_TESTS_DIR}/name-resolution/err/undefined_name.joyeer
                -DEXPECTED_PATTERN=name-resolution.undefined-name
                -P ${JOYEER_SOURCE_DIR}/scripts/cmake/expectCompilerFailure.cmake
)
set_tests_properties(NameResolutionCliRejectsUndefinedName PROPERTIES
        LABELS name-resolution
)

add_test(NAME TypeCheckingCliRejectsMismatch
        COMMAND ${CMAKE_COMMAND}
                -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                -DINPUT_FILE=${JOYEER_TESTS_DIR}/type-checking/err/type_mismatch.joyeer
                -DEXPECTED_PATTERN=type-checking.type-mismatch
                -P ${JOYEER_SOURCE_DIR}/scripts/cmake/expectCompilerFailure.cmake
)
set_tests_properties(TypeCheckingCliRejectsMismatch PROPERTIES
        LABELS type-checking
)

add_test(NAME TypeCheckingCliRejectsUnitPayload
        COMMAND ${CMAKE_COMMAND}
                -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                -DINPUT_FILE=${JOYEER_TESTS_DIR}/type-checking/err/unit_result_payload.joyeer
                -DEXPECTED_PATTERN=type-checking.type-mismatch
                -P ${JOYEER_SOURCE_DIR}/scripts/cmake/expectCompilerFailure.cmake)
set_tests_properties(TypeCheckingCliRejectsUnitPayload PROPERTIES LABELS "type-checking;unit")

add_test(NAME SemanticAnalysisCliRejectsUninitializedUnit
        COMMAND ${CMAKE_COMMAND}
                -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                -DINPUT_FILE=${JOYEER_TESTS_DIR}/semantic-analysis/err/unit_uninitialized.joyeer
                -DEXPECTED_PATTERN=semantic-analysis.use-before-initialization
                -P ${JOYEER_SOURCE_DIR}/scripts/cmake/expectCompilerFailure.cmake)
set_tests_properties(SemanticAnalysisCliRejectsUninitializedUnit PROPERTIES LABELS "semantic-analysis;unit")

add_test(NAME TypeCheckingCliRejectsOverlappingAccess
        COMMAND ${CMAKE_COMMAND}
                -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                -DINPUT_FILE=${JOYEER_TESTS_DIR}/type-checking/err/overlapping_access.joyeer
                "-DEXPECTED_HEADER=overlapping_access.joyeer:7:30: error[type-checking.overlapping-access]"
                "-DEXPECTED_SOURCE=    update(dst: &value, src: value)"
                "-DEXPECTED_NOTE_HEADER=overlapping_access.joyeer:7:18: note: conflicting inout access occurs here"
                -P ${JOYEER_SOURCE_DIR}/scripts/cmake/expectRichCompilerDiagnostic.cmake
)
set_tests_properties(TypeCheckingCliRejectsOverlappingAccess PROPERTIES
        LABELS "diagnostics;type-checking;exclusivity"
)

add_test(NAME DiagnosticsCliSuggestsConsumeMarkerFix
        COMMAND ${CMAKE_COMMAND}
                -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                -DINPUT_FILE=${JOYEER_TESTS_DIR}/type-checking/err/missing_consume_marker.joyeer
                "-DEXPECTED_HEADER=missing_consume_marker.joyeer:7:10: error[type-checking.invalid-consume-argument]"
                "-DEXPECTED_SOURCE=    take(value: text)"
                "-DEXPECTED_HELP=help: insert 'consume' before this argument"
                "-DEXPECTED_FIX_IT=fix-it: missing_consume_marker.joyeer:7:17:0: \"consume \""
                -P ${JOYEER_SOURCE_DIR}/scripts/cmake/expectRichCompilerDiagnostic.cmake
)
set_tests_properties(DiagnosticsCliSuggestsConsumeMarkerFix PROPERTIES
        LABELS "diagnostics;type-checking;fix-it;consuming"
)

add_test(NAME DiagnosticsCliRendersSourceContext
        COMMAND ${CMAKE_COMMAND}
                -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                -DINPUT_FILE=${JOYEER_TESTS_DIR}/type-checking/err/type_mismatch.joyeer
                "-DEXPECTED_HEADER=type_mismatch.joyeer:2:12: error[type-checking.type-mismatch]"
                "-DEXPECTED_SOURCE=    return \"not an integer\""
                "-DEXPECTED_HELP=help: expected 'Int' but found 'String'"
                -P ${JOYEER_SOURCE_DIR}/scripts/cmake/expectRichCompilerDiagnostic.cmake
)
set_tests_properties(DiagnosticsCliRendersSourceContext PROPERTIES
        LABELS "diagnostics;type-checking"
)

add_test(NAME DiagnosticsCliRendersLexerSourceContext
        COMMAND ${CMAKE_COMMAND}
                -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                -DINPUT_FILE=${JOYEER_TESTS_DIR}/lexer/err/unterminated_comment.joyeer
                "-DEXPECTED_HEADER=unterminated_comment.joyeer:1:1: error[lexer.unterminated-comment]"
                "-DEXPECTED_SOURCE=/*asdfasdf"
                -P ${JOYEER_SOURCE_DIR}/scripts/cmake/expectRichCompilerDiagnostic.cmake
)
set_tests_properties(DiagnosticsCliRendersLexerSourceContext PROPERTIES
        LABELS "diagnostics;lexer"
)

add_test(NAME DiagnosticsCliSuggestsMissingDelimiterFix
        COMMAND ${CMAKE_COMMAND}
                -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                -DINPUT_FILE=${JOYEER_TESTS_DIR}/parser/err/missing_close_paren.joyeer
                "-DEXPECTED_HEADER=missing_close_paren.joyeer:3:1: error[parser.expected-token]"
                "-DEXPECTED_SOURCE=}"
                "-DEXPECTED_HELP=help: insert ')' before this token"
                "-DEXPECTED_FIX_IT=fix-it: missing_close_paren.joyeer:3:1:0: \")\""
                -P ${JOYEER_SOURCE_DIR}/scripts/cmake/expectRichCompilerDiagnostic.cmake
)
set_tests_properties(DiagnosticsCliSuggestsMissingDelimiterFix PROPERTIES
        LABELS "diagnostics;parser;fix-it"
)

add_test(NAME DiagnosticsCliSuggestsMatchArrowReplacement
        COMMAND ${CMAKE_COMMAND}
                -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                -DINPUT_FILE=${JOYEER_TESTS_DIR}/parser/err/wrong_match_arrow.joyeer
                "-DEXPECTED_HEADER=wrong_match_arrow.joyeer:3:14: error[parser.expected-token]"
                "-DEXPECTED_SOURCE=        true = 1,"
                "-DEXPECTED_HELP=help: replace '=' with '=>'"
                "-DEXPECTED_FIX_IT=fix-it: wrong_match_arrow.joyeer:3:14:1: \"=>\""
                -P ${JOYEER_SOURCE_DIR}/scripts/cmake/expectRichCompilerDiagnostic.cmake
)
set_tests_properties(DiagnosticsCliSuggestsMatchArrowReplacement PROPERTIES
        LABELS "diagnostics;parser;fix-it"
)

add_test(NAME DiagnosticsCliSuggestsEmptyPayloadDeletion
        COMMAND ${CMAKE_COMMAND}
                -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                -DINPUT_FILE=${JOYEER_TESTS_DIR}/parser/err/empty_enum_payload.joyeer
                "-DEXPECTED_HEADER=empty_enum_payload.joyeer:1:19: error[parser.missing-list-element]"
                "-DEXPECTED_SOURCE=enum Value { None() }"
                "-DEXPECTED_HELP=help: remove the empty payload clause"
                "-DEXPECTED_FIX_IT=fix-it: empty_enum_payload.joyeer:1:18:2: \"\""
                -P ${JOYEER_SOURCE_DIR}/scripts/cmake/expectRichCompilerDiagnostic.cmake
)
set_tests_properties(DiagnosticsCliSuggestsEmptyPayloadDeletion PROPERTIES
        LABELS "diagnostics;parser;fix-it"
)

add_test(NAME SourceFileCliRejectsDirectory
        COMMAND ${CMAKE_COMMAND}
                -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                -DINPUT_FILE=${JOYEER_TESTS_DIR}
                -DEXPECTED_PATTERN=source-file.read-failed
                -P ${JOYEER_SOURCE_DIR}/scripts/cmake/expectCompilerFailure.cmake
)
set_tests_properties(SourceFileCliRejectsDirectory PROPERTIES
        LABELS "diagnostics;lexer"
)

add_test(NAME SemanticAnalysisCliRejectsMissingReturn
        COMMAND ${CMAKE_COMMAND}
                -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                -DINPUT_FILE=${JOYEER_TESTS_DIR}/semantic-analysis/err/missing_return.joyeer
                -DEXPECTED_PATTERN=semantic-analysis.missing-return
                -P ${JOYEER_SOURCE_DIR}/scripts/cmake/expectCompilerFailure.cmake
)
set_tests_properties(SemanticAnalysisCliRejectsMissingReturn PROPERTIES
        LABELS semantic-analysis
)

add_test(NAME SemanticAnalysisCliRejectsUseBeforeInitialization
        COMMAND ${CMAKE_COMMAND}
                -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                -DINPUT_FILE=${JOYEER_TESTS_DIR}/semantic-analysis/err/use_before_initialization.joyeer
                -DEXPECTED_PATTERN=semantic-analysis.use-before-initialization
                -P ${JOYEER_SOURCE_DIR}/scripts/cmake/expectCompilerFailure.cmake
)
set_tests_properties(SemanticAnalysisCliRejectsUseBeforeInitialization PROPERTIES
        LABELS semantic-analysis
)

add_test(NAME SemanticAnalysisCliRejectsUseAfterConsume
        COMMAND ${CMAKE_COMMAND}
                -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                -DINPUT_FILE=${JOYEER_TESTS_DIR}/semantic-analysis/err/use_after_consume.joyeer
                -DEXPECTED_PATTERN=semantic-analysis.use-after-consume
                -P ${JOYEER_SOURCE_DIR}/scripts/cmake/expectCompilerFailure.cmake
)
set_tests_properties(SemanticAnalysisCliRejectsUseAfterConsume PROPERTIES
        LABELS "semantic-analysis;consuming"
)

add_test(NAME SemanticAnalysisCliRequiresInitializingOnAllPaths
        COMMAND ${CMAKE_COMMAND}
                -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                -DINPUT_FILE=${JOYEER_TESTS_DIR}/semantic-analysis/err/initializing_not_initialized.joyeer
                -DEXPECTED_PATTERN=semantic-analysis.initializing-parameter-not-initialized
                -P ${JOYEER_SOURCE_DIR}/scripts/cmake/expectCompilerFailure.cmake
)
set_tests_properties(SemanticAnalysisCliRequiresInitializingOnAllPaths PROPERTIES
        LABELS "semantic-analysis;initializing"
)

add_test(NAME SemanticAnalysisCliReportsUnreachableWarning
        COMMAND $<TARGET_FILE:joyeer>
                "${JOYEER_TESTS_DIR}/semantic-analysis/unreachable_warning.joyeer"
)
set_tests_properties(SemanticAnalysisCliReportsUnreachableWarning PROPERTIES
        LABELS semantic-analysis
        PASS_REGULAR_EXPRESSION semantic-analysis.unreachable-code
)

add_test(NAME SemanticAnalysisCliReportsUnusedBindingWarning
        COMMAND $<TARGET_FILE:joyeer>
                "${JOYEER_TESTS_DIR}/semantic-analysis/unused_warning.joyeer"
)
set_tests_properties(SemanticAnalysisCliReportsUnusedBindingWarning PROPERTIES
        LABELS semantic-analysis
        PASS_REGULAR_EXPRESSION semantic-analysis.unused-binding
)

add_test(NAME E2ELinkerRejectsMissingMain
        COMMAND ${CMAKE_COMMAND}
                -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                -DINPUT_FILE=${JOYEER_TESTS_DIR}/e2e/missing_main.joyeer
                -DEXPECTED_PATTERN=linker.missing-entry-point
                "-DEXTRA_ARGS=-o;${CMAKE_CURRENT_BINARY_DIR}/missing-main${CMAKE_EXECUTABLE_SUFFIX}"
                -DOUTPUT_TO_REMOVE=${CMAKE_CURRENT_BINARY_DIR}/missing-main${CMAKE_EXECUTABLE_SUFFIX}
                -P ${JOYEER_SOURCE_DIR}/scripts/cmake/expectCompilerFailure.cmake
)
set_tests_properties(E2ELinkerRejectsMissingMain PROPERTIES
        LABELS "e2e;llvm-backend"
)

add_test(NAME ParserMvpCliAcceptance
        COMMAND $<TARGET_FILE:joyeer>
                "${JOYEER_TESTS_DIR}/parser/ok/json_mvp.joyeer"
)
set_tests_properties(ParserMvpCliAcceptance PROPERTIES
        LABELS "parser;name-resolution;type-checking;ir-lowering"
)

add_test(NAME ParserMvpCliRejectsInvalidSource
        COMMAND ${CMAKE_COMMAND}
                -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                -DINPUT_FILE=${JOYEER_TESTS_DIR}/parser/err/missing_expression.joyeer
                -DEXPECTED_PATTERN=parser.expected-expression
                -P ${JOYEER_SOURCE_DIR}/scripts/cmake/expectCompilerFailure.cmake
)
set_tests_properties(ParserMvpCliRejectsInvalidSource PROPERTIES
        LABELS parser
)

add_test(NAME DiagnosticsCliRejectsMethodAsFunctionValue
        COMMAND ${CMAKE_COMMAND}
                -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                -DINPUT_FILE=${JOYEER_TESTS_DIR}/type-checking/err/function_value_method.joyeer
                "-DEXPECTED_HEADER=function_value_method.joyeer:11:16: error[type-checking.not-a-function-value]"
                "-DEXPECTED_SOURCE=    let read = counter.current"
                "-DEXPECTED_HELP=help: call it, or write a top-level function that calls it and use that"
                -P ${JOYEER_SOURCE_DIR}/scripts/cmake/expectRichCompilerDiagnostic.cmake
)
set_tests_properties(DiagnosticsCliRejectsMethodAsFunctionValue PROPERTIES
        LABELS "diagnostics;type-checking;function-values"
)

add_test(NAME DiagnosticsCliRejectsFieldCallWithoutParentheses
        COMMAND ${CMAKE_COMMAND}
                -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                -DINPUT_FILE=${JOYEER_TESTS_DIR}/type-checking/err/function_value_field_call.joyeer
                "-DEXPECTED_HEADER=function_value_field_call.joyeer:11:19: error[type-checking.not-callable]"
                "-DEXPECTED_SOURCE=    let doubled = handler.run(2)"
                "-DEXPECTED_HELP=help: call the stored function with a parenthesized callee: '(value.run)(...)'"
                -P ${JOYEER_SOURCE_DIR}/scripts/cmake/expectRichCompilerDiagnostic.cmake
)
set_tests_properties(DiagnosticsCliRejectsFieldCallWithoutParentheses PROPERTIES
        LABELS "diagnostics;type-checking;function-values"
)

add_test(NAME DiagnosticsCliRejectsCopyOfNoncopyableValue
        COMMAND ${CMAKE_COMMAND}
                -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                -DINPUT_FILE=${JOYEER_TESTS_DIR}/type-checking/err/deinit_copy.joyeer
                "-DEXPECTED_HEADER=deinit_copy.joyeer:8:13: error[type-checking.copy-of-noncopyable]"
                "-DEXPECTED_SOURCE=    let b = a"
                "-DEXPECTED_HELP=help: move an owning local or consuming parameter with 'consume'"
                -P ${JOYEER_SOURCE_DIR}/scripts/cmake/expectRichCompilerDiagnostic.cmake
)
set_tests_properties(DiagnosticsCliRejectsCopyOfNoncopyableValue PROPERTIES
        LABELS "diagnostics;type-checking;deinit"
)

add_test(NAME DiagnosticsCliRejectsIfBranchCopyInBorrowingArgument
        COMMAND ${CMAKE_COMMAND}
                -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                -DINPUT_FILE=${JOYEER_TESTS_DIR}/type-checking/err/if_branch_copy_argument.joyeer
                "-DEXPECTED_HEADER=if_branch_copy_argument.joyeer:14:9: error[type-checking.copy-of-noncopyable]"
                "-DEXPECTED_SOURCE=        t"
                "-DEXPECTED_HELP=help: move an owning local or consuming parameter with 'consume'"
                -P ${JOYEER_SOURCE_DIR}/scripts/cmake/expectRichCompilerDiagnostic.cmake
)
set_tests_properties(DiagnosticsCliRejectsIfBranchCopyInBorrowingArgument PROPERTIES
        LABELS "diagnostics;type-checking;deinit"
)

add_test(NAME DiagnosticsCliRejectsRunProcessWithTasks
        COMMAND ${CMAKE_COMMAND}
                -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                -DINPUT_FILE=${JOYEER_TESTS_DIR}/semantic-analysis/err/run_process_with_tasks.joyeer
                "-DEXPECTED_HEADER=run_process_with_tasks.joyeer:9:18: error[semantic-analysis.run-process-with-tasks]"
                "-DEXPECTED_SOURCE=    let status = runProcess(executable: \"true\", arguments: [], workingDirectory: \".\")"
                "-DEXPECTED_HELP=help: this program also calls spawn"
                -P ${JOYEER_SOURCE_DIR}/scripts/cmake/expectRichCompilerDiagnostic.cmake
)
set_tests_properties(DiagnosticsCliRejectsRunProcessWithTasks PROPERTIES
        LABELS "diagnostics;semantic-analysis;tasks"
)

add_test(NAME DiagnosticsCliRejectsPartialConsumeOfDeinitType
        COMMAND ${CMAKE_COMMAND}
                -DJOYEER_EXECUTABLE=$<TARGET_FILE:joyeer>
                -DINPUT_FILE=${JOYEER_TESTS_DIR}/semantic-analysis/err/deinit_partial_consume.joyeer
                "-DEXPECTED_HEADER=deinit_partial_consume.joyeer:10:25: error[semantic-analysis.partial-consume-of-deinit-type]"
                "-DEXPECTED_SOURCE=    take(value: consume handle.name)"
                -P ${JOYEER_SOURCE_DIR}/scripts/cmake/expectRichCompilerDiagnostic.cmake
)
set_tests_properties(DiagnosticsCliRejectsPartialConsumeOfDeinitType PROPERTIES
        LABELS "diagnostics;semantic-analysis;deinit"
)
