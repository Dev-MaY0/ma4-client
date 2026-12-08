#include "OpenWorld.h"

#include "client/misc/ReplayWorldExport.h"

#include <shellapi.h>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>

namespace openworld {

    namespace {
        BOOL CALLBACK closeWindowOf(HWND h, LPARAM param) {
            DWORD pid = 0;
            GetWindowThreadProcessId(h, &pid);
            if (pid == static_cast<DWORD>(param) && IsWindowVisible(h)) PostMessageW(h, WM_CLOSE, 0, 0);
            return TRUE;
        }

        bool cancelled(std::atomic<bool> const* c) {
            return c && c->load();
        }

        // sleeps up to ms, returns false when cancelled
        bool nap(int ms, std::atomic<bool> const* c) {
            for (int i = 0; i < ms / 50; ++i) {
                if (cancelled(c)) return false;
                Sleep(50);
            }
            return !cancelled(c);
        }
    } // namespace

    void log(std::wstring const& line) {
        SYSTEMTIME t;
        GetLocalTime(&t);
        wchar_t stamp[32];
        swprintf_s(stamp, L"%02d:%02d:%02d ", t.wHour, t.wMinute, t.wSecond);
        const std::wstring full = std::wstring(stamp) + line;
        std::wprintf(L"%s\n", full.c_str());
        const auto path = ma4req::logPath();
        if (path.empty()) return;
        std::error_code ec;
        // keep the log short: start over when it grows past 256 KiB
        if (std::filesystem::exists(path, ec) && std::filesystem::file_size(path, ec) > 256 * 1024) std::filesystem::remove(path, ec);
        std::ofstream out(path, std::ios::binary | std::ios::app);
        if (out) out << ma4req::utf8(full) << "\n";
    }

    // `force`: write it even when the folder exists. "Play now" pressed inside the replay world itself writes the empty world
    // while the game still has it open, and the game's save on exit then brings the old replayed chunks back: the launcher
    // writes it again once the game is closed.
    void ensureReplayPlaceholder(bool force) {
        try {
            namespace fs = std::filesystem;
            const fs::path worlds = replayexport::activeWorldsDir();
            if (worlds.empty()) return;
            std::error_code ec;
            if (!force && fs::exists(worlds / L"Ma4Replay", ec)) return;
            auto res = replayexport::writeEmptyWorld(worlds, L"Ma4Replay", L"Ma4 Replay");
            log(res.ok ? (force ? L"reset the Ma4Replay world (the game is closed)"
                                : L"created the empty Ma4Replay world (so a replay can be written into it while the game runs)")
                       : L"could not create the Ma4Replay placeholder world: " + std::wstring(res.error.begin(), res.error.end()));
        } catch (...) {
            log(L"could not create the Ma4Replay placeholder world (exception)");
        }
    }

    bool run(ma4req::Request const& req, std::wstring const& configuredDll, std::atomic<bool> const* cancel,
             std::function<void(Step)> const& onStep, std::wstring& error) {
        auto step = [&](Step s) { if (onStep) onStep(s); };
        auto fail = [&](std::wstring const& why) {
            error = why;
            log(L"FAILED: " + why);
            return false;
        };

        log(L"open world '" + req.folder + L"' (inject " + (req.injectDll ? L"yes" : L"no") + L")");

        // 1. close the running game (a link is ignored while it runs)
        DWORD pid = inject::findMinecraft();
        if (pid) {
            step(Step::Closing);
            log(L"closing Minecraft (pid " + std::to_wstring(pid) + L")");
            const auto t0 = std::chrono::steady_clock::now();
            auto lastClose = t0 - std::chrono::seconds(100);
            while (inject::findMinecraft()) {
                if (cancelled(cancel)) return fail(L"cancelled");
                const auto now = std::chrono::steady_clock::now();
                if (now - t0 > std::chrono::seconds(45)) return fail(L"Minecraft did not close (a dialog may be open)");
                if (now - lastClose > std::chrono::seconds(10)) { // ask again now and then: the first ask can be swallowed while it loads
                    EnumWindows(closeWindowOf, static_cast<LPARAM>(pid));
                    lastClose = now;
                }
                Sleep(250);
            }
            log(L"Minecraft closed");
            if (!nap(2500, cancel)) return fail(L"cancelled"); // let the process and its save files settle
            if (req.folder == L"Ma4Replay") ensureReplayPlaceholder(true);
        }

        // 2. cold start straight into the world
        step(Step::Starting);
        const std::wstring link = L"minecraft://?load=" + req.folder;
        log(L"starting " + link);
        const HINSTANCE r = ShellExecuteW(nullptr, L"open", link.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        if (reinterpret_cast<INT_PTR>(r) <= 32) return fail(L"could not open the minecraft: link");

        pid = 0;
        for (int i = 0; i < 900 && !pid; ++i) { // up to 90 s for the process to appear
            if (cancelled(cancel)) return fail(L"cancelled");
            pid = inject::findMinecraft();
            if (!pid) Sleep(100);
        }
        if (!pid) return fail(L"Minecraft did not start");
        log(L"Minecraft started (pid " + std::to_wstring(pid) + L")");

        if (!req.injectDll) {
            step(Step::Done);
            log(L"done (no injection requested)");
            return true;
        }

        // 3. wait for the renderer, then load the client the same way the Play button does
        step(Step::Waiting);
        const auto t0 = std::chrono::steady_clock::now();
        while (!inject::isRendererReady(pid)) {
            if (cancelled(cancel)) return fail(L"cancelled");
            if (!inject::findMinecraft()) return fail(L"the game closed while starting");
            if (std::chrono::steady_clock::now() - t0 > std::chrono::seconds(120)) return fail(L"the renderer did not start");
            Sleep(250);
        }
        log(L"renderer ready");
        if (!nap(2800, cancel)) return fail(L"cancelled");

        step(Step::Injecting);
        std::wstring dll;
        std::error_code ec;
        if (!req.dll.empty() && std::filesystem::exists(req.dll, ec)) dll = req.dll;
        if (dll.empty()) dll = inject::resolveDll(configuredDll);
        if (dll.empty()) return fail(L"ma4.dll was not found");
        if (inject::isModuleLoaded(pid, inject::fileNameOf(dll))) {
            log(L"ma4.dll is already loaded");
        } else {
            std::wstring why;
            if (!inject::grantAppPackageAccess(dll, why)) return fail(L"access rights: " + why);
            if (!inject::injectDll(pid, dll, why)) return fail(L"inject: " + why);
            log(L"injected " + dll);
        }
        step(Step::Done);
        log(L"done");
        return true;
    }

    void registerProtocol() {
        wchar_t exe[MAX_PATH * 2] = {};
        const DWORD n = GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(std::size(exe)));
        if (n == 0 || n >= std::size(exe)) return;
        const std::wstring root = L"Software\\Classes\\" + std::wstring(ma4req::kProtocol);
        const std::wstring text = L"URL:Ma4 Launcher";
        const std::wstring command = L"\"" + std::wstring(exe, n) + L"\" --serve \"%1\"";
        const std::wstring empty;
        auto set = [](std::wstring const& key, wchar_t const* name, std::wstring const& value) {
            RegSetKeyValueW(HKEY_CURRENT_USER, key.c_str(), name, REG_SZ, value.c_str(),
                            static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
        };
        set(root, nullptr, text);
        set(root, L"URL Protocol", empty);
        set(root + L"\\shell\\open\\command", nullptr, command);
    }

    bool spawnBackgroundServer() {
        wchar_t exe[MAX_PATH * 2] = {};
        const DWORD n = GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(std::size(exe)));
        if (n == 0 || n >= std::size(exe)) return false;
        std::wstring cmd = L"\"" + std::wstring(exe, n) + L"\" --serve";
        STARTUPINFOW si = { sizeof(si) };
        PROCESS_INFORMATION pi = {};
        if (!CreateProcessW(exe, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | DETACHED_PROCESS, nullptr, nullptr, &si, &pi)) {
            return false;
        }
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return true;
    }

} // namespace openworld
