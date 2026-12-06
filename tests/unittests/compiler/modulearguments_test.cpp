#include "compiler/driver/arguments.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace {

std::unique_ptr<CommandLineArguments> parseArguments(
        Diagnostics& diagnostics,
        std::vector<std::string> values) {
    std::vector<char*> raw;
    for (auto& value : values) raw.push_back(value.data());
    return std::make_unique<CommandLineArguments>(
            &diagnostics, static_cast<int>(raw.size()), raw.data());
}

std::filesystem::path source(const char* name = "modulearguments_test.cpp") {
    return std::filesystem::weakly_canonical(std::filesystem::path(__FILE__).parent_path() / name);
}

TEST(ModuleArgumentsTest, CollectsNamedRootAndRepeatedDependencySources) {
    Diagnostics diagnostics;
    const auto arguments = parseArguments(diagnostics, {
        "joyeer", "--module-source", "project.config=" + source("module_test.cpp").string(),
        source().string(), "--module-name", "project.app",
        "--module-source", "project.io=" + source("ir_test.cpp").string(),
        source("moduleservice.cpp").string(),
        "--module-source", "project.config=" + source("llvm_test.cpp").string(),
        "-O0", "--emit-llvm", "module-output.ll",
    });

    EXPECT_FALSE(diagnostics.hasFailure());
    EXPECT_TRUE(arguments->accepted);
    EXPECT_TRUE(arguments->inputfile.empty());
    EXPECT_EQ(arguments->moduleName, "project.app");
    EXPECT_EQ(arguments->workingDirectory, std::filesystem::current_path());
    EXPECT_EQ(arguments->sourceFiles, (std::vector {source(), source("moduleservice.cpp")}));
    ASSERT_EQ(arguments->modules.size(), 2u);
    EXPECT_EQ(arguments->modules[0].name, "project.config");
    EXPECT_EQ(arguments->modules[0].files,
              (std::vector {source("module_test.cpp"), source("llvm_test.cpp")}));
    EXPECT_EQ(arguments->modules[1].name, "project.io");
    EXPECT_EQ(arguments->modules[1].files, (std::vector {source("ir_test.cpp")}));
    EXPECT_EQ(arguments->outputMode, joyeer::OutputMode::llvmIR);
    EXPECT_EQ(arguments->optimizationLevel, joyeer::OptimizationLevel::O0);
}

TEST(ModuleArgumentsTest, AcceptsInstantiationReportingWithoutAnOutputFile) {
    Diagnostics diagnostics;
    const auto arguments = parseArguments(diagnostics, {
        "joyeer", "--report-instantiations", source().string(),
    });
    ASSERT_FALSE(diagnostics.hasFailure());
    EXPECT_TRUE(arguments->accepted);
    EXPECT_TRUE(arguments->reportInstantiations);
    EXPECT_EQ(arguments->outputMode, joyeer::OutputMode::validate);
    EXPECT_TRUE(arguments->outputFile.empty());
}

TEST(ModuleArgumentsTest, ResolvesSourcePathsAgainstCompilerWorkingDirectory) {
    Diagnostics diagnostics;
    const auto relative = std::filesystem::relative(source(), std::filesystem::current_path());
    const auto arguments = parseArguments(diagnostics, {
        "joyeer", "--module-name", "project.app", relative.string(),
    });
    ASSERT_FALSE(diagnostics.hasFailure());
    ASSERT_EQ(arguments->sourceFiles.size(), 1u);
    EXPECT_EQ(arguments->sourceFiles[0], source());
}

TEST(ModuleArgumentsTest, SelectsRuntimeAuthorizationPerExplicitUnit) {
    Diagnostics diagnostics;
    const auto arguments = parseArguments(diagnostics, {
        "joyeer", "--module-name", "runtime.core", source().string(),
        "--module-source", "runtime.native=" + source("moduleservice.cpp").string(),
        "--runtime-module", "runtime.core", "--runtime-module", "runtime.native",
        "--emit-runtime-object", "runtime.o",
    });
    ASSERT_FALSE(diagnostics.hasFailure());
    EXPECT_TRUE(arguments->accepted);
    EXPECT_EQ(arguments->runtimeModules,
              (std::vector<std::string> {"runtime.core", "runtime.native"}));
    EXPECT_EQ(arguments->outputMode, joyeer::OutputMode::runtimeObject);
}

TEST(ModuleArgumentsTest, RejectsImplicitUnknownOrRepeatedRuntimeAuthorization) {
    for (const auto& values : std::vector<std::vector<std::string>> {
            {"joyeer", source().string(), "--runtime-module", "runtime"},
            {"joyeer", "--module-name", "runtime", source().string(),
             "--runtime-module", "unknown"},
            {"joyeer", "--module-name", "runtime", source().string(),
             "--runtime-module", "runtime", "--runtime-module", "runtime"},
            {"joyeer", "--module-name", "runtime", source().string(),
             "--emit-runtime-object", "runtime.o"},
            {"joyeer", source().string(), "--emit-runtime-object", "runtime.o"},
            {"joyeer", "--module-name", "runtime", source().string(), "--runtime-module"},
        }) {
        Diagnostics diagnostics;
        const auto arguments = parseArguments(diagnostics, values);
        EXPECT_TRUE(diagnostics.hasFailure());
        EXPECT_FALSE(arguments->accepted);
    }
}

TEST(ModuleArgumentsTest, CoreUnitsAreRuntimeUnitsSelectedByName) {
    Diagnostics diagnostics;
    const auto arguments = parseArguments(diagnostics, {
        "joyeer", "--module-name", "runtime.core", source().string(),
        "--runtime-core-module", "runtime.core", "--emit-runtime-object", "runtime.o",
    });
    ASSERT_FALSE(diagnostics.hasFailure());
    EXPECT_EQ(arguments->coreModules, (std::vector<std::string> {"runtime.core"}));
    // A core unit is also a runtime unit, so object output accepts it.
    EXPECT_EQ(arguments->runtimeModules, (std::vector<std::string> {"runtime.core"}));
    EXPECT_EQ(arguments->outputMode, joyeer::OutputMode::runtimeObject);
}

TEST(ModuleArgumentsTest, RejectsUnknownRepeatedOrNamelessCoreUnits) {
    for (const auto& values : std::vector<std::vector<std::string>> {
            {"joyeer", source().string(), "--runtime-core-module", "runtime"},
            {"joyeer", "--module-name", "runtime", source().string(),
             "--runtime-core-module", "unknown"},
            {"joyeer", "--module-name", "runtime", source().string(),
             "--runtime-core-module", "runtime", "--runtime-core-module", "runtime"},
            {"joyeer", "--module-name", "runtime", source().string(), "--runtime-core-module"},
        }) {
        Diagnostics diagnostics;
        const auto arguments = parseArguments(diagnostics, values);
        EXPECT_TRUE(diagnostics.hasFailure());
        EXPECT_FALSE(arguments->accepted);
    }
}

TEST(ModuleArgumentsTest, PreservesLegacySingleFileInput) {
    Diagnostics diagnostics;
    const auto arguments = parseArguments(diagnostics, {"joyeer", source().string()});
    ASSERT_FALSE(diagnostics.hasFailure());
    EXPECT_TRUE(arguments->accepted);
    EXPECT_EQ(arguments->inputfile, source());
    EXPECT_TRUE(arguments->moduleName.empty());
    EXPECT_TRUE(arguments->sourceFiles.empty());
}

TEST(ModuleArgumentsTest, AcceptsRepeatedLogicalLibrariesAndSearchPathsForExecutables) {
    Diagnostics diagnostics;
    const auto arguments = parseArguments(diagnostics, {
        "joyeer", source().string(), "--link-path", source().parent_path().string(),
        "--link-lib", "first", "--link-lib", "second-v2.1",
        "--link-path", source().parent_path().parent_path().string(), "-o", "native-test",
    });
    EXPECT_TRUE(arguments->accepted);
    EXPECT_FALSE(diagnostics.hasFailure());
    EXPECT_EQ(arguments->nativeSearchPaths, (std::vector{source().parent_path(),
            source().parent_path().parent_path()}));
    EXPECT_EQ(arguments->nativeLinkInputs, (std::vector<joyeer::NativeLinkInput>{
            std::string("first"), std::string("second-v2.1")}));
}

TEST(ModuleArgumentsTest, RejectsInvalidLogicalLibrariesOrOutputMode) {
    const auto directory = source().parent_path().string();
    for (const auto& flags : std::vector<std::vector<std::string>> {
            {"-o", "native-test", "--link-lib", "-lfoo"},
            {"-o", "native-test", "--link-lib", "sub/file"},
            {"-o", "native-test", "--link-lib", "name;other"},
            {"-o", "native-test", "--link-path", source().string()},
            {"--link-lib", "foo"},
            {"--link-path", directory},
            {"--emit-llvm", "native-test.ll", "--link-lib", "foo"},
            {"--module-name", "native.test", "--runtime-module", "native.test",
             "--emit-runtime-object", "native.o", "--link-lib", "foo"},
        }) {
        SCOPED_TRACE(testing::PrintToString(flags));
        auto values = std::vector<std::string>{"joyeer", source().string()};
        values.insert(values.end(), flags.begin(), flags.end());
        Diagnostics diagnostics;
        const auto arguments = parseArguments(diagnostics, values);
        EXPECT_FALSE(arguments->accepted);
        EXPECT_TRUE(std::any_of(diagnostics.errors.begin(), diagnostics.errors.end(), [](const auto& error) {
            return error.code == "driver.native-library-error";
        }));
    }
}

TEST(ModuleArgumentsTest, CollectsExplicitNativeLibrariesAndProtectsTheirPaths) {
    Diagnostics diagnostics;
    const auto arguments = parseArguments(diagnostics, {
        "joyeer", source().string(), "--link-library", source("ir_test.cpp").string(),
        "--link-library", source("llvm_test.cpp").string(),
    });
    ASSERT_TRUE(arguments->accepted);
    EXPECT_EQ(arguments->nativeLibraries, (std::vector {source("ir_test.cpp"), source("llvm_test.cpp")}));
    for (const auto& options : std::vector<std::vector<std::string>> {
            {"--link-library"}, {"--link-library", ""}, {"--link-library", "-O0"},
            {"--link-library", "missing-library.a"},
            {"--link-library", source().parent_path().string()},
            {"--link-library", source("ir_test.cpp").string(), "-o", source("ir_test.cpp").string()},
        }) {
        Diagnostics errors;
        std::vector<std::string> values {"joyeer", source().string()};
        values.insert(values.end(), options.begin(), options.end());
        EXPECT_FALSE(parseArguments(errors, values)->accepted);
        EXPECT_TRUE(errors.hasFailure());
    }
}

TEST(ModuleArgumentsTest, RejectsEmptyPositionalSourcePaths) {
    for (const auto& values : std::vector<std::vector<std::string>> {
            {"joyeer", ""},
            {"joyeer", "--module-name", "app", ""},
        }) {
        Diagnostics diagnostics;
        const auto arguments = parseArguments(diagnostics, values);
        EXPECT_TRUE(diagnostics.hasFailure());
        EXPECT_FALSE(arguments->accepted);
    }
}

TEST(ModuleArgumentsTest, RequiresNameForMultipleSourcesAndDependencies) {
    for (const auto& values : std::vector<std::vector<std::string>> {
            {"joyeer", source().string(), source("module_test.cpp").string()},
            {"joyeer", source().string(), "--module-source", "project=" + source("module_test.cpp").string()},
        }) {
        Diagnostics diagnostics;
        const auto arguments = parseArguments(diagnostics, values);
        EXPECT_TRUE(diagnostics.hasFailure());
        EXPECT_FALSE(arguments->accepted);
    }
}

TEST(ModuleArgumentsTest, RejectsMissingAndMalformedModuleOptionValues) {
    for (const auto& values : std::vector<std::vector<std::string>> {
            {"joyeer", "--module-name"},
            {"joyeer", "--module-source"},
            {"joyeer", "--module-name", ""},
            {"joyeer", "--module-name", "app"},
            {"joyeer", "--module-name", "app", "--module-name", "app", source().string()},
            {"joyeer", "--module-name", "--module-source", "project=missing"},
        }) {
        Diagnostics diagnostics;
        const auto arguments = parseArguments(diagnostics, values);
        EXPECT_TRUE(diagnostics.hasFailure());
        EXPECT_FALSE(arguments->accepted);
    }
    for (const auto* name : {"", ".name", "name.", "name..other", "1name", "name-with-dash"}) {
        Diagnostics diagnostics;
        const auto arguments = parseArguments(diagnostics, {
            "joyeer", "--module-name", name, source().string(),
        });
        EXPECT_TRUE(diagnostics.hasFailure()) << name;
        EXPECT_FALSE(arguments->accepted);
    }
    for (const auto* mapping : {"", "=file", "name=", "name", ".name=file", "name..other=file"}) {
        Diagnostics diagnostics;
        const auto arguments = parseArguments(diagnostics, {
            "joyeer", "--module-name", "app", source().string(), "--module-source", mapping,
        });
        EXPECT_TRUE(diagnostics.hasFailure()) << mapping;
        EXPECT_FALSE(arguments->accepted);
    }
}

TEST(ModuleArgumentsTest, RejectsDuplicateFilesWithinAndAcrossCompilationUnits) {
    for (const auto& values : std::vector<std::vector<std::string>> {
            {"joyeer", "--module-name", "app", source().string(), source().string()},
            {"joyeer", "--module-name", "app", source().string(), "--module-source", "dep=" + source().string()},
            {"joyeer", "--module-name", "app", source().string(),
             "--module-source", "dep=" + source("module_test.cpp").string(),
             "--module-source", "dep=" + source("module_test.cpp").string()},
        }) {
        Diagnostics diagnostics;
        const auto arguments = parseArguments(diagnostics, values);
        EXPECT_FALSE(arguments->accepted);
        EXPECT_TRUE(std::any_of(diagnostics.errors.begin(), diagnostics.errors.end(),
                [](const auto& error) {
                    return error.message.find("duplicate source file") != std::string::npos;
                }));
    }
}

TEST(ModuleArgumentsTest, RejectsDependencyUsingRootNameInEitherOptionOrder) {
    for (const bool rootFirst : {true, false}) {
        std::vector<std::string> values {"joyeer", source().string()};
        const std::vector<std::string> root {"--module-name", "app"};
        const std::vector<std::string> dependency {"--module-source", "app=" + source("module_test.cpp").string()};
        const auto& first = rootFirst ? root : dependency;
        const auto& second = rootFirst ? dependency : root;
        values.insert(values.end(), first.begin(), first.end());
        values.insert(values.end(), second.begin(), second.end());
        Diagnostics diagnostics;
        const auto arguments = parseArguments(diagnostics, values);
        EXPECT_TRUE(diagnostics.hasFailure());
        EXPECT_FALSE(arguments->accepted);
    }
}

TEST(ModuleArgumentsTest, RejectsDirectoryAndMissingFileInputs) {
    for (const auto& input : {source().parent_path(), source("absent-unit-test.joyeer")}) {
        for (const bool dependency : {true, false}) {
            Diagnostics diagnostics;
            std::vector<std::string> values {"joyeer", "--module-name", "app"};
            if (dependency) {
                values.insert(values.end(), {source().string(), "--module-source", "dep=" + input.string()});
            } else {
                values.push_back(input.string());
            }
            const auto arguments = parseArguments(diagnostics, values);
            EXPECT_TRUE(diagnostics.hasFailure());
            EXPECT_FALSE(arguments->accepted);
        }
    }
}

TEST(ModuleArgumentsTest, RejectsRemovedDirectoryOptionsWithMigrationHelp) {
    for (const auto* option : {"--module-root", "--module"}) {
        Diagnostics diagnostics;
        const auto arguments = parseArguments(diagnostics, {"joyeer", option, "directory"});
        EXPECT_FALSE(arguments->accepted);
        EXPECT_TRUE(std::any_of(diagnostics.errors.begin(), diagnostics.errors.end(),
                [](const auto& error) {
                    return error.message.find("use --module-name with explicit source files") != std::string::npos;
                }));
    }
}

TEST(ModuleArgumentsTest, ProtectsEverySuppliedSourceFromOutput) {
    Diagnostics diagnostics;
    const auto arguments = parseArguments(diagnostics, {
        "joyeer", "--module-name", "app", source().string(),
        "--module-source", "unused=" + source("module_test.cpp").string(),
        "--emit-llvm", source("module_test.cpp").string(),
    });
    EXPECT_FALSE(arguments->accepted);
    EXPECT_TRUE(std::any_of(diagnostics.errors.begin(), diagnostics.errors.end(),
            [](const auto& error) {
                return error.message.find("must not overwrite") != std::string::npos;
            }));
}

TEST(ModuleArgumentsTest, TerminatesOptionParsingBeforeNamedSourceList) {
    Diagnostics diagnostics;
    const auto arguments = parseArguments(diagnostics, {
        "joyeer", "--module-name", "app", "--", source().string(), source("module_test.cpp").string(),
    });
    EXPECT_FALSE(diagnostics.hasFailure());
    EXPECT_TRUE(arguments->accepted);
    EXPECT_EQ(arguments->sourceFiles.size(), 2u);
}

// spec: 11-annotations.md §11.5
TEST(ModuleArgumentsTest, ParsesTargetTriplesAndNormalizesVersions) {
    struct Case {
        const char* input;
        joyeer::semantic::TargetPlatform platform;
        const char* normalizedPrefix;
    };
    for (const auto& item : {
            Case {"arm64-apple-ios", joyeer::semantic::TargetPlatform::ios, "arm64-apple-ios17.0"},
            Case {"aarch64-apple-ios17", joyeer::semantic::TargetPlatform::ios, "arm64-apple-ios17.0"},
            Case {"arm64-apple-ios16.4", joyeer::semantic::TargetPlatform::ios, "arm64-apple-ios16.4"},
            Case {"arm64-apple-ios-simulator", joyeer::semantic::TargetPlatform::ios, "arm64-apple-ios17.0-simulator"},
            Case {"aarch64-apple-ios18.2-simulator", joyeer::semantic::TargetPlatform::ios, "arm64-apple-ios18.2-simulator"},
            Case {"arm64-apple-macos", joyeer::semantic::TargetPlatform::macos, "arm64-apple-macosx"},
            Case {"arm64-apple-macosx14.0", joyeer::semantic::TargetPlatform::macos, "arm64-apple-macosx14.0"},
            Case {"x86_64-pc-windows-msvc", joyeer::semantic::TargetPlatform::windows, "x86_64-pc-windows-msvc"},
            Case {"aarch64-unknown-linux-gnu", joyeer::semantic::TargetPlatform::linux, "aarch64-unknown-linux-gnu"},
            Case {"x86_64-unknown-linux-musl", joyeer::semantic::TargetPlatform::linux, "x86_64-unknown-linux-musl"},
        }) {
        Diagnostics diagnostics;
        const auto arguments = parseArguments(diagnostics, {
            "joyeer", "--target", item.input, source().string(),
        });
        ASSERT_FALSE(diagnostics.hasFailure()) << item.input;
        EXPECT_TRUE(arguments->accepted) << item.input;
        EXPECT_EQ(arguments->targetPlatform, item.platform) << item.input;
        EXPECT_TRUE(arguments->targetTriple.starts_with(item.normalizedPrefix))
                << item.input << " -> " << arguments->targetTriple;
    }
}

// spec: 11-annotations.md §11.5
TEST(ModuleArgumentsTest, RejectsInvalidDuplicateOrUnsupportedTargets) {
    for (const auto& values : std::vector<std::vector<std::string>> {
            {"joyeer", "--target"},
            {"joyeer", "--target", "-O0", source().string()},
            {"joyeer", "--target", "arm64-apple-darwin", source().string()},
            {"joyeer", "--target", "arm64-apple-ios15.9", source().string()},
            {"joyeer", "--target", "arm64-apple-ios65536", source().string()},
            {"joyeer", "--target", "arm64-apple-ios17.256", source().string()},
            {"joyeer", "--target", "arm64-apple-ios017.0", source().string()},
            {"joyeer", "--target", "arm64-apple-ios17.0.1.2", source().string()},
            {"joyeer", "--target", "arm64-apple-ios0", source().string()},
            {"joyeer", "--target", "arm64-apple-iosabc", source().string()},
            {"joyeer", "--target", "arm64-apple-ios17.", source().string()},
            {"joyeer", "--target", "arm64-apple-ios17.0-macabi", source().string()},
            {"joyeer", "--target", "x86_64-apple-ios17.0", source().string()},
            {"joyeer", "--target", "x86_64-apple-ios17.0-simulator", source().string()},
            {"joyeer", "--target", "arm64-apple-tvos17.0", source().string()},
            {"joyeer", "--target", "arm64-apple-watchos10.0", source().string()},
            {"joyeer", "--target", "arm64-apple-xros1.0", source().string()},
            {"joyeer", "--target", "i386-pc-windows-msvc", source().string()},
            {"joyeer", "--target", "arm64-apple-ios17.0", "--target", "arm64-apple-ios17.0", source().string()},
            {"joyeer", "--target", "arm64-apple-ios17.0", "-o", "app-out", source().string()},
            {"joyeer", "--target", "arm64-apple-ios17.0-simulator", "-o", "app-out", source().string()},
        }) {
        Diagnostics diagnostics;
        const auto arguments = parseArguments(diagnostics, values);
        EXPECT_FALSE(arguments->accepted);
        EXPECT_TRUE(std::any_of(diagnostics.errors.begin(), diagnostics.errors.end(),
                [](const auto& error) { return error.code == "driver.unsupported-target-platform"; }));
    }
}

TEST(ModuleArgumentsTest, AcceptsEmitObjectAndRejectsConflictingOutputModesAndLinkInputs) {
    {
        Diagnostics diagnostics;
        const auto arguments = parseArguments(diagnostics, {
            "joyeer", "--emit-object", "app.o", source().string(),
        });
        ASSERT_FALSE(diagnostics.hasFailure());
        EXPECT_TRUE(arguments->accepted);
        EXPECT_EQ(arguments->outputMode, joyeer::OutputMode::object);
    }
    for (const auto& values : std::vector<std::vector<std::string>> {
            {"joyeer", "-o", "a", "--emit-object", "b.o", source().string()},
            {"joyeer", "--emit-object", "a.o", "--emit-llvm", "b.ll", source().string()},
            {"joyeer", "--emit-object", "a.o", "--emit-object", "b.o", source().string()},
            {"joyeer", "-o", "a", "-o", "b", source().string()},
            {"joyeer", "--module-name", "app", "--runtime-module", "app",
             "--emit-object", "a.o", "--emit-runtime-object", "b.o", source().string()},
            {"joyeer", "--module-name", "app", "--runtime-module", "app",
             "-o", "a", "--emit-runtime-object", "b.o", source().string()},
        }) {
        Diagnostics diagnostics;
        const auto arguments = parseArguments(diagnostics, values);
        EXPECT_FALSE(arguments->accepted);
        EXPECT_TRUE(std::any_of(diagnostics.errors.begin(), diagnostics.errors.end(),
                [](const auto& error) { return error.code == "driver.conflicting-output-modes"; }));
    }
    // `--emit-object` is orthogonal to `--runtime-module` (spec §19.1).
    {
        Diagnostics diagnostics;
        const auto arguments = parseArguments(diagnostics, {
            "joyeer", "--module-name", "app", "--runtime-module", "app",
            "--emit-object", "app.o", source().string(),
        });
        EXPECT_FALSE(diagnostics.hasFailure());
        EXPECT_TRUE(arguments->accepted);
        EXPECT_EQ(arguments->outputMode, joyeer::OutputMode::object);
    }
    for (const auto& values : std::vector<std::vector<std::string>> {
            {"joyeer", "--emit-object", "app.o", "--link-library", source("ir_test.cpp").string(), source().string()},
            {"joyeer", "--emit-object", "app.o", "--link-lib", "foo", source().string()},
            {"joyeer", "--emit-object", "app.o", "--link-path", source().parent_path().string(), source().string()},
        }) {
        Diagnostics diagnostics;
        const auto arguments = parseArguments(diagnostics, values);
        EXPECT_FALSE(arguments->accepted);
        EXPECT_TRUE(std::any_of(diagnostics.errors.begin(), diagnostics.errors.end(),
                [](const auto& error) { return error.code == "driver.native-library-error"; }));
    }
}

TEST(ModuleArgumentsTest, SelectsDebugFormatByTargetRegardlessOfFlagOrder) {
    for (const auto& values : std::vector<std::vector<std::string>> {
            {"joyeer", "-gfull", "--target", "x86_64-pc-windows-msvc", source().string()},
            {"joyeer", "--target", "x86_64-pc-windows-msvc", "-gfull", source().string()},
        }) {
        Diagnostics diagnostics;
        const auto arguments = parseArguments(diagnostics, values);
        ASSERT_FALSE(diagnostics.hasFailure());
        EXPECT_EQ(arguments->debugInfo.format, joyeer::DebugInfoFormat::codeView);
    }
    for (const auto& values : std::vector<std::vector<std::string>> {
            {"joyeer", "-gfull", "--target", "arm64-apple-ios17.0", source().string()},
            {"joyeer", "--target", "arm64-apple-ios17.0", "-gfull", source().string()},
        }) {
        Diagnostics diagnostics;
        const auto arguments = parseArguments(diagnostics, values);
        ASSERT_FALSE(diagnostics.hasFailure());
        EXPECT_EQ(arguments->debugInfo.format, joyeer::DebugInfoFormat::dwarf);
    }
    {
        Diagnostics diagnostics;
        const auto arguments = parseArguments(diagnostics, {
            "joyeer", "-gcodeview", "--target", "arm64-apple-ios17.0", source().string(),
        });
        EXPECT_FALSE(arguments->accepted);
        EXPECT_TRUE(diagnostics.hasFailure());
    }
}

} // namespace
