#include "driver.h"
#include "compiler/codegen/linker.h"
#include "toolchain.h"
#include "compiler/ir/ir.h"

#include <filesystem>

#if defined(_WIN32)
#define NOMINMAX
#include <windows.h>
#elif defined(__APPLE__)
#include <fcntl.h>
#include <mach-o/dyld.h>
#include <unistd.h>
#elif defined(__linux__)
#include <fcntl.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <array>
#include <cerrno>
#include <iostream>
#include <map>
#include <sstream>
#include <tuple>
#include <vector>

#ifndef JOYEER_RUNTIME_PATH
#define JOYEER_RUNTIME_PATH ""
#endif

#ifndef JOYEER_SDK_ROOT_PATH
#define JOYEER_SDK_ROOT_PATH ""
#endif

#ifndef JOYEER_SDK_VERSION
#define JOYEER_SDK_VERSION ""
#endif

#ifndef JOYEER_MACOS_DEPLOYMENT_TARGET
#define JOYEER_MACOS_DEPLOYMENT_TARGET ""
#endif

#ifndef JOYEER_DSYMUTIL_EXECUTABLE_PATH
#define JOYEER_DSYMUTIL_EXECUTABLE_PATH ""
#endif

namespace {

std::filesystem::path runtimePath() {
    const auto configuredPath = std::filesystem::u8path(JOYEER_RUNTIME_PATH);
    if (configuredPath.is_relative()) {
        const auto directory = joyeer::executableDirectory();
        if (!directory.empty()) return directory / configuredPath;
    }
    return configuredPath;
}

std::filesystem::path debugSymbolTool() {
    return std::filesystem::u8path(JOYEER_DSYMUTIL_EXECUTABLE_PATH);
}

joyeer::DebugInfoOptions effectiveDebugInfo(const CommandLineArguments& arguments) {
    auto options = arguments.debugInfo;
#if defined(__APPLE__)
    if (arguments.automaticDebug && arguments.outputMode == joyeer::OutputMode::executable) {
        const auto tool = debugSymbolTool();
        std::error_code error;
        if (tool.empty() ||
            std::filesystem::status(tool, error).type() == std::filesystem::file_type::not_found) {
            options.emitLineTables = false;
            options.emitVariables = false;
        }
    }
#endif
    return options;
}

void writeHex(std::ostream& output, std::string_view bytes) {
    constexpr char digits[] = "0123456789abcdef";
    std::array<char, 8192> block;
    size_t used = 0;
    for (const unsigned char value : bytes) {
        block[used++] = digits[value >> 4];
        block[used++] = digits[value & 15];
        if (used == block.size()) {
            output.write(block.data(), used);
            used = 0;
        }
    }
    output.write(block.data(), used);
}

bool printSourceInputs(const CompilerService& compiler, Diagnostics& diagnostics) {
    std::cout << "joyeer-source-inputs 1\n";
    for (const auto& source : compiler.parsedSources()) {
        const auto path = source->getAbstractPath().generic_u8string();
        writeHex(std::cout, {reinterpret_cast<const char*>(path.data()), path.size()});
        std::cout.put(' ');
        writeHex(std::cout, source->content);
        std::cout.put('\n');
    }
    std::cout.flush();
    if (std::cout) return true;
    diagnostics.reportDiagnostic(ErrorLevel::failure, "driver.source-report-write-failed",
                                 "cannot write the source input report to standard output");
    return false;
}

bool writeSourceReceipt(const CompilerService& compiler, const std::filesystem::path& path,
        Diagnostics& diagnostics) {
    const auto fail = [&]() {
        diagnostics.reportDiagnostic(ErrorLevel::failure, "driver.source-report-write-failed",
                                     "cannot write the source input receipt to a fresh local file");
        return false;
    };
#if defined(_WIN32)
    std::error_code error;
    const auto name = std::filesystem::absolute(path, error).lexically_normal().make_preferred().native();
    if (error || name.size() < 4 || name[1] != L':' || name[2] != L'\\' ||
        name.find(L':', 2) != std::wstring::npos) {
        return fail();
    }
    // Extended DOS paths preserve the literal leaf and bypass device aliases.
    const auto literal = L"\\\\?\\" + name;
    const auto file = CreateFileW(literal.c_str(), GENERIC_WRITE, 0, nullptr,
            CREATE_NEW, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file == INVALID_HANDLE_VALUE) return fail();
#else
#if defined(__APPLE__)
    constexpr int noFollow = O_NOFOLLOW_ANY;
#else
    constexpr int noFollow = O_NOFOLLOW;
#endif
    const int file = open(path.c_str(), O_WRONLY | O_CLOEXEC | O_CREAT | O_EXCL | noFollow, 0600);
    if (file < 0) return fail();
#endif
    const auto writeAll = [file](const char* data, size_t size) {
        while (size != 0) {
#if defined(_WIN32)
            DWORD sent = 0;
            if (!WriteFile(file, data, static_cast<DWORD>(std::min<size_t>(size, 65536)), &sent, nullptr)) return false;
#else
            const auto sent = write(file, data, size);
            if (sent < 0 && errno == EINTR) continue;
#endif
            if (sent <= 0) return false;
            data += sent;
            size -= static_cast<size_t>(sent);
        }
        return true;
    };
    const auto text = [&](std::string_view bytes) { return writeAll(bytes.data(), bytes.size()); };
    bool good = text("joyeer-source-files 1\n");
    for (const auto& source : compiler.parsedSources()) {
        if (!good) break;
        const auto name = source->getAbstractPath().generic_u8string();
        const auto line = std::to_string(name.size()) + ":" + std::to_string(source->content.size()) + "\n";
        good = text(line) && writeAll(reinterpret_cast<const char*>(name.data()), name.size()) &&
                text(source->content);
    }
#if defined(_WIN32)
    if (!CloseHandle(file) || !good) return fail();
#else
    if (close(file) != 0 || !good) return fail();
#endif
    return true;
}

bool printInstantiationReport(
        const SourceFile& source,
        const std::filesystem::path& workingDirectory,
        Diagnostics& diagnostics) {
    if (source.typeCheckedModel == nullptr || source.joyeerIR == nullptr) {
        diagnostics.reportDiagnostic(ErrorLevel::failure, "driver.missing-source-result",
                                     "compiler produced no generic instantiation data");
        return false;
    }
    const auto& model = *source.typeCheckedModel;
    const auto& module = *source.joyeerIR;
    std::map<std::pair<joyeer::semantic::SymbolId, std::string>, size_t> sizes;
    for (const auto& function : module.functions) {
        if (!function.symbol.has_value() || model.genericParameters(*function.symbol) == nullptr) continue;
        size_t size = 0;
        for (const auto& block : function.blocks) size += block.instructions.size();
        if (!sizes.emplace(std::pair { *function.symbol, function.name }, size).second) {
            diagnostics.reportDiagnostic(ErrorLevel::failure, "driver.invalid-instantiation-report",
                                         "generic instances have indistinguishable display names");
            return false;
        }
    }
    struct Entry {
        const joyeer::typing::Instance* instance;
        std::string function;
        std::vector<std::string> arguments;
    };
    std::vector<Entry> entries;
    for (const auto& instance : model.instances()) {
        Entry entry { &instance, model.functionDisplayName(instance.function), {} };
        for (const auto argument : instance.arguments) {
            entry.arguments.push_back(model.types().displayName(argument, true));
        }
        entries.push_back(std::move(entry));
    }
    std::sort(entries.begin(), entries.end(), [](const auto& left, const auto& right) {
        return std::tie(left.function, left.arguments) < std::tie(right.function, right.arguments);
    });
    std::ostringstream report;
    for (const auto& entry : entries) {
        const auto& instance = *entry.instance;
        const auto size = sizes.find({ instance.function, instance.name });
        const auto* file = module.sourceFile(instance.requiredAt.sourceId);
        if (size == sizes.end() || file == nullptr) {
            diagnostics.reportDiagnostic(ErrorLevel::failure, "driver.invalid-instantiation-report",
                                         "generic instance has no lowered function or requiring source file");
            return false;
        }
        const auto requirer = instance.requiredBy.has_value()
                ? model.instances()[*instance.requiredBy].name
                : instance.requiredByFunction.has_value()
                    ? model.functionDisplayName(*instance.requiredByFunction) : "<default argument>";
        auto path = std::filesystem::u8path(file->directory) / std::filesystem::u8path(file->fileName);
        const auto relative = path.lexically_relative(workingDirectory);
        if (!relative.empty()) path = relative;
        const auto encoded = path.generic_u8string();
        const auto line = std::upper_bound(file->lineStarts.begin(), file->lineStarts.end(),
                                          instance.requiredAt.offset) - file->lineStarts.begin();
        report << instance.name << " | required by " << requirer << " at "
               << std::string(reinterpret_cast<const char*>(encoded.data()), encoded.size())
               << ':' << line << " | " << size->second << " IR instructions\n";
    }
    // Instances of generic structs and enums are listed after the functions (decision 0022).
    std::vector<std::string> typeLines;
    for (const auto& structure : module.structures) {
        if (model.genericParameters(structure.symbol) == nullptr) continue;
        typeLines.push_back(structure.name + " | struct | " + std::to_string(structure.fields.size()) + " fields\n");
    }
    for (const auto& enumeration : module.enumerations) {
        if (model.genericParameters(enumeration.symbol) == nullptr) continue;
        typeLines.push_back(enumeration.name + " | enum | " + std::to_string(enumeration.cases.size()) + " cases\n");
    }
    std::sort(typeLines.begin(), typeLines.end());
    for (const auto& line : typeLines) report << line;
    std::cout << report.str();
    if (!std::cout) {
        diagnostics.reportDiagnostic(ErrorLevel::failure, "driver.instantiation-report-write-failed",
                                     "cannot write the generic instantiation report to standard output");
        return false;
    }
    return true;
}

} // namespace

Driver::Driver(Diagnostics* diagnostics, CommandLineArguments::Ptr arguments)
        : arguments(arguments), diagnostics(diagnostics), debugInfo(effectiveDebugInfo(*arguments)),
          compiler(diagnostics,
            joyeer::CompileOptions {
                arguments->workingDirectory,
                arguments->outputFile,
                arguments->outputMode,
                arguments->optimizationLevel,
                debugInfo,
                arguments->moduleName,
                arguments->sourceFiles,
                arguments->modules,
                arguments->runtimeModules,
                arguments->coreModules,
                arguments->nativeLibraries,
                joyeer::StandardLibrary::libraryDirectoryFor(arguments->sysroot),
                arguments->standardLibrary,
                arguments->targetPlatform,
                arguments->targetTriple,
            }) {}

int Driver::run() {
    auto& diagnosticOutput = arguments->reportSourceInputs ? std::cerr : std::cout;
    compiler.compile(arguments->inputfile);
    if(diagnostics->hasFailure()) {
        diagnostics->printErrors(diagnosticOutput);
        return 1;
    }
    if(arguments->outputMode == joyeer::OutputMode::executable ||
       arguments->outputMode == joyeer::OutputMode::object ||
       arguments->outputMode == joyeer::OutputMode::runtimeObject) {
        const auto& source = compiler.getLastCompiledSourceFile();
        if (source == nullptr) {
            diagnostics->reportDiagnostic(
                    ErrorLevel::failure,
                    "driver.missing-source-result",
                    "compiler produced no source result");
        } else {
            // Standard modules that were actually imported bring their native archives.
            auto linkLibraries = arguments->nativeLibraries;
            auto linkInputs = arguments->nativeLinkInputs;
            if (arguments->outputMode == joyeer::OutputMode::executable) {
                for (const auto& library : compiler.implicitNativeLibraries()) {
                    if (std::find(linkLibraries.begin(), linkLibraries.end(), library) == linkLibraries.end()) {
                        linkLibraries.push_back(library);
                        linkInputs.emplace_back(library);
                    }
                }
            }
            const auto explicitMacosVersion = joyeer::macosDeploymentVersionFromTriple(arguments->targetTriple);
            const std::string effectiveDeploymentTarget = !explicitMacosVersion.empty()
                    ? explicitMacosVersion
                    : std::string(JOYEER_MACOS_DEPLOYMENT_TARGET);
            const joyeer::native::LinkOptions options {
                        runtimePath(),
                        std::filesystem::u8path(JOYEER_SDK_ROOT_PATH),
                        JOYEER_SDK_VERSION,
                        effectiveDeploymentTarget,
                        debugSymbolTool(),
                        arguments->outputFile,
                        arguments->optimizationLevel,
                        debugInfo,
                        source->getAbstractPath(),
                        source->llvmModule,
                        std::move(linkInputs),
                        source->llvmUsesThreads,
                        arguments->nativeSearchPaths,
                        arguments->targetTriple,
                    };
            const bool objectOnly = arguments->outputMode == joyeer::OutputMode::runtimeObject ||
                    arguments->outputMode == joyeer::OutputMode::object;
            const auto linking = objectOnly
                    ? joyeer::native::Linker().emitObject(source->llvmIR, options, arguments->sanitizeRuntimeObject)
                    : joyeer::native::Linker().link(source->llvmIR, source->llvmHasEntryPoint, options);
            for (const auto& diagnostic : linking.diagnostics) {
                        diagnostics->reportDiagnostic(
                        ErrorLevel::failure,
                        joyeer::native::diagnosticName(diagnostic.id),
                            diagnostic.message);
            }
        }
        if (diagnostics->hasFailure()) {
            diagnostics->printErrors(diagnosticOutput);
            return 1;
        }
    }
    if (arguments->reportInstantiations) {
        const auto& source = compiler.getLastCompiledSourceFile();
        if (source == nullptr ||
            !printInstantiationReport(*source, arguments->workingDirectory, *diagnostics)) {
            if (source == nullptr) {
                diagnostics->reportDiagnostic(ErrorLevel::failure, "driver.missing-source-result",
                                             "compiler produced no source result");
            }
            diagnostics->printErrors(diagnosticOutput);
            return 1;
        }
    }
    if (arguments->reportSourceInputs && !printSourceInputs(compiler, *diagnostics)) {
        diagnostics->printErrors(diagnosticOutput);
        return 1;
    }
    if (!arguments->sourceReceipt.empty() && !writeSourceReceipt(compiler, arguments->sourceReceipt, *diagnostics)) {
        diagnostics->printErrors(diagnosticOutput);
        return 1;
    }
    if (!diagnostics->errors.empty()) diagnostics->printErrors(diagnosticOutput);
    return 0;
}
