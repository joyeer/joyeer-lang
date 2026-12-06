#ifndef __joyeer_compiler_options_h__
#define __joyeer_compiler_options_h__

#include "compiler/frontend/platform.h"

#include <charconv>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace joyeer {

enum class OptimizationLevel {
    O0,
    O1,
    O2,
    O3,
};

enum class DebugInfoFormat {
    dwarf,
    codeView,
};

[[nodiscard]] constexpr DebugInfoFormat defaultDebugInfoFormat(
        semantic::TargetPlatform platform = semantic::hostPlatform()) {
    return platform == semantic::TargetPlatform::windows
            ? DebugInfoFormat::codeView
            : DebugInfoFormat::dwarf;
}

struct DebugInfoOptions {
    bool emitLineTables = false;
    DebugInfoFormat format = defaultDebugInfoFormat();
    bool emitVariables = false;
};

enum class OutputMode {
    validate,
    llvmIR,
    object,
    executable,
    runtimeObject,
};

enum class TargetArch {
    x86_64,
    aarch64,
};

[[nodiscard]] constexpr TargetArch hostArch() {
#if defined(__aarch64__) || defined(__arm64__) || defined(_M_ARM64)
    return TargetArch::aarch64;
#elif defined(__x86_64__) || defined(_M_X64)
    return TargetArch::x86_64;
#else
#error "Unsupported host architecture"
#endif
}

struct ParsedTarget {
    TargetArch arch = hostArch();
    semantic::TargetPlatform platform = semantic::hostPlatform();
    std::string environment;
    std::string normalizedTriple;
};

[[nodiscard]] inline bool parseTargetVersion(
        std::string_view text,
        unsigned& major,
        bool& hasMinor) {
    if (text.empty()) return false;
    size_t start = 0;
    size_t parts = 0;
    hasMinor = false;
    while (start <= text.size()) {
        const auto dot = text.find('.', start);
        const auto segment = text.substr(
                start,
                dot == std::string_view::npos ? text.size() - start : dot - start);
        if (segment.empty() || parts >= 3) return false;
        if (segment.size() > 1 && segment.front() == '0') return false;
        unsigned value = 0;
        const auto [ptr, ec] = std::from_chars(segment.data(), segment.data() + segment.size(), value);
        if (ec != std::errc() || ptr != segment.data() + segment.size()) return false;
        if (parts == 0) {
            if (value == 0 || value > 65535u) return false;
            major = value;
        } else {
            if (value > 255u) return false;
            if (parts == 1) hasMinor = true;
        }
        ++parts;
        if (dot == std::string_view::npos) break;
        start = dot + 1;
    }
    return major > 0;
}

[[nodiscard]] inline std::optional<ParsedTarget> parseTargetTriple(
        std::string_view input,
        std::string_view defaultMacosDeploymentTarget = {}) {
    std::vector<std::string_view> parts;
    size_t start = 0;
    while (start <= input.size()) {
        const auto dash = input.find('-', start);
        const auto piece = input.substr(
                start,
                dash == std::string_view::npos ? input.size() - start : dash - start);
        if (piece.empty()) return std::nullopt;
        parts.push_back(piece);
        if (dash == std::string_view::npos) break;
        start = dash + 1;
    }
    if (parts.size() != 3 && parts.size() != 4) return std::nullopt;

    const auto archPart = parts[0];
    const auto vendorPart = parts[1];
    const auto osPart = parts[2];
    const auto envPart = parts.size() == 4 ? parts[3] : std::string_view {};

    TargetArch arch;
    if (archPart == "x86_64") arch = TargetArch::x86_64;
    else if (archPart == "arm64" || archPart == "aarch64") arch = TargetArch::aarch64;
    else return std::nullopt;

    if (osPart == "windows") {
        if ((vendorPart != "pc" && vendorPart != "unknown") || envPart != "msvc") return std::nullopt;
        const char* archText = arch == TargetArch::x86_64 ? "x86_64" : "aarch64";
        return ParsedTarget {
            arch,
            semantic::TargetPlatform::windows,
            "msvc",
            std::string(archText) + "-" + std::string(vendorPart) + "-windows-msvc",
        };
    }

    if (osPart == "linux") {
        if ((vendorPart != "unknown" && vendorPart != "pc") ||
            (envPart != "gnu" && envPart != "musl")) return std::nullopt;
        const char* archText = arch == TargetArch::x86_64 ? "x86_64" : "aarch64";
        return ParsedTarget {
            arch,
            semantic::TargetPlatform::linux,
            std::string(envPart),
            std::string(archText) + "-" + std::string(vendorPart) + "-linux-" + std::string(envPart),
        };
    }

    if (vendorPart == "apple" && (osPart.starts_with("macosx") || osPart.starts_with("macos"))) {
        if (!envPart.empty()) return std::nullopt;
        const auto prefixLen = osPart.starts_with("macosx") ? 6u : 5u;
        const auto versionPart = osPart.substr(prefixLen);
        std::string version;
        if (versionPart.empty()) {
            version = std::string(defaultMacosDeploymentTarget);
        } else {
            unsigned major = 0;
            bool hasMinor = false;
            if (!parseTargetVersion(versionPart, major, hasMinor)) return std::nullopt;
            version = std::string(versionPart);
        }
        const char* archText = arch == TargetArch::x86_64 ? "x86_64" : "arm64";
        return ParsedTarget {
            arch,
            semantic::TargetPlatform::macos,
            "",
            std::string(archText) + "-apple-macosx" + version,
        };
    }

    if (vendorPart == "apple" && osPart.starts_with("ios")) {
        if (arch != TargetArch::aarch64) return std::nullopt;
        if (!envPart.empty() && envPart != "simulator") return std::nullopt;
        const auto versionPart = osPart.substr(3);
        std::string version;
        if (versionPart.empty()) {
            version = "17.0";
        } else {
            unsigned major = 0;
            bool hasMinor = false;
            if (!parseTargetVersion(versionPart, major, hasMinor) || major < 16) return std::nullopt;
            version = std::string(versionPart);
            if (!hasMinor) version += ".0";
        }
        std::string triple = "arm64-apple-ios" + version;
        if (envPart == "simulator") triple += "-simulator";
        return ParsedTarget {
            TargetArch::aarch64,
            semantic::TargetPlatform::ios,
            std::string(envPart),
            std::move(triple),
        };
    }

    return std::nullopt;
}

[[nodiscard]] inline bool isHostTarget(const ParsedTarget& target) {
    if (target.platform != semantic::hostPlatform() || target.arch != hostArch()) return false;
#if defined(_WIN32)
    return target.environment == "msvc";
#elif defined(__APPLE__)
    return target.environment.empty();
#elif defined(__linux__)
#if defined(__GLIBC__)
    return target.environment == "gnu";
#else
    return target.environment == "musl";
#endif
#else
    return false;
#endif
}

[[nodiscard]] inline std::string macosDeploymentVersionFromTriple(std::string_view triple) {
    constexpr std::string_view marker = "-apple-macosx";
    const auto pos = triple.find(marker);
    if (pos == std::string_view::npos) return {};
    return std::string(triple.substr(pos + marker.size()));
}

[[nodiscard]] inline bool supportsCodeGeneration(const ParsedTarget& target) {
    if (isHostTarget(target)) return true;
#if defined(__APPLE__) && (defined(__aarch64__) || defined(__arm64__))
    if (target.platform == semantic::TargetPlatform::ios && target.arch == TargetArch::aarch64) return true;
#endif
    return false;
}

struct ModuleSources {
    std::string name;
    std::vector<std::filesystem::path> files;
};

using NativeLinkInput = std::variant<std::filesystem::path, std::string>;

[[nodiscard]] inline bool isNativeLibraryName(std::string_view name) {
    const auto alphanumeric = [](char value) {
        return (value >= 'A' && value <= 'Z') || (value >= 'a' && value <= 'z') ||
                (value >= '0' && value <= '9');
    };
    if (name.empty() || !alphanumeric(name.front())) return false;
    for (const char value : name) {
        if (!alphanumeric(value) && value != '_' && value != '.' && value != '+' && value != '-') return false;
    }
    return true;
}

[[nodiscard]] inline bool isModuleName(std::string_view name) {
    bool start = true;
    for (const char character : name) {
        if (character == '.') {
            if (start) return false;
            start = true;
            continue;
        }
        const bool letter = (character >= 'a' && character <= 'z') ||
                            (character >= 'A' && character <= 'Z') ||
                            character == '_';
        if (!letter && (start || character < '0' || character > '9')) return false;
        start = false;
    }
    return !start;
}

struct CompileOptions {
    std::filesystem::path workingDirectory;
    std::filesystem::path outputFile;
    OutputMode outputMode = OutputMode::validate;
    OptimizationLevel optimizationLevel = OptimizationLevel::O2;
    DebugInfoOptions debugInfo;
    std::string moduleName;
    std::vector<std::filesystem::path> sourceFiles;
    std::vector<ModuleSources> modules;
    std::vector<std::string> runtimeModules;
    // Runtime units that may use only scalars (spec 19.4.6); a subset of runtimeModules.
    std::vector<std::string> coreModules;
    std::vector<std::filesystem::path> nativeLibraries;
    // <root>/lib of the running toolchain; used only when standardLibrary is set.
    std::filesystem::path libraryDirectory;
    bool standardLibrary = false;
    // Selects `@platform` functions. Non-host targets are admitted for
    // validation, and supported cross-targets (such as iOS ARM64 on a macOS
    // ARM64 host) also emit target IR and objects.
    semantic::TargetPlatform targetPlatform = semantic::hostPlatform();
    // Normalized LLVM target triple from `--target`; empty selects the host.
    std::string targetTriple;
};

} // namespace joyeer

#endif
