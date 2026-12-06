#ifndef __joyeer_main_arguments_h__
#define __joyeer_main_arguments_h__

#include "options.h"
#include "compiler/diagnostics/diagnostic.h"

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

struct CommandLineArguments {
    using Ptr = std::shared_ptr<CommandLineArguments>;

    std::filesystem::path executableLocation;
    std::filesystem::path inputfile;
    std::filesystem::path workingDirectory;
    std::filesystem::path outputFile;
    std::string moduleName;
    std::vector<std::filesystem::path> sourceFiles;
    std::vector<joyeer::ModuleSources> modules;
    std::vector<std::string> runtimeModules;
    std::vector<std::string> coreModules;       // --runtime-core-module; also in runtimeModules
    std::vector<std::filesystem::path> nativeLibraries;
    std::vector<joyeer::NativeLinkInput> nativeLinkInputs;
    std::vector<std::filesystem::path> nativeSearchPaths;
    std::filesystem::path sysroot;       // --sysroot; empty means the executable's directory
    bool standardLibrary = true;         // --no-stdlib clears it
    bool printSysroot = false;
    bool reportInstantiations = false;
    bool reportSourceInputs = false;
    std::filesystem::path sourceReceipt;
    bool automaticDebug = false;          // -gauto permits missing macOS native symbol tooling
    bool sanitizeRuntimeObject = false;  // test-only object emission mode

    bool accepted = false;
    joyeer::OutputMode outputMode = joyeer::OutputMode::validate;
    joyeer::OptimizationLevel optimizationLevel = joyeer::OptimizationLevel::O2;
    joyeer::DebugInfoOptions debugInfo;
    joyeer::semantic::TargetPlatform targetPlatform = joyeer::semantic::hostPlatform();
    std::string targetTriple;

    Diagnostics* diagnostics;

    // Narrow arguments use UTF-8 paths, not the Windows active code page.
    CommandLineArguments(Diagnostics* diagnostics, int argc, char** argv);
#if defined(_WIN32)
    // The compiler entry converts each UTF-16 argument strictly once before
    // parsing; malformed surrogate sequences are diagnostics, not replacements.
    CommandLineArguments(Diagnostics* diagnostics, int argc, wchar_t** argv);
#endif
    static void printUsage();

    void parse(std::vector<std::string>& arguments);
    void parseInputFile(const std::string& inputpath);
};

#endif