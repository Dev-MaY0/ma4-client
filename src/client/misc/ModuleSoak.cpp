#include "pch.h"
#include "ModuleSoak.h"

#include "client/Ma4.h"
#include "mc/Layout.h"
#include "client/feature/module/ModuleManager.h"
#include "util/logger.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>

namespace {
    struct State {
        bool active = false;
        int seconds = 4;
        std::vector<std::string> queue;
        size_t idx = 0;
        std::string current;
        ULONGLONG until = 0;
    } g_state;

    std::filesystem::path dataDir() {
        wchar_t* base = nullptr;
        size_t len = 0;
        std::filesystem::path p;
        if (_wdupenv_s(&base, &len, L"LOCALAPPDATA") == 0 && base) {
            p = std::filesystem::path(base) / L"ma4";
            free(base);
        }
        return p;
    }

    std::filesystem::path soakPath() {
        return dataDir() / L"soak.txt";
    }

    void append(const std::string& line) {
        std::ofstream f(soakPath(), std::ios::app);
        f << line << "\n";
        f.flush();
    }

    // Modules that talk to the outside world or are the dev tools themselves are not part of the soak
    bool skipped(const std::string& name) {
        return name == "DiscordPresence" || name == "TestModule" || name == "Replay" || name == "SpotifyHUD";
    }

    std::vector<std::string> allNames() {
        std::vector<std::string> names;
        Ma4::getModuleManager().forEach([&](std::shared_ptr<Module> m) { names.push_back(m->name()); });
        return names;
    }

    void start() {
        std::set<std::string> done;
        std::string pending;
        {
            std::ifstream f(soakPath());
            std::string line;
            while (std::getline(f, line)) {
                if (line.rfind("try ", 0) == 0) {
                    pending = line.substr(4);
                } else if (line.rfind("ok ", 0) == 0 || line.rfind("crash ", 0) == 0 || line.rfind("fault ", 0) == 0) {
                    const std::string n = line.substr(line.find(' ') + 1);
                    done.insert(n);
                    if (n == pending) pending.clear();
                }
            }
        }
        if (!pending.empty()) {
            // the game died while this module was on
            append("crash " + pending);
            done.insert(pending);
            Logger::Info("SOAK module '{}' crashed the game last time", pending);
        }
        g_state.queue.clear();
        for (auto& n : allNames())
            if (!done.count(n) && !skipped(n)) g_state.queue.push_back(n);
        g_state.idx = 0;
        g_state.current.clear();
        g_state.active = true;
        Logger::Info("SOAK start: {} modules to try, {} s each", g_state.queue.size(), g_state.seconds);
    }
}

bool ModuleSoak::command(const std::string& line) {
    std::istringstream in(line);
    std::string cmd;
    in >> cmd;
    if (cmd == "modlist") {
        Ma4::getModuleManager().forEach([&](std::shared_ptr<Module> m) {
            Logger::Info("MODULE {} enabled={} supported={}", m->name(), m->isEnabled(), m->layoutSupported());
        });
        return true;
    }
    if (cmd == "mod") {
        std::string name, state;
        in >> name >> state;
        auto m = Ma4::getModuleManager().find(name);
        if (!m) {
            Logger::Info("MODULE '{}' not found", name);
        } else {
            Logger::Info("MODULE {} -> {}", m->name(), state);
            SDK::layout::devAllow(state == "on" ? m->name() : "");
            m->setEnabled(state == "on", true);
            Logger::Info("MODULE {} enabled={}", m->name(), m->isEnabled());
        }
        return true;
    }
    if (cmd == "modset") {
        // dev: modset A,B,C turns exactly these modules on (everything else the soak enabled goes off); "modset -" turns all off
        std::string list;
        in >> list;
        std::vector<std::string> names;
        std::stringstream ss(list == "-" ? "" : list);
        for (std::string n; std::getline(ss, n, ',');)
            if (!n.empty()) names.push_back(n);
        Ma4::getModuleManager().forEach([&](std::shared_ptr<Module> m) {
            if (m->isEnabled() && std::find(names.begin(), names.end(), m->name()) == names.end()) m->setEnabled(false, true);
        });
        SDK::layout::devAllow(list == "-" ? "" : list);
        for (auto& n : names) {
            if (auto m = Ma4::getModuleManager().find(n)) {
                m->setEnabled(true, true);
                Logger::Info("MODULE {} enabled={} faulted={}", m->name(), m->isEnabled(), m->hasFaulted());
            } else {
                Logger::Info("MODULE '{}' not found", n);
            }
        }
        return true;
    }
    if (cmd == "modsoak") {
        int s = 0;
        if (in >> s && s > 0) g_state.seconds = s;
        start();
        return true;
    }
    if (cmd == "modsoakstop") {
        g_state.active = false;
        if (!g_state.current.empty()) {
            if (auto m = Ma4::getModuleManager().find(g_state.current)) {
                m->setEnabled(false, true);
            }
            SDK::layout::devAllow("");
            append("ok " + g_state.current);
            g_state.current.clear();
        }
        Logger::Info("SOAK stopped");
        return true;
    }
    if (cmd == "modsoakreset") {
        std::error_code ec;
        std::filesystem::remove(soakPath(), ec);
        Logger::Info("SOAK state forgotten");
        return true;
    }
    return false;
}

void ModuleSoak::onTick() {
    if (!g_state.active) return;
    const ULONGLONG now = GetTickCount64();
    if (!g_state.current.empty()) {
        if (now < g_state.until) return;
        bool fault = false;
        if (auto m = Ma4::getModuleManager().find(g_state.current)) {
            fault = m->hasFaulted();
            m->setEnabled(false, true);
        }
        SDK::layout::devAllow("");
        append((fault ? "fault " : "ok ") + g_state.current);
        Logger::Info("SOAK {} {}", fault ? "FAULT" : "ok", g_state.current);
        g_state.current.clear();
    }
    if (g_state.idx >= g_state.queue.size()) {
        g_state.active = false;
        Logger::Info("SOAK done");
        return;
    }
    const std::string name = g_state.queue[g_state.idx++];
    auto m = Ma4::getModuleManager().find(name);
    if (!m) return;
    g_state.current = name;
    g_state.until = now + static_cast<ULONGLONG>(g_state.seconds) * 1000;
    append("try " + name);
    Logger::Info("SOAK try {}", name);
    SDK::layout::devAllow(name);
    m->setEnabled(true, true);
}
