#include "backend.h"
#include "native_module.h"

#if !defined(_WIN32) && !defined(__APPLE__)
#include "clang/Basic/Diagnostic.h"
#include "clang/Basic/DiagnosticIDs.h"
#include "clang/Basic/DiagnosticOptions.h"
#include "clang/Driver/Compilation.h"
#include "clang/Driver/Driver.h"
#include "clang/Driver/Job.h"
#include "clang/Frontend/TextDiagnosticPrinter.h"
#endif
#include "lld/Common/Driver.h"
#include "lld/Common/ErrorHandler.h"
#include "llvm/AsmParser/Parser.h"
#include "llvm/Config/llvm-config.h"
#include "llvm/IR/DebugInfoMetadata.h"
#include "llvm/IR/LegacyPassManager.h"
#include "llvm/IR/LLVMContext.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/Verifier.h"
#include "llvm/MC/TargetRegistry.h"
#include "llvm/Passes/PassBuilder.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/Process.h"
#include "llvm/Support/SourceMgr.h"
#include "llvm/Support/TargetSelect.h"
#include "llvm/Support/VirtualFileSystem.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/Target/TargetMachine.h"
#include "llvm/Target/TargetOptions.h"
#include "llvm/TargetParser/Host.h"
#if defined(JOYEER_SANITIZE_RUNTIME)
#include "llvm/Transforms/Instrumentation/AddressSanitizer.h"
#endif
#include "llvm/Transforms/Utils/Cloning.h"
#if defined(_WIN32)
#include "llvm/WindowsDriver/MSVCPaths.h"
#endif

#include <algorithm>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#if defined(_WIN32)
LLD_HAS_DRIVER(coff)
#elif defined(__APPLE__)
LLD_HAS_DRIVER(macho)
#else
LLD_HAS_DRIVER(elf)
#endif

namespace {

#if defined(_WIN32)
constexpr lld::Flavor nativeLinkerFlavor = lld::WinLink;
lld::Driver nativeLinkerDriver = &lld::coff::link;
#if defined(_M_ARM64)
constexpr auto windowsTargetArchitecture = llvm::Triple::aarch64;
#elif defined(_M_X64)
constexpr auto windowsTargetArchitecture = llvm::Triple::x86_64;
#else
#error "Unsupported Windows architecture"
#endif
#elif defined(__APPLE__)
constexpr lld::Flavor nativeLinkerFlavor = lld::Darwin;
lld::Driver nativeLinkerDriver = &lld::macho::link;
#else
constexpr lld::Flavor nativeLinkerFlavor = lld::Gnu;
lld::Driver nativeLinkerDriver = &lld::elf::link;
#endif
std::mutex lldMutex;

void report(
        JoyeerBackendDiagnosticCallback callback,
        void* context,
        JoyeerBackendStatus status,
        std::string_view message) {
    if (callback == nullptr) return;
    callback(context, status, message.data(), message.size());
}

bool validHeader(uint32_t abiVersion, uint32_t structSize, size_t expectedSize) {
    return abiVersion == JOYEER_BACKEND_ABI_VERSION &&
            structSize >= expectedSize;
}

llvm::OptimizationLevel optimizationLevel(
        JoyeerBackendOptimizationLevel level) {
    switch (level) {
        case JOYEER_BACKEND_O0: return llvm::OptimizationLevel::O0;
        case JOYEER_BACKEND_O1: return llvm::OptimizationLevel::O1;
        case JOYEER_BACKEND_O2: return llvm::OptimizationLevel::O2;
        case JOYEER_BACKEND_O3: return llvm::OptimizationLevel::O3;
    }
    return llvm::OptimizationLevel::O2;
}

llvm::CodeGenOptLevel codeGenerationLevel(
        JoyeerBackendOptimizationLevel level) {
    switch (level) {
        case JOYEER_BACKEND_O0: return llvm::CodeGenOptLevel::None;
        case JOYEER_BACKEND_O1: return llvm::CodeGenOptLevel::Less;
        case JOYEER_BACKEND_O2: return llvm::CodeGenOptLevel::Default;
        case JOYEER_BACKEND_O3: return llvm::CodeGenOptLevel::Aggressive;
    }
    return llvm::CodeGenOptLevel::Default;
}

#if defined(JOYEER_VERIFY_OPTIMIZED_IR)
// A test-build fault injection for the post-optimization verification: gives one located instruction a location
// whose scope is a subprogram of no function, the corruption an inlining bug would leave.
void corruptDebugLocation(llvm::Module& module) {
    for (auto& function : module) {
        auto* subprogram = function.getSubprogram();
        if (subprogram == nullptr) continue;
        for (auto& block : function) {
            for (auto& instruction : block) {
                if (!instruction.getDebugLoc()) continue;
                auto* stranger = llvm::MDNode::replaceWithDistinct(subprogram->clone());
                instruction.setDebugLoc(llvm::DILocation::get(module.getContext(), 1, 1, stranger));
                return;
            }
        }
    }
}
#endif

std::string sourceDiagnostic(const llvm::SMDiagnostic& diagnostic) {
    std::string message;
    llvm::raw_string_ostream stream(message);
    diagnostic.print("joyeer", stream);
    return message;
}

JoyeerBackendStatus emitObject(
        const JoyeerBackendObjectOptions& options,
        [[maybe_unused]] bool sanitizeRuntime,
        JoyeerBackendDiagnosticCallback diagnosticCallback,
        void* diagnosticContext) {
    static const bool targetInitializationFailed = [] {
        // The assembly parser is for the inline assembly of the system-call intrinsic.
        return llvm::InitializeNativeTarget() ||
                llvm::InitializeNativeTargetAsmPrinter() ||
                llvm::InitializeNativeTargetAsmParser();
    }();
    if (targetInitializationFailed) {
        report(
                diagnosticCallback,
                diagnosticContext,
                JOYEER_BACKEND_INTERNAL_ERROR,
                "LLVM native target initialization failed");
        return JOYEER_BACKEND_INTERNAL_ERROR;
    }

    llvm::LLVMContext context;
    llvm::SMDiagnostic parseDiagnostic;
        // Preserve the portable module for inspection or repeated code generation.
        // Target-specific layout and optimization mutate only this backend clone.
        auto module = options.module != nullptr
            ? llvm::CloneModule(*options.module->storage.module)
            : llvm::parseAssemblyString(
                llvm::StringRef(options.llvmIR, options.llvmIRSize),
                parseDiagnostic, context);
    if (module == nullptr) {
        const auto message = sourceDiagnostic(parseDiagnostic);
        report(
                diagnosticCallback,
                diagnosticContext,
                JOYEER_BACKEND_INVALID_IR,
                message);
        return JOYEER_BACKEND_INVALID_IR;
    }

    // Code generation consumes debug records, not the inspection module's
    // legacy debug intrinsics. Convert only the target-specific clone.
    module->convertToNewDbgValues();

    std::string verificationMessage;
    llvm::raw_string_ostream verificationStream(verificationMessage);
    if (llvm::verifyModule(*module, &verificationStream)) {
        report(
                diagnosticCallback,
                diagnosticContext,
                JOYEER_BACKEND_INVALID_IR,
                verificationMessage);
        return JOYEER_BACKEND_INVALID_IR;
    }

    const bool explicitTriple = options.targetTriple != nullptr && options.targetTriple[0] != '\0';
    llvm::Triple triple(explicitTriple
            ? llvm::Triple::normalize(options.targetTriple)
            : llvm::sys::getDefaultTargetTriple());
#if defined(__APPLE__)
    if (!explicitTriple ||
        (triple.getOS() == llvm::Triple::MacOSX && triple.getOSMajorVersion() == 0)) {
        // Runtime objects and versionless macOS triples must match the configured
        // SDK/deployment target rather than stamping minos 0.0 or host OS drift.
        triple.setOSName("macosx" JOYEER_MACOS_DEPLOYMENT_TARGET);
    }
    const bool validMacos = triple.getOS() == llvm::Triple::MacOSX &&
            triple.getEnvironment() == llvm::Triple::UnknownEnvironment &&
            triple.getArch() == llvm::Triple::aarch64;
    const bool validIOS = triple.getOS() == llvm::Triple::IOS &&
            (triple.getEnvironment() == llvm::Triple::UnknownEnvironment || triple.isSimulatorEnvironment()) &&
            triple.getArch() == llvm::Triple::aarch64 &&
            triple.getOSMajorVersion() >= 16;
    if (!validMacos && !validIOS) {
        report(
                diagnosticCallback,
                diagnosticContext,
                JOYEER_BACKEND_CODE_GENERATION_FAILED,
                "unsupported target triple for macOS ARM64 backend: '" + triple.str() + "'");
        return JOYEER_BACKEND_CODE_GENERATION_FAILED;
    }
#elif defined(_WIN32)
    if (!triple.isWindowsMSVCEnvironment() || triple.getArch() != windowsTargetArchitecture) {
        report(
                diagnosticCallback,
                diagnosticContext,
                JOYEER_BACKEND_CODE_GENERATION_FAILED,
                "LLVM target must match the Windows native backend architecture");
        return JOYEER_BACKEND_CODE_GENERATION_FAILED;
    }
#elif defined(__linux__)
    const llvm::Triple hostTriple(llvm::sys::getDefaultTargetTriple());
    if (triple.getOS() != llvm::Triple::Linux || triple.getArch() != hostTriple.getArch() ||
        (triple.getEnvironment() != llvm::Triple::GNU && triple.getEnvironment() != llvm::Triple::Musl)) {
        report(
                diagnosticCallback,
                diagnosticContext,
                JOYEER_BACKEND_CODE_GENERATION_FAILED,
                "unsupported target triple for Linux native backend: '" + triple.str() + "'");
        return JOYEER_BACKEND_CODE_GENERATION_FAILED;
    }
#endif
    std::string targetError;
    const auto* target = llvm::TargetRegistry::lookupTarget(triple, targetError);
    if (target == nullptr) {
        report(
                diagnosticCallback,
                diagnosticContext,
                JOYEER_BACKEND_CODE_GENERATION_FAILED,
                targetError);
        return JOYEER_BACKEND_CODE_GENERATION_FAILED;
    }

    llvm::TargetOptions targetOptions;
    // Position-independent code on Linux and Darwin/iOS targets.
    std::optional<llvm::Reloc::Model> relocationModel;
    if (!triple.isOSWindows()) {
        relocationModel = llvm::Reloc::PIC_;
    }
    std::unique_ptr<llvm::TargetMachine> targetMachine(target->createTargetMachine(
            triple,
            "generic",
            "",
            targetOptions,
            relocationModel,
            std::nullopt,
            codeGenerationLevel(options.optimizationLevel)));
    if (targetMachine == nullptr) {
        report(
                diagnosticCallback,
                diagnosticContext,
                JOYEER_BACKEND_CODE_GENERATION_FAILED,
                "LLVM could not create the native target machine");
        return JOYEER_BACKEND_CODE_GENERATION_FAILED;
    }
    module->setTargetTriple(triple);
    module->setDataLayout(targetMachine->createDataLayout());

    llvm::LoopAnalysisManager loopAnalyses;
    llvm::FunctionAnalysisManager functionAnalyses;
    llvm::CGSCCAnalysisManager cgsccAnalyses;
    llvm::ModuleAnalysisManager moduleAnalyses;
    llvm::PassBuilder passBuilder(targetMachine.get());
    passBuilder.registerModuleAnalyses(moduleAnalyses);
    passBuilder.registerCGSCCAnalyses(cgsccAnalyses);
    passBuilder.registerFunctionAnalyses(functionAnalyses);
    passBuilder.registerLoopAnalyses(loopAnalyses);
    passBuilder.crossRegisterProxies(
            loopAnalyses,
            functionAnalyses,
            cgsccAnalyses,
            moduleAnalyses);
    const auto requestedOptimization = optimizationLevel(options.optimizationLevel);
    auto optimizationPipeline = requestedOptimization == llvm::OptimizationLevel::O0
            ? passBuilder.buildO0DefaultPipeline(requestedOptimization)
            : passBuilder.buildPerModuleDefaultPipeline(requestedOptimization);
    optimizationPipeline.run(*module, moduleAnalyses);
#if defined(JOYEER_SANITIZE_RUNTIME)
    if (sanitizeRuntime) {
        for (auto& function : *module) {
            if (!function.isDeclaration()) function.addFnAttr(llvm::Attribute::SanitizeAddress);
        }
        llvm::ModulePassManager sanitizer;
        sanitizer.addPass(llvm::AddressSanitizerPass(llvm::AddressSanitizerOptions{}));
        sanitizer.run(*module, moduleAnalyses);
    }
#endif
#if defined(JOYEER_VERIFY_OPTIMIZED_IR)
    // Test builds verify the module again after the pipeline, debug info included (0026 known gap (a), decision
    // 0027): an inlining that leaves a location outside its function's subprogram fails the compile here instead of
    // reaching the object file.
    if (const char* corrupt = std::getenv("JOYEER_BACKEND_TEST_CORRUPT_DEBUG_INFO");
        corrupt != nullptr && std::string_view(corrupt) == "1") {
        corruptDebugLocation(*module);
    }
    std::string optimizedMessage;
    llvm::raw_string_ostream optimizedStream(optimizedMessage);
    bool brokenDebugInfo = false;
    if (llvm::verifyModule(*module, &optimizedStream, &brokenDebugInfo) || brokenDebugInfo) {
        report(
                diagnosticCallback,
                diagnosticContext,
                JOYEER_BACKEND_CODE_GENERATION_FAILED,
                "LLVM verification failed after optimization: " + optimizedMessage);
        return JOYEER_BACKEND_CODE_GENERATION_FAILED;
    }
#endif

    std::error_code fileError;
    llvm::raw_fd_ostream objectStream(options.outputPath, fileError, llvm::sys::fs::OF_None);
    if (fileError) {
        report(
                diagnosticCallback,
                diagnosticContext,
                JOYEER_BACKEND_FILE_ERROR,
                fileError.message());
        return JOYEER_BACKEND_FILE_ERROR;
    }
    llvm::legacy::PassManager codeGenerationPasses;
    if (targetMachine->addPassesToEmitFile(
            codeGenerationPasses,
            objectStream,
            nullptr,
            llvm::CodeGenFileType::ObjectFile)) {
        report(
                diagnosticCallback,
                diagnosticContext,
                JOYEER_BACKEND_CODE_GENERATION_FAILED,
                "LLVM target does not support object emission");
        return JOYEER_BACKEND_CODE_GENERATION_FAILED;
    }
    codeGenerationPasses.run(*module);
    objectStream.flush();
    if (objectStream.has_error()) {
        report(
                diagnosticCallback,
                diagnosticContext,
                JOYEER_BACKEND_FILE_ERROR,
                "LLVM failed while writing the object file");
        return JOYEER_BACKEND_FILE_ERROR;
    }
    return JOYEER_BACKEND_SUCCESS;
}

#if defined(_WIN32)
bool appendWindowsLibraryPaths(
        std::vector<std::string>& arguments,
        std::string& error) {
    auto fileSystem = llvm::vfs::getRealFileSystem();
    std::string toolchainPath;
    llvm::ToolsetLayout toolsetLayout;
    if (!llvm::findVCToolChainViaEnvironment(
                *fileSystem,
                toolchainPath,
                toolsetLayout) &&
        !llvm::findVCToolChainViaSetupConfig(
                *fileSystem,
                std::nullopt,
                toolchainPath,
                toolsetLayout) &&
        !llvm::findVCToolChainViaRegistry(toolchainPath, toolsetLayout)) {
        error = "Microsoft Visual C++ build tools were not found";
        return false;
    }
    arguments.emplace_back(
            "/LIBPATH:" + llvm::getSubDirectoryPath(
                    llvm::SubDirectoryType::Lib,
                    toolsetLayout,
                    toolchainPath,
                    windowsTargetArchitecture));

    if (llvm::useUniversalCRT(
                toolsetLayout,
                toolchainPath,
                windowsTargetArchitecture,
                *fileSystem)) {
        std::string universalCRTRoot;
        std::string universalCRTVersion;
        if (!llvm::getUniversalCRTSdkDir(
                    *fileSystem,
                    std::nullopt,
                    std::nullopt,
                    std::nullopt,
                    universalCRTRoot,
                    universalCRTVersion)) {
            error = "Universal CRT SDK was not found";
            return false;
        }
        llvm::SmallString<128> universalCRTPath(universalCRTRoot);
        llvm::sys::path::append(
                universalCRTPath,
                "Lib",
                universalCRTVersion,
                "ucrt",
                llvm::archToWindowsSDKArch(windowsTargetArchitecture));
        arguments.emplace_back("/LIBPATH:" + std::string(universalCRTPath));
    }

    std::string windowsSDKRoot;
    std::string windowsSDKIncludeVersion;
    std::string windowsSDKLibraryVersion;
    int windowsSDKMajor = 0;
    if (!llvm::getWindowsSDKDir(
                *fileSystem,
                std::nullopt,
                std::nullopt,
                std::nullopt,
                windowsSDKRoot,
                windowsSDKMajor,
                windowsSDKIncludeVersion,
                windowsSDKLibraryVersion)) {
        error = "Windows SDK libraries were not found";
        return false;
    }
    llvm::SmallString<128> windowsSDKPath(windowsSDKRoot);
    llvm::sys::path::append(windowsSDKPath, "Lib");
    if (windowsSDKMajor >= 8) {
        llvm::sys::path::append(
                windowsSDKPath,
                windowsSDKLibraryVersion,
                "um");
    }
    std::string windowsSDKArchitecturePath;
    if (!llvm::appendArchToWindowsSDKLibPath(
                windowsSDKMajor,
                windowsSDKPath,
                windowsTargetArchitecture,
                windowsSDKArchitecturePath)) {
        error = "Windows SDK does not support the " +
                std::string(llvm::archToWindowsSDKArch(windowsTargetArchitecture)) + " target";
        return false;
    }
    arguments.emplace_back("/LIBPATH:" + windowsSDKArchitecturePath);
    return true;
}

void visitWindowsLibraryEnvironment(JoyeerBackendTextCallback callback, void* context) {
    const auto value = llvm::sys::Process::GetEnv("LIB");
    if (!value) return;
    llvm::StringRef remaining(*value);
    while (!remaining.empty()) {
        const auto [directory, rest] = remaining.split(';');
        if (!directory.empty()) callback(context, directory.data(), directory.size());
        remaining = rest;
    }
}
#endif

#if !defined(_WIN32) && !defined(__APPLE__)
std::optional<std::vector<std::string>> buildElfLinkerArguments(
    const JoyeerBackendLinkOptions& options,
    std::string& error) {
    std::string diagnosticsText;
    llvm::raw_string_ostream diagnosticsStream(diagnosticsText);
    clang::DiagnosticOptions diagnosticOptions;
    clang::TextDiagnosticPrinter diagnosticPrinter(
        diagnosticsStream,
        diagnosticOptions);
    auto diagnosticIds = llvm::IntrusiveRefCntPtr<clang::DiagnosticIDs>(
        new clang::DiagnosticIDs());
    clang::DiagnosticsEngine diagnostics(
        diagnosticIds,
        diagnosticOptions,
        &diagnosticPrinter,
        false);
    clang::driver::Driver driver(
            "/usr/bin/clang",
        llvm::sys::getDefaultTargetTriple(),
        diagnostics,
        "Joyeer native linker");

    // The link itself runs in this process, so the driver only has to accept the linker
    // name: `-fuse-ld=lld` would search the disk for an `ld.lld` that need not exist, and
    // an existing path is taken as given.
    std::vector<std::string> linkerArguments;
    for (size_t index = 0; index < options.argumentCount; ++index) {
        linkerArguments.emplace_back(options.arguments[index]);
        if (linkerArguments.back() == "-fuse-ld=lld") linkerArguments.back() = "-fuse-ld=/proc/self/exe";
    }
    std::vector<const char*> driverArgumentPointers;
    for (const auto& argument : linkerArguments) driverArgumentPointers.push_back(argument.c_str());
    const llvm::ArrayRef<const char*> driverArguments(driverArgumentPointers);
    std::unique_ptr<clang::driver::Compilation> compilation(
        driver.BuildCompilation(driverArguments));
    diagnosticsStream.flush();
    if (compilation == nullptr || diagnostics.hasErrorOccurred()) {
    error = diagnosticsText.empty()
        ? "Clang Driver could not construct the ELF link command"
        : diagnosticsText;
    return std::nullopt;
    }
    if (compilation->getJobs().size() != 1) {
    error = "Clang Driver did not produce exactly one ELF link command";
    return std::nullopt;
    }

    const auto& command = *compilation->getJobs().begin();
    std::vector<std::string> arguments;
    arguments.reserve(command.getArguments().size() + 1);
    arguments.emplace_back("ld.lld");
    for (const auto* argument : command.getArguments()) {
    arguments.emplace_back(argument);
    }
    return arguments;
}
#endif

JoyeerBackendStatus linkNative(
        const JoyeerBackendLinkOptions* options,
        JoyeerBackendDiagnosticCallback diagnosticCallback,
        void* diagnosticContext) {
    if (options == nullptr ||
        !validHeader(options->abiVersion, options->structSize, sizeof(*options)) ||
        options->arguments == nullptr || options->argumentCount == 0) {
        report(
                diagnosticCallback,
                diagnosticContext,
                JOYEER_BACKEND_INVALID_ARGUMENT,
                "invalid native backend linker options");
        return JOYEER_BACKEND_INVALID_ARGUMENT;
    }
    for (size_t index = 0; index < options->argumentCount; ++index) {
        if (options->arguments[index] == nullptr) {
            report(
                    diagnosticCallback,
                    diagnosticContext,
                    JOYEER_BACKEND_INVALID_ARGUMENT,
                    "native backend linker arguments must not contain null entries");
            return JOYEER_BACKEND_INVALID_ARGUMENT;
        }
    }

    try {
        std::lock_guard lock(lldMutex);
        std::vector<std::string> argumentStorage;
        argumentStorage.reserve(options->argumentCount + 3);
        for (size_t index = 0; index < options->argumentCount; ++index) {
            argumentStorage.emplace_back(options->arguments[index]);
        }
#if defined(_WIN32)
        std::string discoveryError;
        const bool explicitSearch = std::find(argumentStorage.begin(), argumentStorage.end(), "/lldignoreenv") !=
                argumentStorage.end();
        if (!explicitSearch && !appendWindowsLibraryPaths(argumentStorage, discoveryError)) {
            report(
                    diagnosticCallback,
                    diagnosticContext,
                    JOYEER_BACKEND_LINK_FAILED,
                    discoveryError);
            return JOYEER_BACKEND_LINK_FAILED;
        }
#endif
        std::vector<const char*> arguments;
        arguments.reserve(argumentStorage.size());
        for (const auto& argument : argumentStorage) {
            arguments.push_back(argument.c_str());
        }
        std::string standardOutput;
        std::string standardError;
        llvm::raw_string_ostream outputStream(standardOutput);
        llvm::raw_string_ostream errorStream(standardError);
        const lld::DriverDef drivers[] {
            { nativeLinkerFlavor, nativeLinkerDriver },
        };
        const auto linking = lld::lldMain(
                arguments,
                outputStream,
                errorStream,
                drivers);
        if (!linking.canRunAgain) {
            lld::exitLld(linking.retCode == 0 ? 1 : linking.retCode);
        }
        if (linking.retCode == 0) return JOYEER_BACKEND_SUCCESS;
        auto message = standardError;
        if (!standardOutput.empty()) {
            if (!message.empty()) message.push_back('\n');
            message += standardOutput;
        }
        if (message.empty()) message = "LLD failed without a diagnostic";
        report(
                diagnosticCallback,
                diagnosticContext,
                JOYEER_BACKEND_LINK_FAILED,
                message);
        return JOYEER_BACKEND_LINK_FAILED;
    } catch (const std::exception& error) {
        report(
                diagnosticCallback,
                diagnosticContext,
                JOYEER_BACKEND_INTERNAL_ERROR,
                error.what());
    } catch (...) {
        report(
                diagnosticCallback,
                diagnosticContext,
                JOYEER_BACKEND_INTERNAL_ERROR,
                "unknown LLD failure");
    }
    return JOYEER_BACKEND_INTERNAL_ERROR;
}

} // namespace

extern "C" uint32_t joyeer_backend_abi_version(void) {
    return JOYEER_BACKEND_ABI_VERSION;
}

extern "C" const char* joyeer_backend_llvm_version(void) {
    return LLVM_VERSION_STRING;
}

extern "C" int joyeer_backend_has_coff_linker(void) {
#if defined(_WIN32)
    return nativeLinkerDriver != nullptr;
#else
    return 0;
#endif
}

extern "C" int joyeer_backend_has_macho_linker(void) {
#if defined(__APPLE__)
    return nativeLinkerDriver != nullptr;
#else
    return 0;
#endif
}

namespace {

JoyeerBackendStatus emitCheckedObject(
        const JoyeerBackendObjectOptions* options,
        bool sanitizeRuntime,
        JoyeerBackendDiagnosticCallback diagnosticCallback,
        void* diagnosticContext) {
    if (options == nullptr ||
        !validHeader(options->abiVersion, options->structSize, sizeof(*options)) ||
        (options->module == nullptr && (options->llvmIR == nullptr || options->llvmIRSize == 0)) ||
        options->outputPath == nullptr || options->outputPath[0] == '\0') {
        report(
                diagnosticCallback,
                diagnosticContext,
                JOYEER_BACKEND_INVALID_ARGUMENT,
                "invalid native backend object options");
        return JOYEER_BACKEND_INVALID_ARGUMENT;
    }
#if defined(JOYEER_SANITIZE_RUNTIME)
    if (sanitizeRuntime && (options->module == nullptr || !options->module->isCoreRuntimeObject)) {
        report(diagnosticCallback, diagnosticContext, JOYEER_BACKEND_INVALID_ARGUMENT,
                "sanitizer emission requires a verified runtime core object");
        return JOYEER_BACKEND_INVALID_ARGUMENT;
    }
#endif
    try {
        return emitObject(*options, sanitizeRuntime, diagnosticCallback, diagnosticContext);
    } catch (const std::exception& error) {
        report(
                diagnosticCallback,
                diagnosticContext,
                JOYEER_BACKEND_INTERNAL_ERROR,
                error.what());
    } catch (...) {
        report(
                diagnosticCallback,
                diagnosticContext,
                JOYEER_BACKEND_INTERNAL_ERROR,
                "unknown native backend failure");
    }
    return JOYEER_BACKEND_INTERNAL_ERROR;
}

} // namespace

extern "C" JoyeerBackendStatus joyeer_backend_emit_object(
        const JoyeerBackendObjectOptions* options,
        JoyeerBackendDiagnosticCallback diagnosticCallback,
        void* diagnosticContext) {
    return emitCheckedObject(options, false, diagnosticCallback, diagnosticContext);
}

#if defined(JOYEER_SANITIZE_RUNTIME)
extern "C" JoyeerBackendStatus joyeer_backend_emit_asan_runtime_object(
        const JoyeerBackendObjectOptions* options,
        JoyeerBackendDiagnosticCallback diagnosticCallback,
        void* diagnosticContext) {
    return emitCheckedObject(options, true, diagnosticCallback, diagnosticContext);
}
#endif

extern "C" JoyeerBackendStatus joyeer_backend_coff_library_paths(
        JoyeerBackendTextCallback callback, void* context,
        JoyeerBackendDiagnosticCallback diagnosticCallback, void* diagnosticContext) {
#if defined(_WIN32)
    if (callback == nullptr) {
        report(diagnosticCallback, diagnosticContext, JOYEER_BACKEND_INVALID_ARGUMENT,
                "COFF library search requires a path callback");
        return JOYEER_BACKEND_INVALID_ARGUMENT;
    }
    try {
        std::vector<std::string> arguments;
        std::string error;
        if (!appendWindowsLibraryPaths(arguments, error)) {
            report(diagnosticCallback, diagnosticContext, JOYEER_BACKEND_LINK_FAILED, error);
            return JOYEER_BACKEND_LINK_FAILED;
        }
        constexpr std::string_view prefix = "/LIBPATH:";
        for (const auto& argument : arguments) {
            const auto path = std::string_view(argument).substr(prefix.size());
            callback(context, path.data(), path.size());
        }
        visitWindowsLibraryEnvironment(callback, context);
        return JOYEER_BACKEND_SUCCESS;
    } catch (const std::exception& error) {
        report(diagnosticCallback, diagnosticContext, JOYEER_BACKEND_INTERNAL_ERROR, error.what());
        return JOYEER_BACKEND_INTERNAL_ERROR;
    }
#else
    (void)callback;
    (void)context;
    report(diagnosticCallback, diagnosticContext, JOYEER_BACKEND_INVALID_ARGUMENT, "COFF library search is not available");
    return JOYEER_BACKEND_INVALID_ARGUMENT;
#endif
}

extern "C" JoyeerBackendStatus joyeer_backend_link_coff(
        const JoyeerBackendLinkOptions* options,
        JoyeerBackendDiagnosticCallback diagnosticCallback,
        void* diagnosticContext) {
#if defined(_WIN32)
    return linkNative(options, diagnosticCallback, diagnosticContext);
#else
    report(
            diagnosticCallback,
            diagnosticContext,
            JOYEER_BACKEND_INVALID_ARGUMENT,
            "COFF linking is unavailable in this native backend");
    return JOYEER_BACKEND_INVALID_ARGUMENT;
#endif
}

extern "C" JoyeerBackendStatus joyeer_backend_link_macho(
        const JoyeerBackendLinkOptions* options,
        JoyeerBackendDiagnosticCallback diagnosticCallback,
        void* diagnosticContext) {
#if defined(__APPLE__)
    return linkNative(options, diagnosticCallback, diagnosticContext);
#else
    report(
            diagnosticCallback,
            diagnosticContext,
            JOYEER_BACKEND_INVALID_ARGUMENT,
            "Mach-O linking is unavailable in this native backend");
    return JOYEER_BACKEND_INVALID_ARGUMENT;
#endif
}

extern "C" int joyeer_backend_has_elf_linker(void) {
#if !defined(_WIN32) && !defined(__APPLE__)
    return nativeLinkerDriver != nullptr;
#else
    return 0;
#endif
}

extern "C" JoyeerBackendStatus joyeer_backend_link_elf(
        const JoyeerBackendLinkOptions* options,
        JoyeerBackendDiagnosticCallback diagnosticCallback,
        void* diagnosticContext) {
#if !defined(_WIN32) && !defined(__APPLE__)
    if (options == nullptr ||
        !validHeader(options->abiVersion, options->structSize, sizeof(*options)) ||
        options->arguments == nullptr || options->argumentCount == 0) {
        report(
                diagnosticCallback,
                diagnosticContext,
                JOYEER_BACKEND_INVALID_ARGUMENT,
                "invalid native backend ELF linker options");
        return JOYEER_BACKEND_INVALID_ARGUMENT;
    }
    for (size_t index = 0; index < options->argumentCount; ++index) {
        if (options->arguments[index] == nullptr) {
            report(
                    diagnosticCallback,
                    diagnosticContext,
                    JOYEER_BACKEND_INVALID_ARGUMENT,
                    "native backend ELF linker arguments must not contain null entries");
            return JOYEER_BACKEND_INVALID_ARGUMENT;
        }
    }

    std::string driverError;
    const auto linkerArguments = buildElfLinkerArguments(*options, driverError);
    if (!linkerArguments.has_value()) {
        report(
                diagnosticCallback,
                diagnosticContext,
                JOYEER_BACKEND_LINK_FAILED,
                driverError);
        return JOYEER_BACKEND_LINK_FAILED;
    }
    std::vector<const char*> rawArguments;
    rawArguments.reserve(linkerArguments->size());
    for (const auto& argument : *linkerArguments) {
        rawArguments.push_back(argument.c_str());
    }
    const JoyeerBackendLinkOptions linkerOptions {
        JOYEER_BACKEND_ABI_VERSION,
        sizeof(JoyeerBackendLinkOptions),
        rawArguments.data(),
        rawArguments.size(),
    };
    return linkNative(&linkerOptions, diagnosticCallback, diagnosticContext);
#else
    report(
            diagnosticCallback,
            diagnosticContext,
            JOYEER_BACKEND_INVALID_ARGUMENT,
            "ELF linking is unavailable in this native backend");
    return JOYEER_BACKEND_INVALID_ARGUMENT;
#endif
}
