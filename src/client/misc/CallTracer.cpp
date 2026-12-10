#include "pch.h"
#include "CallTracer.h"

#include "MinHook.h"
#include "util/logger.h"

#include <atomic>
#include <cstdint>
#include <cstring>
#include <set>
#include <sstream>
#include <vector>

namespace {
    constexpr size_t kMaxHooks = 1024;
    constexpr size_t kStubSize = 48;

    struct Entry {
        uintptr_t target = 0;   // absolute address
        uint32_t rva = 0;
        int slot = -1;          // slot of the vtable it came from, -1 = given by address
        uint32_t vtable = 0;    // rva of that vtable
        void* trampoline = nullptr;
    };

    std::vector<Entry> g_entries;
    std::set<uintptr_t> g_targets;
    uint64_t g_counts[kMaxHooks] {};
    void* g_tramp[kMaxHooks] {};
    uint8_t* g_stubs = nullptr;

    uintptr_t imageBase() {
        return reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    }

    bool addHook(uintptr_t target, int slot, uint32_t vtable) {
        if (g_entries.size() >= kMaxHooks) return false;
        if (!g_targets.insert(target).second) return false; // the same function again (shared by several slots)
        if (!g_stubs) {
            g_stubs = static_cast<uint8_t*>(
                VirtualAlloc(nullptr, kMaxHooks * kStubSize, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
            if (!g_stubs) return false;
        }
        const size_t i = g_entries.size();
        uint8_t* s = g_stubs + i * kStubSize;
        const uint64_t cnt = reinterpret_cast<uint64_t>(&g_counts[i]);
        const uint64_t slotAddr = reinterpret_cast<uint64_t>(&g_tramp[i]);
        size_t p = 0;
        s[p++] = 0x48; s[p++] = 0xB8; std::memcpy(s + p, &cnt, 8); p += 8;               // mov rax, counter
        s[p++] = 0xF0; s[p++] = 0x48; s[p++] = 0xFF; s[p++] = 0x00;                       // lock inc qword [rax]
        s[p++] = 0x48; s[p++] = 0xB8; std::memcpy(s + p, &slotAddr, 8); p += 8;           // mov rax, &trampoline
        s[p++] = 0x48; s[p++] = 0x8B; s[p++] = 0x00;                                      // mov rax, [rax]
        s[p++] = 0xFF; s[p++] = 0xE0;                                                     // jmp rax

        void* tramp = nullptr;
        if (MH_CreateHook(reinterpret_cast<LPVOID>(target), s, &tramp) != MH_OK) {
            g_targets.erase(target);
            return false;
        }
        g_tramp[i] = tramp;
        if (MH_EnableHook(reinterpret_cast<LPVOID>(target)) != MH_OK) {
            MH_RemoveHook(reinterpret_cast<LPVOID>(target));
            g_targets.erase(target);
            return false;
        }
        Entry e;
        e.target = target;
        e.rva = static_cast<uint32_t>(target - imageBase());
        e.slot = slot;
        e.vtable = vtable;
        e.trampoline = tramp;
        g_entries.push_back(e);
        return true;
    }

    bool inText(uintptr_t addr) {
        auto* base = reinterpret_cast<uint8_t*>(imageBase());
        auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
        auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
        auto* sec = IMAGE_FIRST_SECTION(nt);
        for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
            if (!(sec[i].Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
            const uintptr_t lo = imageBase() + sec[i].VirtualAddress;
            if (addr >= lo && addr < lo + sec[i].Misc.VirtualSize) return true;
        }
        return false;
    }

    void dump() {
        int fired = 0;
        for (size_t i = 0; i < g_entries.size(); ++i) {
            const auto n = g_counts[i];
            if (!n) continue;
            ++fired;
            if (g_entries[i].slot >= 0)
                Logger::Info("TRACE {:X} x{} (vtable {:X} slot {} = 0x{:X})", g_entries[i].rva, n, g_entries[i].vtable, g_entries[i].slot,
                             g_entries[i].slot);
            else
                Logger::Info("TRACE {:X} x{}", g_entries[i].rva, n);
            g_counts[i] = 0;
        }
        Logger::Info("TRACE dump: {} of {} functions ran", fired, g_entries.size());
    }
}

bool CallTracer::command(const std::string& line) {
    std::istringstream in(line);
    std::string cmd;
    in >> cmd;
    if (cmd == "tr") {
        std::string w;
        int ok = 0, bad = 0;
        while (in >> w) {
            const uint32_t rva = static_cast<uint32_t>(std::stoul(w, nullptr, 16));
            if (addHook(imageBase() + rva, -1, 0)) ++ok; else ++bad;
        }
        Logger::Info("TRACE hooked {} functions ({} refused), {} in total", ok, bad, g_entries.size());
        return true;
    }
    if (cmd == "trv") {
        std::string v;
        int n = 0;
        in >> v >> n;
        const uint32_t vt = static_cast<uint32_t>(std::stoul(v, nullptr, 16));
        auto* slots = reinterpret_cast<const uintptr_t*>(imageBase() + vt);
        int ok = 0, bad = 0;
        for (int i = 0; i < n; ++i) {
            const uintptr_t f = slots[i];
            if (!f || !inText(f)) break;
            if (addHook(f, i, vt)) ++ok; else ++bad;
        }
        Logger::Info("TRACE hooked {} slots of vtable {:X} ({} refused or repeated), {} in total", ok, vt, bad, g_entries.size());
        return true;
    }
    if (cmd == "trd") {
        dump();
        return true;
    }
    if (cmd == "trclear") {
        for (auto& c : g_counts) c = 0;
        Logger::Info("TRACE counters cleared");
        return true;
    }
    if (cmd == "troff") {
        for (auto& e : g_entries) {
            MH_DisableHook(reinterpret_cast<LPVOID>(e.target));
            MH_RemoveHook(reinterpret_cast<LPVOID>(e.target));
        }
        g_entries.clear();
        g_targets.clear();
        for (auto& c : g_counts) c = 0;
        Logger::Info("TRACE all hooks removed");
        return true;
    }
    return false;
}
