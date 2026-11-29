#include "sccache_launcher_core.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <shellapi.h>
#include <windows.h>
#else
#include <cerrno>
#include <spawn.h>
#include <sys/wait.h>
extern char **environ;
#endif

namespace {

using namespace spantui::sccache_launcher;

#ifdef _WIN32
std::string wideToUtf8(std::wstring_view wide)
{
    if (wide.empty()) {
        return {};
    }
    const int needed =
        WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) {
        return {};
    }
    std::string out(static_cast<std::size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

std::wstring utf8ToWide(std::string_view utf8)
{
    if (utf8.empty()) {
        return {};
    }
    const int needed = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (needed <= 0) {
        return {};
    }
    std::wstring out(static_cast<std::size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), needed);
    return out;
}

std::string getEnvUtf8(const wchar_t *name)
{
    const DWORD needed = GetEnvironmentVariableW(name, nullptr, 0);
    if (needed == 0) {
        return {};
    }
    std::wstring buf(static_cast<std::size_t>(needed), L'\0');
    const DWORD written = GetEnvironmentVariableW(name, buf.data(), needed);
    if (written == 0 || written >= needed) {
        return {};
    }
    buf.resize(static_cast<std::size_t>(written));
    return wideToUtf8(buf);
}
#endif

bool readFileBytes(const std::string &path, std::string *out)
{
#ifdef _WIN32
    const std::wstring wpath = utf8ToWide(path);
    std::FILE *fp = _wfopen(wpath.c_str(), L"rb");
#else
    std::FILE *fp = std::fopen(path.c_str(), "rb");
#endif
    if (fp == nullptr) {
        return false;
    }
    out->clear();
    char buffer[8192];
    for (;;) {
        const std::size_t n = std::fread(buffer, 1, sizeof(buffer), fp);
        if (n > 0) {
            out->append(buffer, n);
        }
        if (n < sizeof(buffer)) {
            const bool hadError = std::ferror(fp) != 0;
            std::fclose(fp);
            return !hadError;
        }
    }
}

bool writeFileBytes(const std::string &path, std::string_view content)
{
#ifdef _WIN32
    const std::wstring wpath = utf8ToWide(path);
    std::FILE *fp = _wfopen(wpath.c_str(), L"wb");
#else
    std::FILE *fp = std::fopen(path.c_str(), "wb");
#endif
    if (fp == nullptr) {
        return false;
    }
    const std::size_t written = content.empty() ? 0 : std::fwrite(content.data(), 1, content.size(), fp);
    const int closed = std::fclose(fp);
    return written == content.size() && closed == 0;
}

struct ParsedArgs {
    std::string sourceDir;
    std::string binaryDir;
    std::string basedirsFile;
    std::string depFile;
    std::string inputFile;
    std::size_t childStart = 0;
};

bool parseArguments(const std::vector<std::string> &args, ParsedArgs *out)
{
    std::size_t i = 1;
    bool foundSeparator = false;
    while (i < args.size()) {
        const std::string_view arg = args[i];
        if (arg == "--") {
            foundSeparator = true;
            ++i;
            break;
        }
        constexpr std::string_view kSourcePrefix = "--source-dir=";
        constexpr std::string_view kBinaryPrefix = "--binary-dir=";
        constexpr std::string_view kBaseDirsPrefix = "--basedirs-file=";
        if (arg.rfind(kSourcePrefix, 0) == 0) {
            out->sourceDir = std::string(arg.substr(kSourcePrefix.size()));
        } else if (arg.rfind(kBinaryPrefix, 0) == 0) {
            out->binaryDir = std::string(arg.substr(kBinaryPrefix.size()));
        } else if (arg.rfind(kBaseDirsPrefix, 0) == 0) {
            out->basedirsFile = std::string(arg.substr(kBaseDirsPrefix.size()));
        } else {
            return false;
        }
        ++i;
    }
    if (!foundSeparator || i >= args.size()) {
        return false;
    }
    out->childStart = i;

    // Inspect compiler arguments (after sccache executable at childStart).
    constexpr std::string_view kDepFileEq = "--dependency-file=";
    for (std::size_t j = i + 1; j < args.size(); ++j) {
        const std::string_view arg = args[j];
        if (arg == "-MF" && j + 1 < args.size()) {
            out->depFile = args[++j];
        } else if (arg.size() > 3 && arg.rfind("-MF", 0) == 0) {
            out->depFile = std::string(arg.substr(3));
        } else if (arg == "--dependency-file" && j + 1 < args.size()) {
            out->depFile = args[++j];
        } else if (arg.rfind(kDepFileEq, 0) == 0) {
            out->depFile = std::string(arg.substr(kDepFileEq.size()));
        } else if (arg == "-c" && j + 1 < args.size() && !args[j + 1].empty() && args[j + 1][0] != '-') {
            out->inputFile = args[++j];
        } else if (arg.size() > 2 && arg.rfind("-c", 0) == 0) {
            out->inputFile = std::string(arg.substr(2));
        }
    }
    return true;
}

#ifdef _WIN32
int runChildWindows(const std::vector<std::wstring> &childArgs)
{
    std::wstring commandLine;
    for (std::size_t i = 0; i < childArgs.size(); ++i) {
        if (i > 0) {
            commandLine.push_back(L' ');
        }
        commandLine.append(quoteWindowsArg(childArgs[i]));
    }

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};

    std::vector<wchar_t> mutableCmd(commandLine.begin(), commandLine.end());
    mutableCmd.push_back(L'\0');

    if (!CreateProcessW(nullptr, mutableCmd.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi)) {
        std::fprintf(stderr, "spantui-sccache-launcher: CreateProcessW failed (error %lu)\n",
                     static_cast<unsigned long>(GetLastError()));
        return 127;
    }

    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD exitCode = 1;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return static_cast<int>(exitCode);
}
#else
int runChildPosix(const std::vector<std::string> &args, std::size_t childStart)
{
    std::vector<char *> argvPtrs;
    argvPtrs.reserve(args.size() - childStart + 1);
    for (std::size_t i = childStart; i < args.size(); ++i) {
        argvPtrs.push_back(const_cast<char *>(args[i].c_str()));
    }
    argvPtrs.push_back(nullptr);

    pid_t pid = 0;
    const int spawnErr = posix_spawnp(&pid, argvPtrs[0], nullptr, nullptr, argvPtrs.data(), environ);
    if (spawnErr != 0) {
        std::fprintf(stderr, "spantui-sccache-launcher: posix_spawnp(%s) failed (errno %d)\n", argvPtrs[0], spawnErr);
        return 127;
    }

    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) {
            return 1;
        }
    }
    if (WIFEXITED(status)) {
        return WEXITSTATUS(status);
    }
    if (WIFSIGNALED(status)) {
        return 128 + WTERMSIG(status);
    }
    return 1;
}
#endif

} // namespace

int main(int argc, char **argv)
{
#ifdef _WIN32
    (void)argc;
    (void)argv;
    int wideArgc = 0;
    LPWSTR *wideArgv = CommandLineToArgvW(GetCommandLineW(), &wideArgc);
    if (wideArgv == nullptr || wideArgc <= 0) {
        return 2;
    }
    std::vector<std::wstring> wideArgs;
    std::vector<std::string> utf8Args;
    wideArgs.reserve(static_cast<std::size_t>(wideArgc));
    utf8Args.reserve(static_cast<std::size_t>(wideArgc));
    for (int i = 0; i < wideArgc; ++i) {
        wideArgs.emplace_back(wideArgv[i]);
        utf8Args.emplace_back(wideToUtf8(wideArgv[i]));
    }
    LocalFree(wideArgv);
#else
    std::vector<std::string> utf8Args;
    utf8Args.reserve(static_cast<std::size_t>(argc));
    for (int i = 0; i < argc; ++i) {
        utf8Args.emplace_back(argv[i]);
    }
#endif

    ParsedArgs parsed;
    if (!parseArguments(utf8Args, &parsed)) {
        std::fprintf(stderr,
                     "usage: spantui-sccache-launcher --source-dir=<SRC> --binary-dir=<BIN> "
                     "[--basedirs-file=<FILE>] -- <sccache> <compiler> [args...]\n");
        return 2;
    }

    // Disable sccache's preprocessor cache mode (SCCACHE_DIRECT) if unset: its
    // manifest records absolute header paths from the originating checkout, so
    // cross-worktree builds with SCCACHE_BASEDIRS would falsely hit stale headers.
#ifdef _WIN32
    if (getEnvUtf8(L"SCCACHE_DIRECT").empty()) {
        SetEnvironmentVariableW(L"SCCACHE_DIRECT", L"false");
    }
    std::vector<std::wstring> childWideArgs(wideArgs.begin() + static_cast<std::ptrdiff_t>(parsed.childStart),
                                            wideArgs.end());
    const int exitCode = runChildWindows(childWideArgs);
#else
    setenv("SCCACHE_DIRECT", "false", 0);
    const int exitCode = runChildPosix(utf8Args, parsed.childStart);
#endif

    if (exitCode != 0 || parsed.depFile.empty()) {
        return exitCode;
    }

    std::string depContent;
    if (!readFileBytes(parsed.depFile, &depContent) || depContent.empty()) {
        return 0;
    }

    std::string basedirsPath = parsed.basedirsFile;
    if (basedirsPath.empty()) {
#ifdef _WIN32
        const std::string sccacheDir = getEnvUtf8(L"SCCACHE_DIR");
#else
        const char *envDir = std::getenv("SCCACHE_DIR");
        const std::string sccacheDir = (envDir != nullptr) ? std::string(envDir) : std::string();
#endif
        if (!sccacheDir.empty()) {
            basedirsPath = normalizeForwardPath(sccacheDir) + "/spantui-basedirs.txt";
        }
    }

    std::vector<BaseDirEntry> entries;
    if (!basedirsPath.empty()) {
        std::string basedirsContent;
        if (readFileBytes(basedirsPath, &basedirsContent)) {
            entries = parseBaseDirsFile(basedirsContent);
        }
    }

#ifdef _WIN32
    constexpr bool kCaseInsensitive = true;
#else
    constexpr bool kCaseInsensitive = false;
#endif

    std::string rewritten;
    if (rewriteDepfileContent(depContent, parsed.sourceDir, parsed.binaryDir, parsed.inputFile, entries,
                              kCaseInsensitive, &rewritten)) {
        if (!writeFileBytes(parsed.depFile, rewritten)) {
            std::fprintf(stderr, "spantui-sccache-launcher: failed to rewrite depfile %s\n", parsed.depFile.c_str());
            return 1;
        }
    }
    return 0;
}
