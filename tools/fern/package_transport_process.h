#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace fern::transport {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
inline constexpr std::uint64_t maxDownload = 32 * 1024 * 1024;

#if defined(_WIN32)
fs::path configuredTool(const char* variable);
fs::path configuredToolPath(const wchar_t* variable);
std::string utf8Path(const fs::path& path);
#endif

void run(std::vector<std::string> arguments, const fs::path& directory,
         const fs::path& output, Clock::time_point deadline);

} // namespace fern::transport
