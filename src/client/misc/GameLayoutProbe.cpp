#include "pch.h"
#include "GameLayoutProbe.h"

#include <chrono>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#include "mc/common/client/game/ClientInstance.h"
#include "mc/Addresses.h"
#include "mc/common/client/game/GameLocator.h"
#include "util/Logger.h"

namespace layoutprobe {

    namespace {
        std::string fmt(uintptr_t v) {
            char buf[48];
            if (v == 0) return "0";
            if (SDK::GameLocator::inImage(v)) {
                sprintf_s(buf, "exe+%llX", static_cast<unsigned long long>(v - SDK::GameLocator::imageBase()));
            } else if (readable(reinterpret_cast<const void*>(v), 8)) {
                sprintf_s(buf, "ptr %llX", static_cast<unsigned long long>(v));
            } else {
                sprintf_s(buf, "%llX", static_cast<unsigned long long>(v));
            }
            return buf;
        }

        /// Logs [obj + from, obj + to) four qwords a line, pointers into the exe shown as exe+RVA.
        void dumpRange(const char* label, uintptr_t obj, size_t from, size_t to) {
            for (size_t off = from; off < to; off += 32) {
                if (!readable(reinterpret_cast<const void*>(obj + off), 32)) {
                    Logger::Info("LAYOUT {} +{:X}: not readable", label, off);
                    return;
                }
                const auto q = reinterpret_cast<const uintptr_t*>(obj + off);
                Logger::Info("LAYOUT {} +{:X}: {} | {} | {} | {}", label, off, fmt(q[0]), fmt(q[1]), fmt(q[2]), fmt(q[3]));
            }
        }

        struct Snap {
            uintptr_t ci = 0, game = 0, minecraft = 0, levelRenderer = 0, packetSender = 0, inputHandler = 0, guiData = 0, options = 0;
            uintptr_t player = 0;
        };

        /// Reads what the SDK believes about the ClientInstance and asks it for the local player. SEH guarded: a wrong vtable
        /// index would call into the wrong function.
        bool snapshot(Snap& s) {
            __try {
                auto* ci = SDK::ClientInstance::get();
                if (!ci) return false;
                s.ci = reinterpret_cast<uintptr_t>(ci);
                s.game = reinterpret_cast<uintptr_t>(ci->minecraftGame);
                s.minecraft = reinterpret_cast<uintptr_t>(ci->minecraft);
                s.levelRenderer = reinterpret_cast<uintptr_t>(ci->levelRenderer);
                s.packetSender = reinterpret_cast<uintptr_t>(ci->packetSender);
                s.inputHandler = reinterpret_cast<uintptr_t>(ci->inputHandler);
                s.guiData = reinterpret_cast<uintptr_t>(ci->getGuiData());
                s.options = reinterpret_cast<uintptr_t>(ci->getOptions());
                s.player = reinterpret_cast<uintptr_t>(ci->getLocalPlayer());
                return true;
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                return false;
            }
        }

        /// The ClientInstance as soon as it exists: where is the game, the Minecraft object (found by its Level) ...
        void checkClientInstance() {
            SDK::ClientInstance* ci = nullptr;
            for (int i = 0; i < 1200 && !ci; ++i) {
                ci = SDK::ClientInstance::get();
                if (!ci) std::this_thread::sleep_for(std::chrono::milliseconds(250));
            }
            if (!ci) return;
            std::this_thread::sleep_for(std::chrono::seconds(3));
            const auto base = reinterpret_cast<uintptr_t>(ci);
            const uintptr_t game = SDK::GameLocator::minecraftGame();
            Logger::Info("LAYOUT CI ClientInstance {:X} vtable {} game {:X}", base, fmt(*reinterpret_cast<const uintptr_t*>(base)), game);
            const uintptr_t levelVt = Signatures::Vtable::Level.result;
            Logger::Info("LAYOUT CI Level vtable (signature) {}", fmt(levelVt));
            const size_t span = 0x1000;
            if (!readable(reinterpret_cast<const void*>(base), span)) return;
            const auto q = reinterpret_cast<const uintptr_t*>(base);
            for (size_t i = 0; i < span / 8; ++i) {
                if (q[i] == game) Logger::Info("LAYOUT CI the game pointer is at +{:X}", i * 8);
                // a Minecraft object: +0x28 flag byte 1, +0x40 -> Level (its first qword is the Level vtable)
                const uintptr_t v = q[i];
                uintptr_t lv = 0, lvt = 0;
                if (v > 0x10000 && !inImage(v) && readable(reinterpret_cast<const void*>(v + 0x40), 8)) {
                    lv = *reinterpret_cast<const uintptr_t*>(v + 0x40);
                    if (lv > 0x10000 && readable(reinterpret_cast<const void*>(lv), 8)) lvt = *reinterpret_cast<const uintptr_t*>(lv);
                    if (levelVt && lvt == levelVt) Logger::Info("LAYOUT CI Minecraft (its +0x40 is a Level) at +{:X}: {:X}", i * 8, v);
                }
            }
            dumpRange("ci", base, 0x1B0, 0x240);
        }

        void checkSdk() {
            checkClientInstance();
            // wait for a world (the local player)
            Snap s;
            for (int i = 0; i < 600; ++i) {
                if (snapshot(s) && s.player) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(500));
            }
            if (!s.player) {
                Logger::Info("LAYOUT CHECK no local player");
                return;
            }
            std::this_thread::sleep_for(std::chrono::seconds(6));
            snapshot(s);
            Logger::Info("LAYOUT CHECK ClientInstance {} game {} (locator {:X}) minecraft {} levelRenderer {} packetSender {} inputHandler {} guiData {} options {}",
                         fmt(s.ci), fmt(s.game), SDK::GameLocator::minecraftGame(), fmt(s.minecraft), fmt(s.levelRenderer), fmt(s.packetSender), fmt(s.inputHandler),
                         fmt(s.guiData), fmt(s.options));
            Logger::Info("LAYOUT CHECK local player {}", fmt(s.player));
            if (!readable(reinterpret_cast<const void*>(s.player), 0x1400)) return;
            const auto p = reinterpret_cast<const uintptr_t*>(s.player);
            // where is the packet sender (the value the ClientInstance holds) inside the player?
            for (size_t i = 0; i < 0x1400 / 8; ++i) {
                if (s.packetSender && p[i] == s.packetSender) Logger::Info("LAYOUT CHECK player holds the ClientInstance's packetSender at +{:X}", i * 8);
            }
            // std::string members (MSVC SSO: size at +0x10, capacity 15 at +0x18, characters inline)
            int shown = 0;
            for (size_t off = 0x300; off + 0x20 <= 0x1400 && shown < 16; off += 8) {
                const size_t size = p[off / 8 + 2], cap = p[off / 8 + 3];
                if (cap != 15 || size < 3 || size > 15) continue;
                const char* chars = reinterpret_cast<const char*>(s.player + off);
                bool ok = true;
                for (size_t k = 0; k < size; ++k) ok = ok && chars[k] >= 0x20 && chars[k] < 0x7F;
                if (!ok || chars[size] != 0) continue;
                Logger::Info("LAYOUT CHECK player string at +{:X}: '{}'", off, std::string(chars, size));
                ++shown;
            }
            // the old offsets and their surroundings
            dumpRange("player", s.player, 0x5C0, 0x600);
            dumpRange("player", s.player, 0x800, 0x860);
            dumpRange("player", s.player, 0xAA0, 0xB00);
            dumpRange("player", s.player, 0x1C0, 0x200);
            dumpRange("player", s.player, 0x1E0, 0x260);
            // ticksExisted twice: it must grow
            if (readable(reinterpret_cast<const void*>(s.player + 0x1C0), 4)) {
                const int a = *reinterpret_cast<const int*>(s.player + 0x1C0);
                std::this_thread::sleep_for(std::chrono::seconds(2));
                const int b = *reinterpret_cast<const int*>(s.player + 0x1C0);
                Logger::Info("LAYOUT CHECK player +1C0 as int: {} then {} (ticksExisted must grow)", a, b);
            }
            Logger::Info("LAYOUT CHECK done");
        }
    } // namespace

    bool readable(const void* p, size_t size) {
        return SDK::GameLocator::readable(p, size);
    }

    bool inImage(uintptr_t p) {
        return SDK::GameLocator::inImage(p);
    }

    void dumpFromGlobal(uintptr_t globalAddr) {
        wchar_t* local = nullptr;
        size_t len = 0;
        std::filesystem::path flag;
        if (_wdupenv_s(&local, &len, L"LOCALAPPDATA") == 0 && local) {
            flag = std::filesystem::path(local) / L"ma4" / L"probe.flag";
            free(local);
        }
        std::error_code ec;
        if (flag.empty() || !std::filesystem::exists(flag, ec)) return;
        if (!globalAddr) {
            Logger::Info("LAYOUT the window object signature is dead");
            return;
        }
        Logger::Info("LAYOUT exe base {:X}, global at exe+{:X}", SDK::GameLocator::imageBase(), globalAddr - SDK::GameLocator::imageBase());
        // every check that needs the game runs on its own thread: the startup thread must go on waiting for the game
        std::thread([] { checkSdk(); }).detach();
    }

} // namespace layoutprobe
