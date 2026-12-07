#include "linker.h"
#include "compiler/backend/backend.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cwctype>
#include <cstring>
#include <exception>
#include <fstream>
#include <iterator>
#include <sstream>
#include <system_error>
#include <vector>

#if defined(_WIN32)
#define NOMINMAX
#include <windows.h>
#elif defined(__APPLE__)
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#else
#include <unistd.h>
#endif

namespace joyeer::native {

namespace {

std::atomic<uint64_t> nextTemporary { 0 };

std::string readText(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    std::ostringstream content;
    content << input.rdbuf();
    return content.str();
}

std::filesystem::path pdbPathFor(const std::filesystem::path& output) {
    auto pdb = output;
    pdb.replace_extension(".pdb");
    return pdb;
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
constexpr const char* windowsSystemImports[] = {"ntdll", "advapi32"};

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

bool pathIsWithin(
        const std::filesystem::path& child,
        const std::filesystem::path& parent) {
    if (child.empty() || parent.empty()) return false;
#if defined(_WIN32)
    const auto childKey = windowsPathKey(child);
    auto parentKey = windowsPathKey(parent);
    if (!parentKey.ends_with(L'\\')) parentKey.push_back(L'\\');
    return childKey.starts_with(parentKey);
#else
    const auto relative = absoluteNormalized(child).lexically_relative(
            absoluteNormalized(parent));
    if (relative.empty() || relative.is_absolute()) return false;
    const auto first = *relative.begin();
    return first != "..";
#endif
}

bool isNonemptyRegularFile(const std::filesystem::path& path) {
    std::error_code error;
    return std::filesystem::is_regular_file(path, error) && !error &&
            std::filesystem::file_size(path, error) > 0 && !error;
}

std::string utf8Path(const std::filesystem::path& path) {
    const auto bytes = path.u8string();
    return std::string(
            reinterpret_cast<const char*>(bytes.data()),
            bytes.size());
}

JoyeerBackendOptimizationLevel backendOptimizationLevel(
        OptimizationLevel level) {
    switch (level) {
        case OptimizationLevel::O0: return JOYEER_BACKEND_O0;
        case OptimizationLevel::O1: return JOYEER_BACKEND_O1;
        case OptimizationLevel::O2: return JOYEER_BACKEND_O2;
        case OptimizationLevel::O3: return JOYEER_BACKEND_O3;
    }
    return JOYEER_BACKEND_O2;
}

struct BackendDiagnostic {
    JoyeerBackendStatus status = JOYEER_BACKEND_SUCCESS;
    std::string message;
};

void collectBackendDiagnostic(
        void* context,
        JoyeerBackendStatus status,
        const char* message,
        size_t messageSize) noexcept {
    auto& diagnostic = *static_cast<BackendDiagnostic*>(context);
    diagnostic.status = status;
    try {
        diagnostic.message.assign(message, messageSize);
    } catch (const std::exception&) {
        diagnostic.message.clear();
    }
}

#if defined(__APPLE__)

struct ProcessResult {
    int exitCode = -1;
    std::string launchError;
};

ProcessResult runProcess(
        const std::filesystem::path& executable,
        const std::vector<std::filesystem::path>& arguments,
    const std::filesystem::path& logFile,
    std::string_view toolName) {
    std::vector<std::string> storage;
    storage.reserve(arguments.size() + 1);
    storage.push_back(utf8Path(executable));
    for (const auto& argument : arguments) storage.push_back(utf8Path(argument));
    std::vector<char*> rawArguments;
    rawArguments.reserve(storage.size() + 1);
    for (auto& argument : storage) rawArguments.push_back(argument.data());
    rawArguments.push_back(nullptr);

    const auto logDescriptor = open(
            logFile.c_str(),
            O_WRONLY | O_CREAT | O_TRUNC,
            S_IRUSR | S_IWUSR);
    if (logDescriptor < 0) {
        return ProcessResult {
            -1,
            "cannot create tool output log: " + std::string(std::strerror(errno)),
        };
    }
    const auto process = fork();
    if (process < 0) {
        const auto error = std::string(std::strerror(errno));
        close(logDescriptor);
        return ProcessResult { -1, "cannot launch " + std::string(toolName) + ": " + error };
    }
    if (process == 0) {
        static_cast<void>(dup2(logDescriptor, STDOUT_FILENO));
        static_cast<void>(dup2(logDescriptor, STDERR_FILENO));
        close(logDescriptor);
        execv(executable.c_str(), rawArguments.data());
        const auto message = "cannot launch " + std::string(toolName) + ": " +
            std::strerror(errno) + "\n";
        static_cast<void>(write(STDERR_FILENO, message.data(), message.size()));
        _exit(127);
    }
    close(logDescriptor);
    int status = 0;
    while (waitpid(process, &status, 0) < 0) {
        if (errno == EINTR) continue;
        return ProcessResult {
            -1,
            "cannot wait for " + std::string(toolName) + ": " + std::strerror(errno),
        };
    }
    if (WIFEXITED(status)) return ProcessResult { WEXITSTATUS(status), {} };
    if (WIFSIGNALED(status)) return ProcessResult { 128 + WTERMSIG(status), {} };
    return ProcessResult { 1, {} };
}

#endif

#if defined(_WIN32)
// Whether the program object calls into the C runtime. The Windows program then keeps
// the C startup (`wmain`); otherwise it starts at `joyeer_start` and the C runtime is
// never initialised (decision 0011). The object is read as COFF: an undefined external
// symbol is C-runtime unless it is one of the runtime's own (`joyeer_`), a compiler
// support symbol, or a Win32 API name. Win32 functions are named in PascalCase and the
// C library's in lower case or with a leading underscore, so a name that does not
// start with an upper-case letter is taken to be the C library: a wrong guess keeps
// the C startup, which is always correct.
bool needsCRuntime(const std::filesystem::path& objectFile) {
    std::ifstream stream(objectFile, std::ios::binary);
    std::string bytes((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
    const auto read = [&](size_t offset, size_t size) -> uint64_t {
        uint64_t value = 0;
        for (size_t index = 0; index < size && offset + index < bytes.size(); ++index) {
            value |= static_cast<uint64_t>(static_cast<unsigned char>(bytes[offset + index])) << (8 * index);
        }
        return value;
    };
    if (bytes.size() < 20) return true;
    const auto symbolTable = static_cast<size_t>(read(8, 4));
    const auto symbolCount = static_cast<size_t>(read(12, 4));
    constexpr size_t entrySize = 18;
    const auto stringTable = symbolTable + symbolCount * entrySize;
    if (symbolTable == 0 || stringTable > bytes.size()) return true;
    for (size_t index = 0; index < symbolCount; ++index) {
        const auto entry = symbolTable + index * entrySize;
        const auto sectionNumber = read(entry + 12, 2);
        const auto storageClass = read(entry + 16, 1);
        const auto auxiliary = static_cast<size_t>(read(entry + 17, 1));
        const auto value = read(entry + 8, 4);
        std::string name;
        if (read(entry, 4) == 0) {
            const auto offset = stringTable + static_cast<size_t>(read(entry + 4, 4));
            for (auto at = offset; at < bytes.size() && bytes[at] != 0; ++at) name += bytes[at];
        } else {
            for (size_t at = 0; at < 8 && bytes[entry + at] != 0; ++at) name += bytes[entry + at];
        }
        const bool undefinedExternal = sectionNumber == 0 && storageClass == 2 && value == 0;
        index += auxiliary;
        if (!undefinedExternal) continue;
        if (name.rfind("__imp_", 0) == 0) name.erase(0, 6);
        static const char* const support[] = {"memcpy", "memmove", "memset", "memcmp", "__chkstk", "_fltused"};
        // Winsock exports its Berkeley socket functions in lower case; ws2_32.lib is always linked and
        // none of these needs the C runtime's startup (decision 0012).
        static const char* const winsock[] = {"socket", "bind", "listen", "accept", "connect", "recv", "send",
            "sendto", "recvfrom", "closesocket", "getsockname", "getsockopt", "setsockopt", "ioctlsocket", "select"};
        if (name.rfind("joyeer_", 0) == 0 || std::find(std::begin(support), std::end(support), name) != std::end(support) ||
            std::find(std::begin(winsock), std::end(winsock), name) != std::end(winsock)) {
            continue;
        }
        if (name.empty() || name[0] < 'A' || name[0] > 'Z') return true;
    }
    return false;
}
#endif

} // namespace

LinkResult Linker::emitObject(
        const std::string& llvmIR,
        const LinkOptions& options,
        bool sanitizeRuntime) const {
    LinkResult result;
    const auto report = [&](LinkDiagnosticId id, std::string message) {
        result.diagnostics.push_back({id, std::move(message)});
    };
#if !defined(JOYEER_SANITIZE_RUNTIME)
    if (sanitizeRuntime) {
        report(LinkDiagnosticId::toolFailure, "runtime AddressSanitizer emission is unavailable");
        return result;
    }
#endif
    if (options.outputFile.empty() || pathsAlias(options.outputFile, options.sourceFile) ||
        std::any_of(options.nativeLinkInputs.begin(), options.nativeLinkInputs.end(),
                [&](const auto& input) {
                    const auto* path = std::get_if<std::filesystem::path>(&input);
                    return path != nullptr && pathsAlias(options.outputFile, *path);
                })) {
        report(LinkDiagnosticId::fileError, "object output path is empty or collides with an input file");
        return result;
    }
    std::error_code error;
    const auto status = std::filesystem::symlink_status(options.outputFile, error);
    if (error && error != std::errc::no_such_file_or_directory) {
        report(LinkDiagnosticId::fileError, "cannot inspect object output: " + error.message());
        return result;
    }
    if (std::filesystem::is_directory(status)) {
        report(LinkDiagnosticId::fileError, "refusing to overwrite a directory with an object file");
        return result;
    }
    if (std::filesystem::exists(status)) {
        error.clear();
        if (!std::filesystem::remove(options.outputFile, error) || error) {
            report(LinkDiagnosticId::fileError, "cannot remove stale object output: " + error.message());
            return result;
        }
    }
    const auto outputPath = utf8Path(options.outputFile);
    const JoyeerBackendObjectOptions objectOptions {
        JOYEER_BACKEND_ABI_VERSION,
        sizeof(JoyeerBackendObjectOptions),
        llvmIR.data(),
        llvmIR.size(),
        outputPath.c_str(),
        backendOptimizationLevel(options.optimizationLevel),
        options.module.get(),
        options.targetTriple.empty() ? nullptr : options.targetTriple.c_str(),
    };
    BackendDiagnostic diagnostic;
    auto emit = joyeer_backend_emit_object;
#if defined(JOYEER_SANITIZE_RUNTIME)
    if (sanitizeRuntime) emit = joyeer_backend_emit_asan_runtime_object;
#endif
    const auto objectStatus = emit(&objectOptions, collectBackendDiagnostic, &diagnostic);
    if (objectStatus != JOYEER_BACKEND_SUCCESS || !isNonemptyRegularFile(options.outputFile)) {
        report(objectStatus == JOYEER_BACKEND_FILE_ERROR
                        ? LinkDiagnosticId::fileError : LinkDiagnosticId::toolFailure,
                "embedded LLVM failed to generate the native object" +
                        (diagnostic.message.empty() ? std::string() : ":\n" + diagnostic.message));
        error.clear();
        std::filesystem::remove(options.outputFile, error);
        if (error) report(LinkDiagnosticId::fileError, "cannot remove failed object output: " + error.message());
    }
    return result;
}

LinkResult Linker::link(
        const std::string& llvmIR,
        bool hasEntryPoint,
        const LinkOptions& options) const {
    LinkResult result;
    auto report = [&result](LinkDiagnosticId id, std::string message) {
        result.diagnostics.push_back(LinkDiagnostic { id, std::move(message) });
    };

    if (!hasEntryPoint) {
        report(
                LinkDiagnosticId::missingEntryPoint,
                "native executable requires 'func main()' or "
                "'func main(args: [String]): Int'");
        return result;
    }
    std::error_code filesystemError;
    filesystemError.clear();
    if (options.runtimeLibrary.empty() ||
        !std::filesystem::is_regular_file(options.runtimeLibrary, filesystemError) ||
        filesystemError) {
        report(
                LinkDiagnosticId::missingTool,
                "JoyeerRuntime was not found at '" +
                        utf8Path(options.runtimeLibrary) + "'");
        return result;
    }
#if defined(__APPLE__)
    filesystemError.clear();
    if (options.sdkRoot.empty() ||
        !std::filesystem::is_directory(options.sdkRoot, filesystemError) ||
        filesystemError) {
        report(
                LinkDiagnosticId::missingTool,
                "macOS SDK was not found at '" + utf8Path(options.sdkRoot) + "'");
        return result;
    }
    if (options.sdkVersion.empty()) {
        report(LinkDiagnosticId::missingTool, "macOS SDK version is unavailable");
        return result;
    }
    if (options.deploymentTarget.empty()) {
        report(LinkDiagnosticId::missingTool, "macOS deployment target is unavailable");
        return result;
    }
    filesystemError.clear();
    if (options.debugInfo.emitLineTables &&
        (options.debugSymbolTool.empty() ||
         !std::filesystem::is_regular_file(options.debugSymbolTool, filesystemError) ||
         filesystemError)) {
        report(
                LinkDiagnosticId::missingTool,
                "dsymutil was not found at '" + utf8Path(options.debugSymbolTool) + "'");
        return result;
    }
#endif
    if (options.outputFile.empty()) {
        report(LinkDiagnosticId::fileError, "native output path is empty");
        return result;
    }

#if !defined(_WIN32)
    if (options.debugInfo.emitLineTables &&
        options.debugInfo.format == DebugInfoFormat::codeView) {
        report(
                LinkDiagnosticId::toolFailure,
                "CodeView debug artifacts are supported only on Windows");
        return result;
    }
#endif

    const auto parent = options.outputFile.parent_path();
    filesystemError.clear();
    if (!parent.empty() &&
        (!std::filesystem::is_directory(parent, filesystemError) || filesystemError)) {
        report(
                LinkDiagnosticId::fileError,
                "native output directory does not exist or is not a directory: '" +
                        utf8Path(parent) + "'");
        return result;
    }

    const auto pdbFile = pdbPathFor(options.outputFile);
    auto dsymDirectory = options.outputFile;
    dsymDirectory += ".dSYM";
    std::vector<std::filesystem::path> protectedFiles {
        options.runtimeLibrary,
        options.debugSymbolTool,
        options.sourceFile,
    };
    for (const auto& directory : options.nativeSearchPaths) {
        filesystemError.clear();
        if (!std::filesystem::is_directory(directory, filesystemError) || filesystemError) {
            report(LinkDiagnosticId::fileError, "native search path must be a directory: '" + utf8Path(directory) + "'");
            return result;
        }
#if defined(__APPLE__)
        if (pathIsWithin(directory, dsymDirectory) || pathsAlias(directory, dsymDirectory)) {
            report(LinkDiagnosticId::fileError, "dSYM output path contains a native search directory");
            return result;
        }
#endif
    }
    std::vector<std::string> logicalLibraryNames;
    auto librarySearchPaths = options.nativeSearchPaths;
    for (const auto& input : options.nativeLinkInputs) {
        if (const auto* library = std::get_if<std::filesystem::path>(&input)) {
            filesystemError.clear();
            if (library->empty() || !std::filesystem::is_regular_file(*library, filesystemError) || filesystemError) {
                report(LinkDiagnosticId::fileError, "native library must be a regular file: '" + utf8Path(*library) + "'");
                return result;
            }
            protectedFiles.push_back(*library);
            continue;
        }
        const auto& name = std::get<std::string>(input);
        if (!isNativeLibraryName(name)) {
            report(LinkDiagnosticId::fileError, "invalid logical native library name");
            return result;
        }
        logicalLibraryNames.push_back(name);
    }
#if defined(_WIN32)
    BackendDiagnostic libraryDiagnostic;
    struct PathCollection {
        std::vector<std::filesystem::path>& paths;
        std::exception_ptr error;
    } collection{librarySearchPaths, {}};
    if (joyeer_backend_coff_library_paths(
            [](void* context, const char* text, size_t size) noexcept {
                auto& target = *static_cast<PathCollection*>(context);
                if (target.error) return;
                try {
                    target.paths.emplace_back(std::filesystem::u8path(text, text + size));
                } catch (...) {
                    target.error = std::current_exception();
                }
            }, &collection, collectBackendDiagnostic, &libraryDiagnostic) != JOYEER_BACKEND_SUCCESS) {
        report(LinkDiagnosticId::toolFailure, "cannot discover native link directories" +
            (libraryDiagnostic.message.empty() ? std::string() : ": " + libraryDiagnostic.message));
        return result;
    }
    if (collection.error) {
        report(LinkDiagnosticId::fileError, "cannot represent a native link directory as a Windows path");
        return result;
    }
    logicalLibraryNames.insert(logicalLibraryNames.end(),
            {"libcmt", "kernel32", "ws2_32", "libvcruntime", "libucrt", "oldnames"});
    logicalLibraryNames.insert(logicalLibraryNames.end(), std::begin(windowsSystemImports), std::end(windowsSystemImports));
#elif defined(__APPLE__)
    if (!options.nativeSearchPaths.empty()) logicalLibraryNames.emplace_back("System");
#else
    if (!options.nativeSearchPaths.empty()) {
        logicalLibraryNames.insert(logicalLibraryNames.end(), {"c", "gcc", "gcc_s", "pthread"});
    }
#endif
    for (const auto& name : logicalLibraryNames) {
        // The linker can select any flavor, even through an SDK fallback
        // directory. Do not remove an output named for one of those inputs.
#if defined(_WIN32)
        const auto filenames = {name + ".lib"};
#elif defined(__APPLE__)
        const auto filenames = {"lib" + name + ".tbd", "lib" + name + ".dylib", "lib" + name + ".a"};
#else
        const auto filenames = {"lib" + name + ".so", "lib" + name + ".a"};
#endif
#if defined(_WIN32)
        // COFF also searches the current directory implicitly.
        protectedFiles.emplace_back(*filenames.begin());
#endif
        for (const auto& directory : librarySearchPaths) {
            for (const auto& filename : filenames) protectedFiles.push_back(directory / filename);
        }
        if (std::any_of(filenames.begin(), filenames.end(), [&](const auto& filename) {
#if defined(_WIN32)
                // LLD also searches SDK and environment directories selected inside the backend.
                if (std::find(std::begin(windowsSystemImports), std::end(windowsSystemImports), name)
                            != std::end(windowsSystemImports) &&
                        windowsPathKey(options.outputFile.filename()) == windowsPathKey(filename)) return true;
#endif
                if (pathsAlias(options.outputFile, options.outputFile.parent_path() / filename)) return true;
#if defined(_WIN32)
                return pathsAlias(pdbFile, pdbFile.parent_path() / filename);
#else
                return false;
#endif
            })) {
            report(LinkDiagnosticId::fileError, "native output path collides with a native library name");
            return result;
        }
    }
    auto collidesWithProtectedFile = [&](const std::filesystem::path& path) {
        return std::any_of(
                protectedFiles.begin(),
                protectedFiles.end(),
                [&path](const auto& protectedFile) {
                    return pathsAlias(path, protectedFile);
                });
    };
    if (collidesWithProtectedFile(options.outputFile)) {
        report(
                LinkDiagnosticId::fileError,
                "native output path collides with a compiler input");
        return result;
    }
#if defined(_WIN32)
    if (options.outputFile.filename().native().find(L':') != std::wstring::npos) {
        report(
                LinkDiagnosticId::fileError,
                "native output paths must not use Windows alternate data streams");
        return result;
    }
    if (collidesWithProtectedFile(pdbFile)) {
        report(
                LinkDiagnosticId::fileError,
                "sibling PDB cleanup path collides with a compiler input");
        return result;
    }
#elif defined(__APPLE__)
    if (std::any_of(
                protectedFiles.begin(),
                protectedFiles.end(),
                [&dsymDirectory](const auto& protectedFile) {
                    return pathIsWithin(protectedFile, dsymDirectory);
                })) {
        report(
                LinkDiagnosticId::fileError,
                "dSYM output path contains a compiler input");
        return result;
    }
#endif
#if defined(_WIN32)
    if (options.debugInfo.emitLineTables &&
        options.debugInfo.format == DebugInfoFormat::codeView) {
        auto normalizedName = options.outputFile.filename().wstring();
        while (!normalizedName.empty() &&
               (normalizedName.back() == L' ' || normalizedName.back() == L'.')) {
            normalizedName.pop_back();
        }
        auto extension = std::filesystem::path(normalizedName).extension().wstring();
        std::transform(
                extension.begin(),
                extension.end(),
                extension.begin(),
                [](wchar_t character) { return static_cast<wchar_t>(std::towlower(character)); });
        if (extension == L".pdb") {
            report(
                    LinkDiagnosticId::fileError,
                    "CodeView executable output cannot use the '.pdb' extension because it collides with the sibling PDB artifact");
            return result;
        }
    }
#endif
    auto removeOutputFile = [&](const std::filesystem::path& path, const char* description) {
        std::error_code error;
        const auto status = std::filesystem::symlink_status(path, error);
        if (error && error != std::errc::no_such_file_or_directory) {
            report(
                    LinkDiagnosticId::fileError,
                    "cannot inspect " + std::string(description) + " '" + utf8Path(path) +
                            "': " + error.message());
            return false;
        }
        if (!std::filesystem::exists(status)) return true;
        if (std::filesystem::is_directory(status)) {
            report(
                    LinkDiagnosticId::fileError,
                    "refusing to overwrite directory at " + std::string(description) +
                            " path '" + utf8Path(path) + "'");
            return false;
        }
        if (!std::filesystem::remove(path, error) || error) {
            report(
                    LinkDiagnosticId::fileError,
                    "cannot remove stale " + std::string(description) + " '" +
                            utf8Path(path) + "': " + error.message());
            return false;
        }
        return true;
    };
    if (!removeOutputFile(options.outputFile, "native output")) return result;
#if defined(_WIN32)
    if (!removeOutputFile(pdbFile, "PDB output")) {
        return result;
    }
#elif defined(__APPLE__)
    {
        filesystemError.clear();
        const auto status = std::filesystem::symlink_status(dsymDirectory, filesystemError);
        if (filesystemError && filesystemError != std::errc::no_such_file_or_directory) {
            report(
                    LinkDiagnosticId::fileError,
                    "cannot inspect dSYM output '" + utf8Path(dsymDirectory) + "': " +
                            filesystemError.message());
            return result;
        }
        if (std::filesystem::exists(status)) {
            if (!std::filesystem::is_directory(status)) {
                report(
                        LinkDiagnosticId::fileError,
                        "refusing to overwrite non-directory dSYM path '" +
                        utf8Path(dsymDirectory) + "'");
                return result;
            }
            std::filesystem::remove_all(dsymDirectory, filesystemError);
            if (filesystemError) {
                report(
                        LinkDiagnosticId::fileError,
                        "cannot remove stale dSYM bundle '" + utf8Path(dsymDirectory) +
                                "': " + filesystemError.message());
                return result;
            }
        }
    }
#endif

    filesystemError.clear();
    const auto temporaryRoot = std::filesystem::temp_directory_path(filesystemError);
    if (filesystemError) {
        report(
                LinkDiagnosticId::fileError,
                "cannot locate the temporary directory: " + filesystemError.message());
        return result;
    }
#if defined(_WIN32)
    const auto processId = GetCurrentProcessId();
#else
    const auto processId = getpid();
#endif
    const auto nonce = std::chrono::high_resolution_clock::now().time_since_epoch().count();
    const auto temporaryDirectory = temporaryRoot /
            ("joyeer-native-" + std::to_string(processId) + "-" +
             std::to_string(nonce) + "-" + std::to_string(nextTemporary.fetch_add(1)));
    if (!std::filesystem::create_directory(temporaryDirectory, filesystemError)) {
        report(
                LinkDiagnosticId::fileError,
                "cannot exclusively create native temporary directory '" +
                        utf8Path(temporaryDirectory) + "': " +
                        (filesystemError ? filesystemError.message() : "already exists"));
        return result;
    }
    const auto cleanupTemporary = [&]() {
        std::error_code error;
        std::filesystem::remove_all(temporaryDirectory, error);
        if (error) {
            report(
                    LinkDiagnosticId::fileError,
                    "cannot remove native temporary directory '" +
                            utf8Path(temporaryDirectory) + "': " + error.message());
        }
    };
    const auto base = temporaryDirectory / "module";
    auto objectFile = base;
#if defined(_WIN32)
    objectFile += ".obj";
#else
    objectFile += ".o";
#endif
    // LLVM and LLD consume UTF-8 paths through the backend C ABI, including on Windows.
    const auto objectPath = utf8Path(objectFile);
    const auto outputPath = utf8Path(options.outputFile);
    const auto runtimePath = utf8Path(options.runtimeLibrary);
    auto objectOptions = options;
    objectOptions.outputFile = objectFile;
    auto emission = emitObject(llvmIR, objectOptions);
    if (!emission.succeeded()) {
        result.diagnostics = std::move(emission.diagnostics);
        cleanupTemporary();
        return result;
    }
    BackendDiagnostic backendDiagnostic;

#if defined(_WIN32)
#if defined(_M_ARM64)
    constexpr auto machine = "/MACHINE:ARM64";
#elif defined(_M_X64)
    constexpr auto machine = "/MACHINE:X64";
#else
#error "Unsupported Windows architecture"
#endif
    // A program that never calls the C library starts at its own entry point and links
    // the runtime archive by symbol, which leaves out the C `wmain` wrapper.
    const bool ownEntry = options.nativeLinkInputs.empty() && !needsCRuntime(objectFile);
    std::vector<std::string> lldArguments {
        "lld-link",
        "/NOLOGO",
        "/lldignoreenv",
        machine,
        "/SUBSYSTEM:CONSOLE",
        "/MANIFEST:EMBED",
        "/MANIFESTUAC:level='asInvoker' uiAccess='false'",
        "/OUT:" + outputPath,
        objectPath,
    };
    std::vector<std::string> platformLibraries {
        // The runtime is Joyeer objects, which no longer carry a default-library
        // directive for the C runtime, so name the static one (/MT) explicitly.
        "libcmt.lib",
        "kernel32.lib",
        // Import libraries contribute only the symbols a program references, so programs that
        // use no sockets are unchanged (spec 18.6).
        "ws2_32.lib",
    };
    // The Windows SDK import archives supply System's NTFS operations.
    for (const auto* name : windowsSystemImports) platformLibraries.emplace_back(std::string(name) + ".lib");
    const auto optimizeReferences = options.optimizationLevel == OptimizationLevel::O0
            ? "/OPT:NOREF"
            : "/OPT:REF";
    const auto foldIdenticalCode = options.optimizationLevel == OptimizationLevel::O0
            ? "/OPT:NOICF"
            : "/OPT:ICF";
    if (ownEntry) {
#if defined(_M_ARM64)
        // ARM64 VCRuntime memory routines can pull in CRT initialization and the C heap.
        lldArguments.emplace_back("/ALTERNATENAME:memcpy=joyeer_windows_move_memory");
        lldArguments.emplace_back("/ALTERNATENAME:memmove=joyeer_windows_move_memory");
        lldArguments.emplace_back("/ALTERNATENAME:memset=joyeer_windows_fill_memory");
        lldArguments.emplace_back("/ALTERNATENAME:memcmp=joyeer_windows_compare_memory");
#else
        // The x64 VCRuntime memory routines need no startup.
        lldArguments.emplace_back("libvcruntime.lib");
#endif
        lldArguments.emplace_back("/ENTRY:joyeer_start");
    } else {
        // Pull in the wrapper before LLD selects the CRT startup; leave unrelated members lazy.
        lldArguments.emplace_back("/INCLUDE:joyeer_runtime_crt_startup_anchor");
    }
    lldArguments.emplace_back(optimizeReferences);
    lldArguments.emplace_back(foldIdenticalCode);
    if (options.debugInfo.emitLineTables) {
        if (options.debugInfo.format == DebugInfoFormat::codeView) {
            lldArguments.emplace_back("/DEBUG:FULL");
            lldArguments.emplace_back("/PDB:" + utf8Path(pdbFile));
            lldArguments.emplace_back("/PDBALTPATH:%_PDB%");
        } else {
            lldArguments.emplace_back("/DEBUG:DWARF");
        }
    }
#elif defined(__APPLE__)
#if !defined(__aarch64__) && !defined(__arm64__)
#error "Joyeer supports native macOS ARM64 builds only"
#endif
    std::vector<std::string> lldArguments {
        "ld64.lld",
        "-arch",
        "arm64",
        "-platform_version",
        "macos",
        options.deploymentTarget,
        options.sdkVersion,
        "-dynamic",
        "-undefined",
        "error",
        "-syslibroot",
        utf8Path(options.sdkRoot),
        "-o",
        outputPath,
        objectPath,
    };
    if (options.optimizationLevel != OptimizationLevel::O0) {
        lldArguments.emplace_back("-dead_strip");
    }
#else
    std::vector<std::string> lldArguments {
        "clang",
        "-fuse-ld=lld",
        "-no-pie",
        objectPath,
        "-o",
        outputPath,
    };
#endif
#if !defined(_WIN32) && !defined(__APPLE__)
    lldArguments.emplace_back("-Wl,--start-group");
#endif
    for (const auto& directory : librarySearchPaths) {
#if defined(_WIN32)
        lldArguments.push_back("/LIBPATH:" + utf8Path(directory));
#else
        lldArguments.push_back("-L" + utf8Path(directory));
#endif
    }
    for (const auto& input : options.nativeLinkInputs) {
        if (const auto* file = std::get_if<std::filesystem::path>(&input)) {
            lldArguments.push_back(utf8Path(absoluteNormalized(*file)));
        } else {
            const auto& name = std::get<std::string>(input);
#if defined(_WIN32)
            lldArguments.push_back(name + ".lib");
#elif defined(__APPLE__)
            const auto joined = "-l" + name;
            // These LLD 22.1.8 options take precedence over the joined -l.
            // Use -needed-l only for collisions; it overrides dylib dead stripping.
            const bool reserved = joined == "-load_hidden" || joined == "-lazy_framework" ||
                    joined == "-lazy_library" || joined.starts_with("-lazy-l") || joined == "-lto_library";
            lldArguments.push_back(reserved ? "-needed-l" + name : joined);
#else
            lldArguments.push_back("-Wl,-l," + name);
#endif
        }
    }
    lldArguments.push_back(runtimePath);
#if defined(_WIN32)
    lldArguments.insert(lldArguments.end(), platformLibraries.begin(), platformLibraries.end());
#elif defined(__APPLE__)
    lldArguments.emplace_back("-lSystem");
#endif
#if !defined(_WIN32) && !defined(__APPLE__)
    // Native libraries can reference runtime allocation helpers.
    lldArguments.emplace_back("-Wl,--end-group");
    // Tasks start threads through pthread. glibc 2.34 and later and musl keep it in libc and the
    // library is empty there; older glibc needs it (decision 0018).
    if (options.usesThreads) lldArguments.emplace_back("-lpthread");
#endif
    std::vector<const char*> rawLldArguments;
    rawLldArguments.reserve(lldArguments.size());
    for (const auto& argument : lldArguments) {
        rawLldArguments.push_back(argument.c_str());
    }
    const JoyeerBackendLinkOptions linkOptions {
        JOYEER_BACKEND_ABI_VERSION,
        sizeof(JoyeerBackendLinkOptions),
        rawLldArguments.data(),
        rawLldArguments.size(),
    };
    backendDiagnostic = {};
#if defined(_WIN32)
    const auto linkStatus = joyeer_backend_link_coff(
#elif defined(__APPLE__)
    const auto linkStatus = joyeer_backend_link_macho(
#else
    const auto linkStatus = joyeer_backend_link_elf(
#endif
            &linkOptions,
            collectBackendDiagnostic,
            &backendDiagnostic);
    auto cleanupFailedOutput = [&]() {
        std::error_code error;
        std::filesystem::remove(options.outputFile, error);
#if defined(_WIN32)
        error.clear();
        std::filesystem::remove(pdbFile, error);
#elif defined(__APPLE__)
        error.clear();
        std::filesystem::remove_all(dsymDirectory, error);
#endif
    };
    if (linkStatus != JOYEER_BACKEND_SUCCESS ||
        !isNonemptyRegularFile(options.outputFile)) {
        cleanupFailedOutput();
        report(
                linkStatus == JOYEER_BACKEND_FILE_ERROR
                        ? LinkDiagnosticId::fileError
                        : LinkDiagnosticId::toolFailure,
                "embedded native backend failed to link the executable" +
                        (backendDiagnostic.message.empty()
                                ? std::string()
                                : ":\n" + backendDiagnostic.message));
        cleanupTemporary();
        return result;
    }
#if defined(_WIN32)
    cleanupTemporary();
    if (options.debugInfo.emitLineTables &&
        options.debugInfo.format == DebugInfoFormat::codeView) {
        if (!isNonemptyRegularFile(pdbFile)) {
            cleanupFailedOutput();
            report(
                    LinkDiagnosticId::toolFailure,
                    "native linker did not produce the expected CodeView PDB '" +
                        utf8Path(pdbFile) + "'");
            return result;
        }
        result.debugArtifact = pdbFile;
    } else if (options.debugInfo.emitLineTables) {
        result.debugArtifact = options.outputFile;
    }
#elif defined(__APPLE__)
    if (options.debugInfo.emitLineTables) {
        auto logFile = base;
        logFile += ".log";
        const std::vector<std::filesystem::path> dsymutilArguments {
            options.outputFile,
            "-o",
            dsymDirectory,
        };
        const auto process = runProcess(
                options.debugSymbolTool,
                dsymutilArguments,
                logFile,
                "dsymutil");
        const auto toolOutput = readText(logFile);
        filesystemError.clear();
        std::filesystem::remove(logFile, filesystemError);
        const auto dsymBinary = dsymDirectory / "Contents" / "Resources" / "DWARF" /
                options.outputFile.filename();
        if (process.exitCode != 0 || !process.launchError.empty() ||
            !isNonemptyRegularFile(dsymBinary)) {
            cleanupFailedOutput();
            cleanupTemporary();
            report(
                    LinkDiagnosticId::toolFailure,
                    "dsymutil failed to create the expected dSYM bundle '" +
                        utf8Path(dsymDirectory) + "'" +
                            (process.launchError.empty()
                                    ? std::string()
                                    : ":\n" + process.launchError) +
                            (toolOutput.empty() ? std::string() : ":\n" + toolOutput));
            return result;
        }
        result.debugArtifact = dsymDirectory;
    }
    cleanupTemporary();
#else
    cleanupTemporary();
    if (options.debugInfo.emitLineTables) {
        result.debugArtifact = options.outputFile;
    }
#endif
    return result;
}

const char* diagnosticName(LinkDiagnosticId id) {
    switch (id) {
        case LinkDiagnosticId::missingEntryPoint: return "linker.missing-entry-point";
        case LinkDiagnosticId::missingTool: return "linker.missing-tool";
        case LinkDiagnosticId::fileError: return "linker.file-error";
        case LinkDiagnosticId::toolFailure: return "linker.tool-failure";
    }
    return "linker.unknown";
}

std::string dump(const std::vector<LinkDiagnostic>& diagnostics) {
    std::ostringstream out;
    for (const auto& diagnostic : diagnostics) {
        out << diagnosticName(diagnostic.id) << ": " << diagnostic.message << '\n';
    }
    return out.str();
}

} // namespace joyeer::native
