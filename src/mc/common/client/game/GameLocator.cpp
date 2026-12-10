#include "pch.h"
#include "GameLocator.h"

#include <atomic>
#include <unordered_set>

#include "mc/Addresses.h"

namespace SDK::GameLocator {

    namespace {
        uintptr_t g_base = 0;
        size_t g_size = 0;

        void initImage() {
            if (g_base) return;
            const auto mod = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
            const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(mod);
            const auto nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(mod + dos->e_lfanew);
            g_size = nt->OptionalHeader.SizeOfImage;
            g_base = mod;
        }

        template<typename T>
        bool rd(uintptr_t addr, T& out) {
            if (!readable(reinterpret_cast<const void*>(addr), sizeof(T))) return false;
            out = *reinterpret_cast<const T*>(addr);
            return true;
        }

        constexpr size_t kScanFrom = 0x40;
        constexpr size_t kScanTo = 0x1800;

        /// Looks for the client map inside [obj, obj + kScanTo). Returns the offset or 0.
        size_t scanObject(uintptr_t obj, uintptr_t& clientInstance, size_t from = kScanFrom) {
            size_t span = kScanTo;
            while (span > 0x100 && !readable(reinterpret_cast<const void*>(obj), span)) span /= 2;
            if (span < 0x100) return 0;
            const auto q = reinterpret_cast<const uintptr_t*>(obj);
            for (size_t off = from; off + 16 <= span; off += 8) {
                // cheap pre-filter on the memory we already know is readable: {head pointer, size == 1}
                if (q[off / 8 + 1] != 1 || q[off / 8] < 0x10000) continue;
                if (const uintptr_t ci = clientMapAt(obj + off)) {
                    clientInstance = ci;
                    return off;
                }
            }
            return 0;
        }

        /// A pointer to an object that starts with a vtable.
        bool isObject(uintptr_t v) {
            uintptr_t first = 0;
            return v > 0x10000 && !inImage(v) && rd(v, first) && inImage(first);
        }

        std::atomic<uintptr_t> g_game { 0 };
        std::atomic<size_t> g_mapOffset { 0 };
    } // namespace

    bool readable(const void* p, size_t size) {
        MEMORY_BASIC_INFORMATION mbi {};
        auto cur = reinterpret_cast<uintptr_t>(p);
        const auto end = cur + size;
        if (cur < 0x10000 || end < cur || end > 0x00007FFFFFFF0000ull) return false; // null, wrapped or kernel addresses
        while (cur < end) {
            if (!VirtualQuery(reinterpret_cast<const void*>(cur), &mbi, sizeof(mbi))) return false;
            if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) return false;
            constexpr DWORD ok = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE |
                                 PAGE_EXECUTE_WRITECOPY;
            if (!(mbi.Protect & ok)) return false;
            cur = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
        }
        return true;
    }

    bool inImage(uintptr_t p) {
        initImage();
        return p >= g_base && p < g_base + g_size;
    }

    uintptr_t imageBase() {
        initImage();
        return g_base;
    }

    uintptr_t clientMapAt(uintptr_t at) {
        uintptr_t head = 0, size = 0;
        if (!rd(at, head) || !rd(at + 8, size) || size != 1 || head < 0x10000 || inImage(head)) return 0;
        uintptr_t left = 0, parent = 0, right = 0;
        uint8_t headNil = 0;
        if (!rd(head, left) || !rd(head + 8, parent) || !rd(head + 16, right) || !rd(head + 0x19, headNil) || headNil != 1) return 0;
        if (parent < 0x10000 || parent == head) return 0;
        uintptr_t nl = 0, np = 0, nr = 0;
        uint8_t nodeNil = 1, key = 0xFF;
        if (!rd(parent, nl) || !rd(parent + 8, np) || !rd(parent + 16, nr) || !rd(parent + 0x19, nodeNil) || !rd(parent + 0x20, key)) return 0;
        if (nodeNil != 0 || key != 0 || nl != head || nr != head || np != head) return 0;
        uintptr_t ci = 0, vt = 0;
        if (!rd(parent + 0x38, ci) || ci < 0x10000 || !rd(ci, vt) || !inImage(vt)) return 0;
        return ci;
    }

    std::vector<Hit> search(uintptr_t appObject, size_t maxHits) {
        std::vector<Hit> hits;
        initImage();
        if (!appObject || maxHits == 0) return hits;

        auto tryObject = [&](uintptr_t obj, const std::string& path) {
            uintptr_t ci = 0;
            if (const size_t off = scanObject(obj, ci)) {
                hits.push_back({ obj, off, ci, path });
                return true;
            }
            return false;
        };

        // 1. the chains of the versions seen so far
        {
            uintptr_t a = 0, b = 0, c = 0;
            // 1.26.65: app+8 -> +0x20 -> +0x48
            if (rd(appObject + 8, a) && isObject(a) && rd(a + 0x20, b) && rd(b + 0x48, c) && isObject(c)) tryObject(c, "known chain 1.26.65");
            if (hits.size() >= maxHits) return hits;
            // 1.26.70: app+0x10 -> +0x100 -> +0x18
            a = b = c = 0;
            if (rd(appObject + 0x10, a) && isObject(a) && rd(a + 0x100, b) && isObject(b) && rd(b + 0x18, c) && isObject(c)) tryObject(c, "known chain 1.26.70");
            if (hits.size() >= maxHits) return hits;
        }

        // 2. everything reachable (pointers to objects that start with a vtable), breadth first
        struct Item {
            uintptr_t obj;
            std::string path;
            int depth;
        };
        std::vector<Item> queue;
        std::unordered_set<uintptr_t> seen;
        queue.push_back({ appObject, "app", 0 });
        seen.insert(appObject);
        for (size_t qi = 0; qi < queue.size() && qi < 20000 && hits.size() < maxHits; ++qi) {
            const Item it = queue[qi];
            if (tryObject(it.obj, it.path)) continue;
            if (it.depth >= 4) continue;
            size_t span = 0x200;
            while (span > 0x40 && !readable(reinterpret_cast<const void*>(it.obj), span)) span /= 2;
            const auto q = reinterpret_cast<const uintptr_t*>(it.obj);
            for (size_t k = 0; k < span / 8; ++k) {
                const uintptr_t v = q[k];
                if (seen.count(v) || !isObject(v)) continue;
                seen.insert(v);
                char step[24];
                sprintf_s(step, "->+%zX", k * 8);
                queue.push_back({ v, it.path + step, it.depth + 1 });
            }
        }
        return hits;
    }

    uintptr_t clientInstanceObject(uintptr_t entry, uintptr_t game) {
        if (!entry || !game) return entry;
        // The object is the pointer at or below the entry (up to 0x400 bytes, nearest first) that starts with a vtable and holds the
        // game where ClientInstance keeps it: 0x1C8 in 1.26.65, 0x1D0 in 1.26.70 (the entry is 0xA0 bytes into the object there).
        constexpr size_t kGameFieldOffsets[] = { 0x1C8, 0x1D0 };
        for (size_t back = 0; back <= 0x400; back += 8) {
            const uintptr_t cand = entry - back;
            uintptr_t vt = 0;
            if (!rd(cand, vt) || !inImage(vt)) continue;
            for (const size_t off : kGameFieldOffsets) {
                uintptr_t v = 0;
                if (rd(cand + off, v) && v == game) return cand;
            }
        }
        return entry;
    }

    uintptr_t minecraftGame() {
        if (const auto g = g_game.load()) return g;
        // the game is polled while it starts: do not walk its objects more than a few times a second
        static std::atomic<ULONGLONG> lastTry { 0 };
        const ULONGLONG now = GetTickCount64();
        if (now - lastTry.load() < 250) return 0;
        lastTry = now;
        const uintptr_t globalAddr = Signatures::Misc::Platform_GameCore.result;
        uintptr_t app = 0;
        if (!globalAddr || !rd(globalAddr, app) || !app) return 0;
        const auto hits = search(app, 1);
        if (hits.empty()) return 0;
        g_mapOffset = hits[0].mapOffset;
        g_game = hits[0].object;
        return hits[0].object;
    }

    size_t clientMapOffset() {
        minecraftGame();
        return g_mapOffset.load();
    }

} // namespace SDK::GameLocator
