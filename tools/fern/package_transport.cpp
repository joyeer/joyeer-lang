#include "package_transport_process.h"

#include <algorithm>
#include <charconv>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#if defined(_WIN32)
#define NOMINMAX
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace {

using namespace fern::transport;
constexpr std::uint64_t maxFile = 16 * 1024 * 1024;
constexpr std::uint64_t maxExpanded = 64 * 1024 * 1024;
constexpr std::size_t maxFiles = 1024;

struct Scratch {
    fs::path directory;
    explicit Scratch(const fs::path& parent) {
#if defined(_WIN32)
        const auto token = std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64());
        for (int attempt = 0; attempt < 128; ++attempt) {
            const auto candidate = parent / (L"transport-" + token + L"-" + std::to_wstring(attempt));
            if (CreateDirectoryW(candidate.c_str(), nullptr)) {
                directory = candidate;
                return;
            }
            if (GetLastError() != ERROR_ALREADY_EXISTS) break;
        }
        throw std::runtime_error("cannot claim private transport storage");
#else
        auto suffix = (parent / "transport-XXXXXX").string();
        if (mkdtemp(suffix.data()) == nullptr) throw std::runtime_error("cannot claim private transport storage");
        directory = suffix;
#endif
    }
    ~Scratch() {
        std::error_code error;
        fs::remove_all(directory, error);
        if (error) std::cerr << "fern package transport: could not remove private transport storage\n";
    }
};

std::string readBounded(const fs::path& path, std::uint64_t limit) {
    const auto size = fs::file_size(path);
    if (size > limit) throw std::runtime_error("transport output exceeds its byte limit");
    std::ifstream input(path, std::ios::binary);
    std::string contents(static_cast<std::size_t>(size), '\0');
    if (!input.read(contents.data(), static_cast<std::streamsize>(size)) ||
        input.peek() != std::char_traits<char>::eof() || input.bad()) {
        throw std::runtime_error("cannot read complete transport output");
    }
    return contents;
}

void boundGitStore(const fs::path& directory) {
    std::uint64_t remaining = maxDownload;
    for (const auto& entry : fs::recursive_directory_iterator(directory / "objects")) {
        const auto status = entry.symlink_status();
        if (fs::is_directory(status)) continue;
        if (!fs::is_regular_file(status)) throw std::runtime_error("Git object storage contains a nonregular entry");
        const auto bytes = entry.file_size();
        if (bytes > remaining) throw std::runtime_error("Git object storage exceeds 32 MiB");
        remaining -= bytes;
    }
}

#if !defined(_WIN32)
} // namespace

void fern::transport::run(std::vector<std::string> arguments, const fs::path& directory, const fs::path& output,
         Clock::time_point deadline) {
    if (Clock::now() >= deadline) throw std::runtime_error("package transport timed out");
    std::vector<char*> argv;
    for (auto& arg : arguments) argv.push_back(arg.data());
    argv.push_back(nullptr);
    std::string home = "HOME=" + directory.string();
    char path[] = "PATH=/usr/bin:/bin";
    char locale[] = "LC_ALL=C";
    char config[] = "GIT_CONFIG_NOSYSTEM=1";
    char global[] = "GIT_CONFIG_GLOBAL=/dev/null";
    char prompts[] = "GIT_TERMINAL_PROMPT=0";
    char protocol[] = "GIT_PROTOCOL_FROM_USER=0";
    char* environment[] = {path, locale, home.data(), config, global, prompts, protocol, nullptr};
    const int file = open(output.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
    const int null = open("/dev/null", O_RDWR | O_CLOEXEC);
    if (file < 0 || null < 0) {
        if (file >= 0) close(file);
        if (null >= 0) close(null);
        throw std::runtime_error("cannot open transport subprocess streams");
    }
    const pid_t pid = fork();
    if (pid == 0) {
        const rlimit limit{maxDownload, maxDownload};
        if (setpgid(0, 0) != 0 || chdir(directory.c_str()) != 0 ||
            setrlimit(RLIMIT_FSIZE, &limit) != 0 || dup2(null, STDIN_FILENO) < 0 ||
            dup2(file, STDOUT_FILENO) < 0 || dup2(null, STDERR_FILENO) < 0) _exit(125);
        execve(argv[0], argv.data(), environment);
        _exit(125);
    }
    close(file);
    close(null);
    if (pid < 0) throw std::runtime_error("cannot start package transport subprocess");
    int status = 0;
    for (;;) {
        const auto waited = waitpid(pid, &status, WNOHANG);
        if (waited == pid) break;
        if (waited < 0 && errno != EINTR) throw std::runtime_error("cannot reap package transport subprocess");
        if (Clock::now() >= deadline) {
            kill(-pid, SIGKILL);
            kill(pid, SIGKILL);
            while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
            throw std::runtime_error("package transport timed out");
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        throw std::runtime_error("transport subprocess failed: " + fs::path(arguments.front()).filename().string());
    }
}

namespace {

std::string utf8Path(const fs::path& path) { return path.string(); }
#endif

std::string configuredCa() {
#if defined(_WIN32)
    if (GetEnvironmentVariableW(L"FERN_PACKAGE_CA_BUNDLE", nullptr, 0) == 0) {
        if (GetLastError() == ERROR_ENVVAR_NOT_FOUND) return {};
        throw std::runtime_error("cannot read FERN_PACKAGE_CA_BUNDLE");
    }
    const auto file = configuredToolPath(L"FERN_PACKAGE_CA_BUNDLE");
#else
    const char* configured = std::getenv("FERN_PACKAGE_CA_BUNDLE");
    if (configured == nullptr) return {};
    const fs::path file = configured;
#endif
    if (!file.is_absolute() || !fs::is_regular_file(file)) {
        throw std::runtime_error("FERN_PACKAGE_CA_BUNDLE must name an absolute regular CA file");
    }
    return utf8Path(file);
}

void validateRegistryHeaders(const std::string& headers) {
    std::string_view contents(headers);
    std::string_view response;
    while (!contents.empty()) {
        const auto end = contents.find("\r\n\r\n");
        if (end == std::string_view::npos) throw std::runtime_error("incomplete registry response headers");
        response = contents.substr(0, end);
        contents.remove_prefix(end + 4);
    }
    if (!response.starts_with("HTTP/")) throw std::runtime_error("missing registry response status");
    const auto status = response.find(' ');
    if (status == std::string_view::npos || response.size() <= status + 4 ||
        response.substr(status + 1, 3) != "200" ||
        (response[status + 4] != ' ' && response[status + 4] != '\r')) {
        throw std::runtime_error("registry response was not HTTP 200");
    }
    bool zip = false;
    bool encodingSeen = false;
    for (auto line = response.find("\r\n"); line != std::string_view::npos;) {
        response.remove_prefix(line + 2);
        line = response.find("\r\n");
        const auto header = response.substr(0, line);
        const auto colon = header.find(':');
        if (colon == std::string_view::npos) throw std::runtime_error("invalid registry response header");
        std::string name(header.substr(0, colon));
        std::transform(name.begin(), name.end(), name.begin(), [](unsigned char ch) {
            return static_cast<char>(std::tolower(ch));
        });
        auto value = header.substr(colon + 1);
        const auto first = value.find_first_not_of(" \t");
        if (first == std::string_view::npos) value = {};
        else value = value.substr(first, value.find_last_not_of(" \t") - first + 1);
        if (name == "content-type") {
            if (zip || value != "application/zip") throw std::runtime_error("registry response must be application/zip");
            zip = true;
        } else if (name == "content-encoding") {
            if (encodingSeen || value != "identity") throw std::runtime_error("registry response must not be encoded");
            encodingSeen = true;
        }
    }
    if (!zip) throw std::runtime_error("registry response must be application/zip");
}

std::string downloadZip(const std::string& origin, const std::string& name, const std::string& version,
                        const fs::path& directory, Clock::time_point deadline) {
    const auto ca = configuredCa();
    const auto data = directory / "registry.zip";
    const auto response = directory / "response";
    const auto curl =
#if defined(_WIN32)
        utf8Path(configuredTool("FERN_PACKAGE_CURL"));
#else
        "/usr/bin/curl";
#endif
    std::vector<std::string> command = {curl, "-q", "--proto", "=https", "--globoff",
        "--max-redirs", "0", "--fail", "--silent", "--max-time", "50", "--connect-timeout", "10",
        "--max-filesize", std::to_string(maxDownload), "--output", "registry.zip", "--dump-header", "response"};
#if defined(_WIN32)
    command.emplace_back("--no-ssl-auto-client-cert");
#endif
    if (!ca.empty()) command.insert(command.end(), {"--cacert", ca});
    command.insert(command.end(), {"--", origin + "/v1/packages/" + name + "/" + version + ".zip"});
    run(std::move(command), directory, directory / "curl-output", deadline);
    validateRegistryHeaders(readBounded(response, 65536));
    return readBounded(data, maxDownload);
}

bool validOid(std::string_view oid) {
    return (oid.size() == 40 || oid.size() == 64) &&
        oid.find_first_not_of("0123456789abcdef") == std::string_view::npos;
}

void appendSize(std::string& bytes, std::uint64_t number) {
    for (int shift = 0; shift < 64; shift += 8) bytes.push_back(static_cast<char>(number >> shift));
}

std::string gitTree(const std::string& url, const std::string& commit, const std::string& subdir,
                    const fs::path& directory, Clock::time_point deadline) {
    if (!validOid(commit)) throw std::runtime_error("Git acquisition requires a full object ID");
    const auto ca = configuredCa();
    const auto output = directory / "git-output";
    const auto client =
#if defined(_WIN32)
        utf8Path(configuredTool("FERN_PACKAGE_GIT"));
#else
        "/usr/bin/git";
#endif
    std::vector<std::string> base = {client, "-c", "protocol.allow=never",
        "-c", "protocol.https.allow=always", "-c",
        "core.hooksPath=" + utf8Path(directory / "disabled-hooks"),
        "-c", "credential.helper=", "-c", "http.followRedirects=false", "-c", "http.sslVerify=true",
        "-c", "fetch.unpackLimit=1", "-c", "fetch.fsckObjects=true", "-c", "gc.auto=0"};
#if defined(_WIN32)
    // Do not let older Schannel builds implicitly select a client certificate.
    base.insert(base.end(), {"-c", "http.sslBackend=openssl"});
#endif
    if (!ca.empty()) {
        base.insert(base.end(), {"-c", "http.sslCAInfo=" + ca});
    }
    const auto git = [&](std::initializer_list<std::string> operation, std::uint64_t limit) {
        auto command = base;
        command.insert(command.end(), operation);
        run(std::move(command), directory, output, deadline);
        return readBounded(output, limit);
    };
    git({"init", "--bare", "--template=", commit.size() == 64 ? "--object-format=sha256" : "--object-format=sha1"}, 8192);
    git({"fetch", "--depth=1", "--no-tags", "--no-recurse-submodules", "--no-auto-maintenance",
        "--no-write-fetch-head", "--", url, commit}, 8192);
    boundGitStore(directory);
    if (git({"cat-file", "-t", commit}, 32) != "commit\n" ||
        git({"rev-parse", "--verify", commit + "^{commit}"}, 65) != commit + "\n") {
        throw std::runtime_error("Git transport did not provide the pinned commit");
    }
    const auto tree = subdir == "." ? commit + "^{tree}" : commit + ":" + subdir;
    if (git({"cat-file", "-t", tree}, 32) != "tree\n") throw std::runtime_error("Git package is not a tree");
    const auto listing = git({"ls-tree", "-rz", "--full-tree", tree}, 2 * 1024 * 1024);
    struct Entry { std::string path; std::string oid; };
    std::vector<Entry> files;
    for (std::size_t start = 0; start < listing.size();) {
        const auto end = listing.find('\0', start);
        const auto tab = listing.find('\t', start);
        if (end == std::string::npos || tab == std::string::npos || tab >= end || files.size() >= maxFiles ||
            end - tab - 1 > 1024 || end == tab + 1) throw std::runtime_error("invalid or oversized Git tree listing");
        const auto meta = std::string_view(listing).substr(start, tab - start);
        if (!(meta.starts_with("100644 blob ") || meta.starts_with("100755 blob ")) ||
            meta.size() != 12 + commit.size() || !validOid(meta.substr(12))) {
            throw std::runtime_error("Git package includes a link, submodule or nonregular file");
        }
        files.push_back({listing.substr(tab + 1, end - tab - 1), std::string(meta.substr(12))});
        start = end + 1;
    }
    std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) { return a.path < b.path; });
    std::string bytes("fern-git-tree-v1");
    bytes.push_back('\0');
    appendSize(bytes, files.size());
    std::uint64_t remaining = maxExpanded;
    for (const auto& file : files) {
        const auto sizeText = git({"cat-file", "-s", file.oid}, 32);
        std::uint64_t size = 0;
        if (sizeText.empty() || sizeText.back() != '\n') throw std::runtime_error("invalid Git blob length");
        const auto last = sizeText.data() + sizeText.size() - 1;
        const auto parsed = std::from_chars(sizeText.data(), last, size);
        if (parsed.ec != std::errc{} || parsed.ptr != last || size > maxFile || size > remaining) {
            throw std::runtime_error("Git package blobs exceed their byte limit");
        }
        const auto blob = git({"cat-file", "blob", file.oid}, size);
        if (blob.size() != size || blob.starts_with("version https://git-lfs.github.com/spec/v1")) {
            throw std::runtime_error("Git package contains a bad blob or LFS pointer");
        }
        appendSize(bytes, file.path.size());
        bytes += file.path;
        appendSize(bytes, blob.size());
        bytes += blob;
        remaining -= size;
    }
    return bytes;
}

bool validRemote(std::string_view value) {
    return value.starts_with("https://") && value.size() > 8 &&
        value.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.:/_-") == std::string_view::npos;
}

bool validRegistryPart(std::string_view value, std::string_view alphabet) {
    return !value.empty() && value.size() <= 63 && value.find_first_not_of(alphabet) == std::string_view::npos;
}

void writeNew(const fs::path& path, std::string_view bytes) {
#if defined(_WIN32)
    const auto file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
        FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file == INVALID_HANDLE_VALUE) throw std::runtime_error("cannot exclusively claim package payload");
    bool complete = true;
    while (!bytes.empty()) {
        DWORD written = 0;
        if (!WriteFile(file, bytes.data(), static_cast<DWORD>(std::min<std::size_t>(bytes.size(), 65536)),
                &written, nullptr) || written == 0) {
            complete = false;
            break;
        }
        bytes.remove_prefix(written);
    }
    if (!CloseHandle(file) || !complete) throw std::runtime_error("cannot write or close package payload");
#else
    const int file = open(path.c_str(), O_CREAT | O_EXCL | O_WRONLY | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (file < 0) throw std::runtime_error("cannot exclusively claim package payload");
    while (!bytes.empty()) {
        const auto written = write(file, bytes.data(), bytes.size());
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) {
            close(file);
            throw std::runtime_error("cannot write package payload");
        }
        bytes.remove_prefix(static_cast<std::size_t>(written));
    }
    if (close(file) != 0) throw std::runtime_error("cannot close package payload");
#endif
}

} // namespace

static int transportMain(const std::vector<std::string>& argv) {
    try {
        if (argv.size() != 7 || argv[1] != "fern-package-v1" || !validRemote(argv[3])) {
            throw std::runtime_error("expected a validated fern-package-v1 request over HTTPS");
        }
        const std::string_view kind = argv[2];
        const auto output = fs::u8path(argv[6]);
        if (!output.is_absolute() || output.filename() != "payload") {
            throw std::runtime_error("package transport requires an absolute private payload path");
        }
        Scratch scratch(output.parent_path());
        const auto deadline = Clock::now() + std::chrono::seconds(60);
        if (kind == "git") {
            writeNew(output, gitTree(argv[3], argv[4], argv[5], scratch.directory, deadline));
        } else if (kind == "registry") {
            if (std::string_view(argv[3]).find('/', 8) != std::string_view::npos ||
                !validRegistryPart(argv[4], "abcdefghijklmnopqrstuvwxyz0123456789-") ||
                !validRegistryPart(argv[5], "0123456789.")) {
                throw std::runtime_error("invalid registry package route");
            }
            writeNew(output, downloadZip(argv[3], argv[4], argv[5], scratch.directory, deadline));
        } else {
            throw std::runtime_error("unrecognized remote package source");
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "fern package transport: " << error.what() << '\n';
        return 1;
    }
}

#if defined(_WIN32)
int wmain(int argc, wchar_t** argv) {
    try {
        std::vector<std::string> arguments;
        for (int index = 0; index < argc; ++index) arguments.push_back(fern::transport::utf8Path(argv[index]));
        return transportMain(arguments);
    } catch (const std::exception& error) {
        std::cerr << "fern package transport: " << error.what() << '\n';
        return 1;
    }
}
#else
int main(int argc, char** argv) {
    return transportMain({argv, argv + argc});
}
#endif
