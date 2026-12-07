#pragma once
// Hand-over between the ma4 DLL (inside the game) and Ma4Launcher.exe (outside the game's sandbox): "restart Minecraft
// straight into this world and load the client again".
//
// Minecraft only accepts the `minecraft://?load=<world folder>` link while it is not running (verified: with the game
// open every link is ignored), so the replay's "Play now" button has to close the game, start it again with the link
// and re-inject the DLL. The game cannot do that to itself, the launcher can. They talk through small files in
// %LOCALAPPDATA%\ma4\Launcher (the game process can write there, it is the same place as Logs\latest.log):
//
//   open-world.request   written by the DLL (temp file + rename, so it is never half written)
//   open-world.ack       written by the launcher the moment it has taken the request (content = the request id)
//   open-world.log       the launcher's log of what it did
//
// The launcher takes a request by renaming it, so a window launcher and a background one can never both run it. A request
// older than kMaxAgeSeconds is ignored and the DLL deletes its request when no ack arrives (a launcher started minutes
// later must not restart the game out of the blue).
//
// Header only, plain Win32 + std, ASCII only. Shared by the DLL (src/) and the launcher (launcher/).

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <system_error>

namespace ma4req {

    inline constexpr int kMaxAgeSeconds = 60;
    inline constexpr wchar_t kProtocol[] = L"ma4launcher";

    struct Request {
        std::string id;       // milliseconds since 1970 when the DLL wrote it (also its age)
        std::wstring folder;  // world folder name inside minecraftWorlds, e.g. "Ma4Replay"
        std::wstring dll;     // the ma4.dll that is running (the launcher loads the same file again); may be empty
        bool injectDll = true;
    };

    inline std::string utf8(std::wstring const& w) {
        if (w.empty()) return {};
        const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
        std::string s(static_cast<size_t>(n), '\0');
        WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
        return s;
    }

    inline std::wstring wide(std::string const& s) {
        if (s.empty()) return {};
        const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
        std::wstring w(static_cast<size_t>(n), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
        return w;
    }

    /// "%LOCALAPPDATA%\ma4\Launcher" (created on demand); empty when LOCALAPPDATA is not set.
    inline std::filesystem::path directory() {
        wchar_t buf[MAX_PATH] = {};
        const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH);
        if (n == 0 || n >= MAX_PATH) return {};
        std::filesystem::path dir = std::filesystem::path(buf) / L"ma4" / L"Launcher";
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        return dir;
    }

    inline std::filesystem::path requestPath() { return directory() / L"open-world.request"; }
    inline std::filesystem::path ackPath() { return directory() / L"open-world.ack"; }
    inline std::filesystem::path logPath() { return directory() / L"open-world.log"; }

    inline int64_t nowMs() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    }

    /// Full path of the module this code lives in (the DLL when called from the DLL).
    inline std::wstring thisModulePath() {
        HMODULE mod = nullptr;
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                reinterpret_cast<LPCWSTR>(&thisModulePath), &mod)) {
            return {};
        }
        wchar_t buf[MAX_PATH * 2] = {};
        const DWORD n = GetModuleFileNameW(mod, buf, static_cast<DWORD>(std::size(buf)));
        return std::wstring(buf, n);
    }

    /// DLL side: publishes a request (replacing any older one) and clears the old ack. False when it could not be written.
    inline bool writeRequest(Request& r) {
        namespace fs = std::filesystem;
        const fs::path dir = directory();
        if (dir.empty()) return false;
        std::error_code ec;
        fs::remove(ackPath(), ec);
        r.id = std::to_string(nowMs());
        const fs::path tmp = dir / L"open-world.request.tmp";
        {
            std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
            if (!out) return false;
            out << "ma4-open-world 1\n"
                << "id=" << r.id << "\n"
                << "folder=" << utf8(r.folder) << "\n"
                << "dll=" << utf8(r.dll) << "\n"
                << "inject=" << (r.injectDll ? 1 : 0) << "\n";
            if (!out.good()) return false;
        }
        return MoveFileExW(tmp.c_str(), requestPath().c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
    }

    /// DLL side: true when the launcher has acknowledged this request.
    inline bool isAcknowledged(std::string const& id) {
        std::ifstream in(ackPath(), std::ios::binary);
        if (!in) return false;
        std::string got;
        std::getline(in, got);
        while (!got.empty() && (got.back() == '\r' || got.back() == '\n' || got.back() == ' ')) got.pop_back();
        return got == id;
    }

    /// DLL side: withdraws a request nobody picked up.
    inline void cancelRequest() {
        std::error_code ec;
        std::filesystem::remove(requestPath(), ec);
    }

    /// Launcher side: takes a pending request if there is a fresh one. The file is claimed by renaming it, so exactly one
    /// process gets it. A stale or unreadable request is removed and ignored.
    inline bool takeRequest(Request& out) {
        namespace fs = std::filesystem;
        const fs::path req = requestPath();
        std::error_code ec;
        if (!fs::exists(req, ec)) return false;
        const fs::path taken = directory() / (L"open-world.taken." + std::to_wstring(GetCurrentProcessId()));
        if (!MoveFileExW(req.c_str(), taken.c_str(), MOVEFILE_REPLACE_EXISTING)) return false; // somebody else was faster
        std::ifstream in(taken, std::ios::binary);
        std::string line;
        Request r;
        bool header = false;
        while (in && std::getline(in, line)) {
            while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
            if (line == "ma4-open-world 1") { header = true; continue; }
            const size_t eq = line.find('=');
            if (eq == std::string::npos) continue;
            const std::string key = line.substr(0, eq), val = line.substr(eq + 1);
            if (key == "id") r.id = val;
            else if (key == "folder") r.folder = wide(val);
            else if (key == "dll") r.dll = wide(val);
            else if (key == "inject") r.injectDll = val != "0";
        }
        in.close();
        fs::remove(taken, ec);
        if (!header || r.id.empty() || r.folder.empty()) return false;
        // the folder name goes into a protocol link and a path: only a plain folder name is accepted
        if (r.folder.find_first_of(L"\\/:*?\"<>|&%^ ") != std::wstring::npos || r.folder.find(L"..") != std::wstring::npos) return false;
        const int64_t id = _strtoi64(r.id.c_str(), nullptr, 10);
        const int64_t age = nowMs() - id;
        if (id <= 0 || age > static_cast<int64_t>(kMaxAgeSeconds) * 1000 || age < -5000) return false;
        out = std::move(r);
        return true;
    }

    /// Launcher side: tells the DLL the request was taken.
    inline void writeAck(std::string const& id) {
        std::ofstream out(ackPath(), std::ios::binary | std::ios::trunc);
        out << id << "\n";
    }

} // namespace ma4req
