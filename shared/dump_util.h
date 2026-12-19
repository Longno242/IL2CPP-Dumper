#pragma once
// Shared helpers for the static EXE and the runtime DLL.
#include "../IL2CPP Dumper Exe/version.h"

#include <windows.h>
#include <shlobj.h>
#include <shellapi.h>

#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <sstream>
#include <string>

namespace dump_util {

inline const char* IssuesNewUrl() {
    return "https://github.com/" DUMPER_REPO_OWNER "/" DUMPER_REPO_NAME "/issues/new";
}

inline const char* DumperArchLabel() {
#if defined(_WIN64)
    return "x64";
#else
    return "x86";
#endif
}

inline std::string UrlEncode(const std::string& s) {
    std::ostringstream os;
    os << std::hex << std::uppercase;
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            os << static_cast<char>(c);
        } else if (c == ' ') {
            os << "%20";
        } else {
            os << '%' << std::setw(2) << std::setfill('0') << static_cast<int>(c);
        }
    }
    return os.str();
}

inline std::string SanitizeFolderName(std::string name) {
    if (name.size() > 4) {
        const std::string ext = name.substr(name.size() - 4);
        if (ext == ".exe" || ext == ".dll" || ext == ".EXE" || ext == ".DLL") {
            name.resize(name.size() - 4);
        }
    }
    for (char& c : name) {
        if (c < 32 || c == '<' || c == '>' || c == ':' || c == '"' ||
            c == '/' || c == '\\' || c == '|' || c == '?' || c == '*') {
            c = '_';
        }
    }
    while (!name.empty() && (name.back() == ' ' || name.back() == '.')) name.pop_back();
    if (name.empty()) name = "unknown-game";
    return name;
}

inline std::string GameNameFromAssemblyPath(const std::string& assembly_path) {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path p(assembly_path);
    fs::path folder = p.parent_path();
    std::string name = folder.filename().string();
    // GameAssembly.dll sits in the game root; skip generic folder names.
    if (name.empty() || name == "." || name == ".." ||
        name == "Game" || name == "Binaries" || name == "bin") {
        if (folder.has_parent_path()) name = folder.parent_path().filename().string();
    }
    return SanitizeFolderName(name);
}

inline std::string GameNameFromCurrentProcess() {
    char buf[MAX_PATH]{};
    if (!GetModuleFileNameA(nullptr, buf, MAX_PATH)) return "unknown-game";
    return SanitizeFolderName(std::filesystem::path(buf).stem().string());
}

inline std::string StampCompact() {
    const auto t = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm tm{};
    localtime_s(&tm, &t);
    std::ostringstream os;
    os << std::put_time(&tm, "%Y-%m-%d-%H%M");
    return os.str();
}

inline std::string MakeStampedDumpDir(const std::string& base, const std::string& game) {
    namespace fs = std::filesystem;
    const fs::path dir = fs::path(base) / (SanitizeFolderName(game) + "-" + StampCompact());
    std::error_code ec;
    fs::create_directories(dir, ec);
    return dir.string();
}

inline std::string DesktopGameDumpDir() {
    char desktop[MAX_PATH]{};
    if (SUCCEEDED(SHGetFolderPathA(nullptr, CSIDL_DESKTOP, nullptr, SHGFP_TYPE_CURRENT, desktop))) {
        return std::string(desktop) + "\\GameDump";
    }
    return "C:\\GameDump";
}

// Copy the newest prior dump's Index.json into dest so Diff.txt still works
// across timestamped folders.
inline bool SeedPreviousIndex(const std::string& base, const std::string& game,
                              const std::string& dest, const std::function<void(const std::string&)>& log) {
    namespace fs = std::filesystem;
    const std::string prefix = SanitizeFolderName(game) + "-";
    const fs::path destPath(dest);
    fs::path best;
    std::filesystem::file_time_type bestTime{};
    bool any = false;
    std::error_code ec;
    if (!fs::exists(base, ec) || !fs::is_directory(base, ec)) return false;
    for (auto& ent : fs::directory_iterator(base, ec)) {
        if (ec) break;
        if (!ent.is_directory(ec)) continue;
        const std::string name = ent.path().filename().string();
        if (name.rfind(prefix, 0) != 0) continue;
        if (fs::equivalent(ent.path(), destPath, ec)) continue;
        const fs::path idx = ent.path() / "Index.json";
        if (!fs::exists(idx, ec)) continue;
        const auto wt = fs::last_write_time(idx, ec);
        if (!any || wt > bestTime) {
            best = idx;
            bestTime = wt;
            any = true;
        }
    }
    if (!any) return false;
    fs::copy_file(best, destPath / "Index.json", fs::copy_options::overwrite_existing, ec);
    if (ec) return false;
    if (log) log("[*] Diff will compare against " + best.parent_path().string());
    return true;
}

inline uint16_t ReadPeMachine(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return 0;
    char dos[64]{};
    in.read(dos, 64);
    if (in.gcount() < 64 || dos[0] != 'M' || dos[1] != 'Z') return 0;
    uint32_t lfanew = 0;
    std::memcpy(&lfanew, dos + 0x3C, 4);
    in.seekg(lfanew);
    uint32_t sig = 0;
    in.read(reinterpret_cast<char*>(&sig), 4);
    if (sig != 0x00004550) return 0;
    uint16_t machine = 0;
    in.read(reinterpret_cast<char*>(&machine), 2);
    return in ? machine : 0;
}

inline const char* PeArchLabel(uint16_t machine) {
    if (machine == 0x14C) return "x86";
    if (machine == 0x8664) return "x64";
    if (machine == 0xAA64) return "arm64";
    return "unknown";
}

// Static dump can read either PE; the warning is for later DLL injection.
inline std::string ArchHint(const std::string& assembly_path) {
    const uint16_t m = ReadPeMachine(assembly_path);
    if (!m) return {};
    const bool pe32 = m == 0x14C;
    const bool pe64 = m == 0x8664 || m == 0xAA64;
    const bool dump64 = sizeof(void*) == 8;
    std::ostringstream os;
    os << "GameAssembly is " << PeArchLabel(m) << " (this exe is " << DumperArchLabel() << ")";
    if (pe32 && dump64) {
        os << " — static dump is fine; inject dumper-x86.dll for a live dump";
    } else if (pe64 && !dump64) {
        os << " — static dump is fine; inject dumper-x64.dll for a live dump";
    }
    return os.str();
}

inline bool LooksEncryptedMetadata(const std::string& err) {
    return err.find("encrypted") != std::string::npos ||
           err.find("bad magic") != std::string::npos ||
           err.find("bad sanity") != std::string::npos;
}

inline bool LooksWriteError(const std::string& err) {
    return err.find("cant write") != std::string::npos ||
           err.find("cant open") != std::string::npos;
}

inline std::string NewIssueUrl(const std::string& game, const std::string& tool,
                               const std::string& error) {
    std::string err = error;
    if (err.size() > 500) err = err.substr(0, 500) + "...";
    const std::string title = "[dump failed] " + game + " (" + tool + ")";
    std::ostringstream body;
    body << "**Game:** " << game << "\n"
         << "**Dumper:** " << DUMPER_VERSION << " " << tool << " (" << DumperArchLabel() << ")\n"
         << "**Error:**\n```\n" << err << "\n```\n\n"
         << "Please add Unity version and whether you tried the other binary (static EXE vs runtime DLL).\n";
    return std::string(IssuesNewUrl()) +
           "?title=" + UrlEncode(title) + "&body=" + UrlEncode(body.str());
}

inline void OpenInBrowser(const std::string& url) {
    ShellExecuteA(nullptr, "open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

// `runtimeFailed` = the live DLL already failed (do not suggest trying it again).
inline void LogDumpFailureHelp(const std::function<void(const std::string&)>& log,
                               const std::string& game,
                               const std::string& tool,
                               const std::string& error,
                               bool runtimeFailed,
                               bool openBrowser) {
    if (!log) return;
    const std::string gameName = game.empty() ? std::string("unknown-game") : game;
    const std::string url = NewIssueUrl(gameName, tool, error);

    if (LooksWriteError(error)) {
        log("[!] could not write the dump folder (disk / permission). that is not an IL2CPP parse failure.");
        return;
    }

    if (!runtimeFailed && LooksEncryptedMetadata(error)) {
        log("[!] metadata on disk is encrypted or not IL2CPP — the static EXE cannot dump this game.");
        log("[!] inject the matching runtime DLL (dumper-x64.dll / dumper-x86.dll) after the game reaches the menu.");
        log("[!] if the DLL also fails, open a GitHub issue and name the game:");
    } else if (!runtimeFailed) {
        log("[!] static dump failed. try the runtime DLL on the running game.");
        log("[!] if the DLL also cannot dump this title, open a GitHub issue and name the game:");
    } else {
        log("[!] this game could not be dumped even with the runtime DLL.");
        log("[!] please open a GitHub issue so it can be looked at:");
    }
    log(std::string("    Game: ") + gameName);
    log(std::string("    Dumper: v") + DUMPER_VERSION + " " + tool + " (" + DumperArchLabel() + ")");
    if (!error.empty()) log(std::string("    Error: ") + error);
    log(std::string("    ") + url);

    // Only auto-open the issue form when the live DLL already failed.
    // Static failures should try the DLL first.
    if (openBrowser && runtimeFailed) OpenInBrowser(url);
}

} // namespace dump_util
