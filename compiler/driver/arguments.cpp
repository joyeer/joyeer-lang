#include "arguments.h"

#include <algorithm>
#include <cwctype>
#include <iostream>
#include <system_error>
#include <utility>

#if defined(_WIN32)
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#ifndef JOYEER_MACOS_DEPLOYMENT_TARGET
#define JOYEER_MACOS_DEPLOYMENT_TARGET ""
#endif

using joyeer::OutputMode;

namespace {

std::string pathUtf8(const std::filesystem::path& path) {
    const auto encoded = path.u8string();
    return std::string(reinterpret_cast<const char*>(encoded.data()), encoded.size());
}

bool parseUtf8Path(
        Diagnostics* diagnostics,
        const std::string& text,
        std::filesystem::path& result,
        const char* diagnosticCode) {
    if (text.find('\0') != std::string::npos) {
        diagnostics->reportDiagnostic(
                ErrorLevel::failure, diagnosticCode, "path must not contain NUL bytes");
        return false;
    }
    try {
        result = std::filesystem::u8path(text);
        return true;
    } catch (const std::system_error&) {
        // Do not echo invalid encoding into an otherwise UTF-8 diagnostic.
        diagnostics->reportDiagnostic(
                ErrorLevel::failure, diagnosticCode, "path cannot be decoded as UTF-8");
        return false;
    }
}

std::filesystem::path absoluteNormalized(const std::filesystem::path& path) {
    std::error_code error;
    auto result = std::filesystem::weakly_canonical(path, error);
    if (!error) return result.lexically_normal();
    error.clear();
    result = std::filesystem::absolute(path, error);
    if (error) result = path;
    return result.lexically_normal();
}

#if defined(_WIN32)
std::wstring windowsPathKey(const std::filesystem::path& path) {
    auto text = absoluteNormalized(path).native();
    std::replace(text.begin(), text.end(), L'/', L'\\');
    std::wstring result;
    size_t start = 0;
    while (start <= text.size()) {
        const auto end = text.find(L'\\', start);
        auto component = text.substr(
                start,
                end == std::wstring::npos ? text.size() - start : end - start);
        if (!component.empty() && component.back() != L':') {
            while (!component.empty() &&
                   (component.back() == L' ' || component.back() == L'.')) {
                component.pop_back();
            }
        }
        std::transform(
                component.begin(),
                component.end(),
                component.begin(),
                [](wchar_t character) {
                    return static_cast<wchar_t>(std::towlower(character));
                });
        if (start != 0) result.push_back(L'\\');
        result += component;
        if (end == std::wstring::npos) break;
        start = end + 1;
    }
    return result;
}
#endif

bool pathsAlias(
        const std::filesystem::path& left,
        const std::filesystem::path& right) {
    if (left.empty() || right.empty()) return false;
    std::error_code error;
    if (std::filesystem::exists(left, error) && !error) {
        error.clear();
        if (std::filesystem::exists(right, error) && !error) {
            error.clear();
            if (std::filesystem::equivalent(left, right, error) && !error) return true;
        }
    }
#if defined(_WIN32)
    return windowsPathKey(left) == windowsPathKey(right);
#else
    return absoluteNormalized(left) == absoluteNormalized(right);
#endif
}

std::filesystem::path pdbPathFor(const std::filesystem::path& output) {
    auto pdb = output;
    pdb.replace_extension(".pdb");
    return pdb;
}

} // namespace

CommandLineArguments::CommandLineArguments(
        Diagnostics* diagnostics,
        int argc,
        char** argv):
        diagnostics(diagnostics) {
    std::vector<std::string> arguments;
    for (int index = 0; index < argc; ++index) {
        arguments.emplace_back(argv[index]);
    }
    parse(arguments);
}

#if defined(_WIN32)
CommandLineArguments::CommandLineArguments(
        Diagnostics* diagnostics,
        int argc,
        wchar_t** argv):
        diagnostics(diagnostics) {
    std::vector<std::string> arguments;
    if (argc > 0 && argv != nullptr) {
        arguments.reserve(static_cast<size_t>(argc));
        for (int index = 0; index < argc; ++index) {
            const char* code = "source-file.read-failed";
            if (!arguments.empty()) {
                if (arguments.back() == "-o" || arguments.back() == "--emit-llvm" ||
                    arguments.back() == "--emit-object" || arguments.back() == "--emit-runtime-object" ||
                    arguments.back() == "--emit-asan-runtime-object") {
                    code = "driver.output-file-error";
                } else if (arguments.back() == "--module-source") {
                    code = "module.read-source";
                }
            }
            const int count = argv[index] == nullptr ? 0 : WideCharToMultiByte(
                    CP_UTF8, WC_ERR_INVALID_CHARS, argv[index], -1,
                    nullptr, 0, nullptr, nullptr);
            if (count == 0) {
                diagnostics->reportDiagnostic(
                        ErrorLevel::failure, code,
                        "invalid Windows command line argument encoding at argument " +
                        std::to_string(index));
                return;
            }
            std::string text(static_cast<size_t>(count), '\0');
            if (WideCharToMultiByte(
                    CP_UTF8, WC_ERR_INVALID_CHARS, argv[index], -1,
                    text.data(), count, nullptr, nullptr) != count) {
                diagnostics->reportDiagnostic(
                        ErrorLevel::failure, code,
                        "cannot convert Windows command line argument " + std::to_string(index));
                return;
            }
            text.pop_back(); // Exclude the terminator; preserve an empty argument.
            arguments.push_back(std::move(text));
        }
    }
    parse(arguments);
}
#endif

void CommandLineArguments::parse(std::vector<std::string>& arguments) {
    if (arguments.empty()) {
        diagnostics->reportError(ErrorLevel::failure, "missing compiler arguments");
        return;
    }
    auto iterator = arguments.begin();
    if (!parseUtf8Path(diagnostics, *iterator, executableLocation, "source-file.read-failed")) {
        return;
    }
    bool parseOptions = true;
    bool moduleNameProvided = false;
    bool outputModeProvided = false;
    bool targetProvided = false;
    bool debugFormatExplicit = false;
    std::optional<joyeer::ParsedTarget> parsedTarget;

    iterator++;
    for (; iterator != arguments.end(); ++iterator) {
        if (parseOptions && *iterator == "--") {
            parseOptions = false;
        } else if (parseOptions && *iterator == "-O0") {
            optimizationLevel = joyeer::OptimizationLevel::O0;
        } else if (parseOptions && *iterator == "-O1") {
            optimizationLevel = joyeer::OptimizationLevel::O1;
        } else if (parseOptions && *iterator == "-O2") {
            optimizationLevel = joyeer::OptimizationLevel::O2;
        } else if (parseOptions && *iterator == "-O3") {
            optimizationLevel = joyeer::OptimizationLevel::O3;
        } else if (parseOptions && iterator->starts_with("-O")) {
            diagnostics->reportError(
                    ErrorLevel::failure,
                    "unsupported optimization level '%s'; expected -O0, -O1, -O2, or -O3",
                    iterator->c_str());
        } else if (parseOptions && *iterator == "-g0") {
            automaticDebug = false;
            debugInfo.emitLineTables = false;
            debugInfo.emitVariables = false;
        } else if (parseOptions && (*iterator == "-g" || *iterator == "-gline-tables-only")) {
            automaticDebug = false;
            debugInfo.emitLineTables = true;
            debugInfo.emitVariables = false;
        } else if (parseOptions && (*iterator == "-gfull" || *iterator == "-gauto")) {
            automaticDebug = *iterator == "-gauto";
            debugInfo.emitLineTables = true;
            debugInfo.emitVariables = true;
        } else if (parseOptions && *iterator == "-gdwarf") {
            automaticDebug = false;
            debugFormatExplicit = true;
            debugInfo.emitLineTables = true;
            debugInfo.format = joyeer::DebugInfoFormat::dwarf;
        } else if (parseOptions && *iterator == "-gcodeview") {
            automaticDebug = false;
            debugFormatExplicit = true;
            debugInfo.emitLineTables = true;
            debugInfo.format = joyeer::DebugInfoFormat::codeView;
        } else if (parseOptions && iterator->starts_with("-g")) {
            diagnostics->reportError(
                    ErrorLevel::failure,
                    "unsupported debug option '%s'; expected -g0, -g, -gline-tables-only, -gfull, -gauto, -gdwarf, or -gcodeview",
                    iterator->c_str());
        } else if (parseOptions && (*iterator == "--module-root" || *iterator == "--module")) {
            diagnostics->reportError(
                    ErrorLevel::failure,
                    "%s directory inputs are no longer supported; use --module-name with explicit source files and --module-source name=file",
                    iterator->c_str());
            if (iterator + 1 != arguments.end() && !(iterator + 1)->starts_with('-')) ++iterator;
        } else if (parseOptions && (*iterator == "--module-name" || *iterator == "--module-source")) {
            const auto option = *iterator;
            ++iterator;
            if (iterator == arguments.end()) {
                diagnostics->reportError(ErrorLevel::failure, "%s requires a value", option.c_str());
                break;
            }
            if (iterator->empty() || iterator->starts_with('-')) {
                diagnostics->reportError(ErrorLevel::failure, "%s requires a value", option.c_str());
                if (!iterator->empty()) --iterator;
                continue;
            }
            if (option == "--module-name") {
                if (moduleNameProvided) {
                    diagnostics->reportError(ErrorLevel::failure, "--module-name may only be specified once");
                } else if (!joyeer::isModuleName(*iterator)) {
                    diagnostics->reportError(ErrorLevel::failure, "invalid logical module name '%s'", iterator->c_str());
                } else {
                    moduleName = *iterator;
                }
                moduleNameProvided = true;
            } else {
                const auto separator = iterator->find('=');
                const auto name = iterator->substr(0, separator);
                if (separator == std::string::npos || separator + 1 == iterator->size() ||
                    !joyeer::isModuleName(name)) {
                    diagnostics->reportError(
                            ErrorLevel::failure,
                            "--module-source requires a logical.dotted.name=file mapping");
                } else {
                    std::filesystem::path decoded;
                    if (!parseUtf8Path(
                            diagnostics, iterator->substr(separator + 1), decoded,
                            "module.read-source")) continue;
                    const auto file = absoluteNormalized(decoded);
                    const auto found = std::find_if(modules.begin(), modules.end(),
                            [&](const auto& module) { return module.name == name; });
                    if (found == modules.end()) {
                        modules.push_back({name, {file}});
                    } else {
                        found->files.push_back(file);
                    }
                }
            }
        } else if (parseOptions && *iterator == "--link-library") {
            ++iterator;
            if (iterator == arguments.end()) {
                diagnostics->reportDiagnostic(ErrorLevel::failure, "driver.native-library-error",
                        "--link-library requires a native library file path");
                break;
            }
            if (iterator->empty() || iterator->starts_with('-')) {
                diagnostics->reportDiagnostic(ErrorLevel::failure, "driver.native-library-error",
                        "--link-library requires a nonempty file path, not an option");
                if (!iterator->empty()) --iterator;
                continue;
            }
            std::filesystem::path path;
            if (parseUtf8Path(diagnostics, *iterator, path, "driver.native-library-error")) {
                path = absoluteNormalized(path);
                nativeLibraries.push_back(path);
                nativeLinkInputs.emplace_back(std::move(path));
            }
        } else if (parseOptions && (*iterator == "--link-lib" || *iterator == "--link-path")) {
            const auto option = *iterator++;
            if (iterator == arguments.end() || iterator->empty() || iterator->starts_with('-')) {
                diagnostics->reportDiagnostic(ErrorLevel::failure, "driver.native-library-error",
                        option + " requires a nonempty value, not an option");
                if (iterator == arguments.end()) break;
                if (!iterator->empty()) --iterator;
                continue;
            }
            if (option == "--link-lib") {
                if (!joyeer::isNativeLibraryName(*iterator)) {
                    diagnostics->reportDiagnostic(ErrorLevel::failure, "driver.native-library-error",
                            "--link-lib requires a logical name starting with an ASCII letter or digit");
                } else {
                    nativeLinkInputs.emplace_back(*iterator);
                }
            } else {
                std::filesystem::path path;
                if (parseUtf8Path(diagnostics, *iterator, path, "driver.native-library-error")) {
                    nativeSearchPaths.push_back(absoluteNormalized(path));
                }
            }
        } else if (parseOptions && *iterator == "--print-sysroot") {
            printSysroot = true;
        } else if (parseOptions && *iterator == "--no-stdlib") {
            standardLibrary = false;
        } else if (parseOptions && *iterator == "--report-instantiations") {
            reportInstantiations = true;
        } else if (parseOptions && *iterator == "--report-source-inputs") {
            reportSourceInputs = true;
        } else if (parseOptions && *iterator == "--source-receipt") {
            ++iterator;
            if (iterator == arguments.end() || iterator->empty() || iterator->starts_with('-')) {
                diagnostics->reportDiagnostic(ErrorLevel::failure, "driver.source-report-write-failed",
                        "--source-receipt requires an unused local output path");
                if (iterator == arguments.end()) break;
                --iterator;
                continue;
            }
            if (!sourceReceipt.empty()) {
                diagnostics->reportDiagnostic(ErrorLevel::failure, "driver.conflicting-reports",
                        "--source-receipt may be specified only once");
            } else {
                parseUtf8Path(diagnostics, *iterator, sourceReceipt, "driver.source-report-write-failed");
            }
        } else if (parseOptions && *iterator == "--sysroot") {
            ++iterator;
            if (iterator == arguments.end() || iterator->empty() || iterator->starts_with('-')) {
                diagnostics->reportDiagnostic(ErrorLevel::failure, "driver.sysroot-error",
                        "--sysroot requires a toolchain root directory");
                if (iterator == arguments.end()) break;
                if (!iterator->empty()) --iterator;
                continue;
            }
            std::filesystem::path path;
            if (parseUtf8Path(diagnostics, *iterator, path, "driver.sysroot-error")) {
                sysroot = absoluteNormalized(path);
            }
        } else if (parseOptions && *iterator == "--runtime-module") {
            ++iterator;
            if (iterator == arguments.end()) {
                diagnostics->reportDiagnostic(ErrorLevel::failure, "module.invalid-runtime-context",
                        "--runtime-module requires an explicit logical module name");
                break;
            }
            if (!joyeer::isModuleName(*iterator) ||
                std::find(runtimeModules.begin(), runtimeModules.end(), *iterator) != runtimeModules.end()) {
                diagnostics->reportDiagnostic(ErrorLevel::failure, "module.invalid-runtime-context",
                        "--runtime-module requires a valid, nonduplicate logical module name");
            } else {
                runtimeModules.push_back(*iterator);
            }
        } else if (parseOptions && *iterator == "--runtime-core-module") {
            // A core unit is a runtime unit that may use only scalars (spec 19.4.6).
            ++iterator;
            if (iterator == arguments.end()) {
                diagnostics->reportDiagnostic(ErrorLevel::failure, "module.invalid-runtime-context",
                        "--runtime-core-module requires an explicit logical module name");
                break;
            }
            if (!joyeer::isModuleName(*iterator) ||
                std::find(coreModules.begin(), coreModules.end(), *iterator) != coreModules.end()) {
                diagnostics->reportDiagnostic(ErrorLevel::failure, "module.invalid-runtime-context",
                        "--runtime-core-module requires a valid, nonduplicate logical module name");
            } else {
                coreModules.push_back(*iterator);
                if (std::find(runtimeModules.begin(), runtimeModules.end(), *iterator) == runtimeModules.end()) {
                    runtimeModules.push_back(*iterator);
                }
            }
        } else if (parseOptions && *iterator == "--target") {
            ++iterator;
            if (iterator == arguments.end() || iterator->empty() || iterator->starts_with('-')) {
                diagnostics->reportDiagnostic(ErrorLevel::failure, "driver.unsupported-target-platform",
                        "--target requires a target triple (for example arm64-apple-ios17.0 or arm64-apple-ios17.0-simulator)");
                if (iterator == arguments.end()) break;
                if (!iterator->empty()) --iterator;
                continue;
            }
            if (targetProvided) {
                diagnostics->reportDiagnostic(ErrorLevel::failure, "driver.unsupported-target-platform",
                        "--target may only be specified once");
                continue;
            }
            targetProvided = true;
            const auto parsed = joyeer::parseTargetTriple(*iterator, JOYEER_MACOS_DEPLOYMENT_TARGET);
            if (!parsed.has_value()) {
                diagnostics->reportDiagnostic(ErrorLevel::failure, "driver.unsupported-target-platform",
                        "unsupported or malformed target triple '" + *iterator +
                        "'; expected e.g. arm64-apple-macos, arm64-apple-ios17.0, arm64-apple-ios17.0-simulator "
                        "(iOS >= 16.0), x86_64-pc-windows-msvc, or aarch64-unknown-linux-gnu");
            } else {
                parsedTarget = *parsed;
                targetPlatform = parsed->platform;
                targetTriple = parsed->normalizedTriple;
            }
        } else if (parseOptions && (*iterator == "--emit-llvm" || *iterator == "-o" ||
                                   *iterator == "--emit-object" ||
                                   *iterator == "--emit-runtime-object" ||
                                   *iterator == "--emit-asan-runtime-object")) {
            const auto option = *iterator;
            ++iterator;
            if (iterator == arguments.end()) {
                diagnostics->reportError(
                        ErrorLevel::failure,
                        "%s requires an output path",
                        option.c_str());
                break;
            }
            if (iterator->starts_with('-')) {
                diagnostics->reportError(
                        ErrorLevel::failure,
                        "%s requires an output path, found option '%s'",
                        option.c_str(),
                        iterator->c_str());
                --iterator;
                continue;
            }
            if (outputModeProvided) {
                diagnostics->reportDiagnostic(ErrorLevel::failure, "driver.conflicting-output-modes",
                        "conflicting output options; specify at most one of -o, --emit-llvm, --emit-object, --emit-runtime-object, or --emit-asan-runtime-object");
                continue;
            }
            outputModeProvided = true;
            sanitizeRuntimeObject = option == "--emit-asan-runtime-object";
#if !defined(JOYEER_SANITIZE_RUNTIME)
            if (sanitizeRuntimeObject) {
                diagnostics->reportDiagnostic(ErrorLevel::failure, "driver.runtime-sanitizer-unavailable",
                        "--emit-asan-runtime-object requires a JOYEER_SANITIZE_RUNTIME test build");
            }
#endif
            outputMode = option == "--emit-llvm"
                    ? OutputMode::llvmIR
                    : option == "--emit-object"
                            ? OutputMode::object
                            : option == "--emit-runtime-object" || sanitizeRuntimeObject
                                    ? OutputMode::runtimeObject
                                    : OutputMode::executable;
            if (iterator->empty()) {
                diagnostics->reportDiagnostic(
                        ErrorLevel::failure, "driver.output-file-error",
                        option + " requires a nonempty output path");
            } else {
                parseUtf8Path(diagnostics, *iterator, outputFile, "driver.output-file-error");
            }
        } else if (parseOptions && iterator->starts_with('-')) {
            diagnostics->reportError(
                    ErrorLevel::failure,
                    "unknown option '%s'",
                    iterator->c_str());
        } else {
            parseInputFile(*iterator);
        }
    }

    if ((reportSourceInputs && (printSysroot || reportInstantiations || !sourceReceipt.empty())) ||
            (!sourceReceipt.empty() && printSysroot)) {
        diagnostics->reportDiagnostic(ErrorLevel::failure, "driver.conflicting-reports",
                "conflicting compiler source report options");
    }
    if (printSysroot) {
        accepted = !diagnostics->hasFailure();
        return;
    }

    if (moduleName.empty()) {
        if (!modules.empty()) {
            diagnostics->reportError(ErrorLevel::failure, "--module-source requires --module-name");
        }
        if (sourceFiles.size() > 1) {
            diagnostics->reportError(ErrorLevel::failure, "multiple input files require --module-name");
        }
        if (!sourceFiles.empty()) {
            inputfile = sourceFiles.front();
            workingDirectory = inputfile.parent_path();
        }
    } else {
        std::error_code error;
        workingDirectory = std::filesystem::current_path(error);
        if (error) {
            diagnostics->reportError(
                    ErrorLevel::failure, "cannot determine compiler working directory: %s",
                    error.message().c_str());
        }
        if (sourceFiles.empty()) {
            diagnostics->reportError(ErrorLevel::failure, "--module-name requires at least one source file");
        }
    }
    if (sourceFiles.empty() && moduleName.empty() && !diagnostics->hasFailure()) {
        diagnostics->reportError(ErrorLevel::failure, Diagnostics::errorNoSuchFileOrDirectory);
    }
    auto inputs = sourceFiles;
    for (const auto& module : modules) {
        if (module.name == moduleName) {
            diagnostics->reportError(
                    ErrorLevel::failure, "dependency module '%s' conflicts with the root module", module.name.c_str());
        }
        inputs.insert(inputs.end(), module.files.begin(), module.files.end());
    }
    for (const auto& name : runtimeModules) {
        if (moduleName.empty() || (name != moduleName &&
            std::none_of(modules.begin(), modules.end(),
                         [&](const auto& module) { return module.name == name; }))) {
            diagnostics->reportDiagnostic(ErrorLevel::failure, "module.invalid-runtime-context",
                    "runtime context must select an explicitly supplied named module: '" + name + "'");
        }
    }
    if (outputMode == OutputMode::runtimeObject &&
        (moduleName.empty() || std::find(runtimeModules.begin(), runtimeModules.end(), moduleName) ==
                                      runtimeModules.end())) {
        diagnostics->reportDiagnostic(ErrorLevel::failure, "module.invalid-runtime-context",
                "runtime object output requires the named root in --runtime-module");
    }
    if (sanitizeRuntimeObject &&
        std::find(coreModules.begin(), coreModules.end(), moduleName) == coreModules.end()) {
        diagnostics->reportDiagnostic(ErrorLevel::failure, "module.invalid-runtime-context",
                "--emit-asan-runtime-object requires the named root in --runtime-core-module");
    }
    for (const auto& library : nativeLibraries) {
        std::error_code error;
        if (!std::filesystem::is_regular_file(library, error) || error) {
            diagnostics->reportDiagnostic(ErrorLevel::failure, "driver.native-library-error",
                    "native library must be a regular file: '" + pathUtf8(library) + "'");
        }
    }
    if (parsedTarget.has_value()) {
        if (outputMode == OutputMode::executable && !joyeer::isHostTarget(*parsedTarget)) {
            diagnostics->reportDiagnostic(ErrorLevel::failure, "driver.unsupported-target-platform",
                    "executable linking (-o) is supported only for the host target; use --emit-object for '" +
                    parsedTarget->normalizedTriple + "'");
        } else if (outputMode != OutputMode::validate && !joyeer::supportsCodeGeneration(*parsedTarget)) {
            diagnostics->reportDiagnostic(ErrorLevel::failure, "driver.unsupported-target-platform",
                    "code generation for target '" + parsedTarget->normalizedTriple +
                    "' is not supported on this host");
        }
    }
    if (!debugFormatExplicit) {
        debugInfo.format = joyeer::defaultDebugInfoFormat(targetPlatform);
    }
    if (outputMode == OutputMode::object && !nativeLibraries.empty()) {
        diagnostics->reportDiagnostic(ErrorLevel::failure, "driver.native-library-error",
                "--link-library is not supported with --emit-object");
    }
    if (outputMode != OutputMode::executable &&
        (!nativeSearchPaths.empty() || std::any_of(nativeLinkInputs.begin(), nativeLinkInputs.end(),
                [](const auto& input) { return std::holds_alternative<std::string>(input); }))) {
        diagnostics->reportDiagnostic(ErrorLevel::failure, "driver.native-library-error",
                "--link-lib and --link-path require executable output (-o)");
    }
    for (const auto& directory : nativeSearchPaths) {
        std::error_code error;
        if (!std::filesystem::is_directory(directory, error) || error) {
            diagnostics->reportDiagnostic(ErrorLevel::failure, "driver.native-library-error",
                    "native search path must be a directory: '" + pathUtf8(directory) + "'");
        }
    }
    for (size_t index = 0; index < inputs.size(); ++index) {
        std::error_code error;
        if (!moduleName.empty() && !std::filesystem::is_regular_file(inputs[index], error)) {
            diagnostics->reportDiagnostic(
                    ErrorLevel::failure, "module.read-source",
                    "module input must be a regular source file: '" + pathUtf8(inputs[index]) + "'" +
                    (error ? ": " + error.message() : ""));
        } else if (moduleName.empty() && !std::filesystem::exists(inputs[index], error)) {
            diagnostics->reportDiagnostic(
                    ErrorLevel::failure, "source-file.read-failed",
                    std::string(Diagnostics::errorNoSuchFileOrDirectory) + " '" +
                    pathUtf8(inputs[index]) + "'" + (error ? ": " + error.message() : ""));
        }
        if (std::any_of(inputs.begin(), inputs.begin() + index,
                [&](const auto& earlier) { return pathsAlias(earlier, inputs[index]); })) {
            diagnostics->reportDiagnostic(
                    ErrorLevel::failure, "module.duplicate-source",
                    "duplicate source file: '" + pathUtf8(inputs[index]) + "'");
        }
    }

    if (debugInfo.emitLineTables && debugInfo.format == joyeer::DebugInfoFormat::codeView &&
        targetPlatform != joyeer::semantic::TargetPlatform::windows) {
        diagnostics->reportDiagnostic(
                ErrorLevel::failure,
                "driver.unsupported-debug-format",
                "-gcodeview is supported only for Windows targets; use -gdwarf, -g, or -gfull, or select a Windows --target");
    }

    inputs.insert(inputs.end(), nativeLibraries.begin(), nativeLibraries.end());
    if (!sourceReceipt.empty() && outputMode != OutputMode::validate &&
        (pathsAlias(sourceReceipt, outputFile)
#if defined(_WIN32)
         || (outputMode == OutputMode::executable && pathsAlias(sourceReceipt, pdbPathFor(outputFile)))
#endif
        )) {
        diagnostics->reportDiagnostic(ErrorLevel::failure, "driver.source-report-write-failed",
                "the source receipt must not name a compiler output or its sibling PDB");
    }
    if (outputMode != OutputMode::validate) {
        for (const auto& input : inputs) {
            if (pathsAlias(input, outputFile)) {
                diagnostics->reportError(
                        ErrorLevel::failure,
                        "output path must not overwrite the input file");
            }
#if defined(_WIN32)
            if (outputMode == OutputMode::executable && pathsAlias(input, pdbPathFor(outputFile))) {
                diagnostics->reportError(
                        ErrorLevel::failure,
                        "sibling PDB cleanup path must not overwrite the input file");
            }
#endif
        }
    }
#if defined(_WIN32)
    if (outputMode != OutputMode::validate &&
        outputFile.filename().native().find(L':') != std::wstring::npos) {
        diagnostics->reportError(
                ErrorLevel::failure,
                "output paths must not use Windows alternate data streams");
    }
#endif

    if (moduleName.empty()) sourceFiles.clear();
    accepted = (!inputfile.empty() || !sourceFiles.empty()) && !diagnostics->hasFailure();
}

void CommandLineArguments::printUsage() {
    std::cout << "Module usage: joyeer --module-name <name> <source>... [--module-source <name=file>]... [output options]" << std::endl;
    std::cout << "Usage: joyeer [-O0|-O1|-O2|-O3] [-g0|-g|-gline-tables-only|-gfull|-gauto|-gdwarf|-gcodeview] [--emit-llvm <file>|-o <file>] <inputfile>" << std::endl;
    std::cout << "  --emit-llvm <file>  write textual LLVM IR" << std::endl;
    std::cout << "  --emit-object <file> write a relocatable native object file without linking" << std::endl;
    std::cout << "  --target <triple>   select target triple (e.g. arm64-apple-ios17.0, arm64-apple-ios17.0-simulator)" << std::endl;
    std::cout << "  -o <file>           write a native executable" << std::endl;
    std::cout << "  --module-name <name> name the root compilation unit of explicit source files" << std::endl;
    std::cout << "  --module-source <name=file> add a file to a dependency module (repeatable)" << std::endl;
    std::cout << "  --runtime-module <name> authorize one explicit unit for internal runtime bindings (repeatable)" << std::endl;
    std::cout << "  --link-library <file> link an explicit native library in supplied order (repeatable)" << std::endl;
    std::cout << "  --link-lib <name> link a native library by logical name (repeatable, requires -o)" << std::endl;
    std::cout << "  --link-path <dir> search a native library directory (repeatable, requires -o)" << std::endl;
    std::cout << "  --sysroot <dir>      toolchain root whose lib/ holds the standard modules (default: the compiler's directory)" << std::endl;
    std::cout << "  --print-sysroot      print the toolchain root and exit" << std::endl;
    std::cout << "  --no-stdlib          do not resolve imports from the toolchain's standard modules" << std::endl;
    std::cout << "  --report-instantiations print generic instances, their requiring calls and unoptimized IR sizes" << std::endl;
    std::cout << "  --report-source-inputs print the actual on-disk source paths and bytes used by this compilation" << std::endl;
#if defined(__linux__)
    std::cout << "  --source-receipt <file> exclusively write the source input report to a new local file" << std::endl;
#endif
    std::cout << "  --emit-runtime-object <file> write an internal runtime object without startup or linking" << std::endl;
#if defined(JOYEER_SANITIZE_RUNTIME)
    std::cout << "  --emit-asan-runtime-object <file> write an AddressSanitizer runtime core object for a test harness" << std::endl;
#endif
    std::cout << "  -O0|-O1|-O2|-O3    native optimization level (default: -O2)" << std::endl;
    std::cout << "  -g0                  disable debug line tables (default)" << std::endl;
    std::cout << "  -g|-gline-tables-only emit source line tables using the platform format" << std::endl;
    std::cout << "  -gfull               emit line tables plus source variables and physical types" << std::endl;
    std::cout << "  -gauto               like -gfull, but permit macOS native output without dsymutil" << std::endl;
    std::cout << "  -gdwarf              emit DWARF 4 line tables" << std::endl;
    std::cout << "  -gcodeview           emit Windows CodeView line tables" << std::endl;
}

void CommandLineArguments::parseInputFile(const std::string& inputpath) {
    if (inputpath.empty()) {
        diagnostics->reportError(ErrorLevel::failure, "source file path must not be empty");
        return;
    }
    std::filesystem::path decoded;
    if (parseUtf8Path(diagnostics, inputpath, decoded, "source-file.read-failed")) {
        sourceFiles.push_back(absoluteNormalized(decoded));
    }
}
