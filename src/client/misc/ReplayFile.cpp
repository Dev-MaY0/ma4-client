#include "ReplayFile.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <type_traits>
#include <vector>

namespace replayfile {

    namespace {
        template<typename T>
        void put(std::vector<uint8_t>& buf, T value) {
            static_assert(std::is_trivially_copyable_v<T>);
            const size_t at = buf.size();
            buf.resize(at + sizeof(T));
            std::memcpy(buf.data() + at, &value, sizeof(T));
        }

        struct Reader {
            std::vector<uint8_t> const& data;
            size_t pos = 0;
            bool ok = true;

            template<typename T>
            T get() {
                T v {};
                if (pos + sizeof(T) > data.size()) {
                    ok = false;
                    return v;
                }
                std::memcpy(&v, data.data() + pos, sizeof(T));
                pos += sizeof(T);
                return v;
            }

            std::string str(size_t n) {
                if (pos + n > data.size()) {
                    ok = false;
                    return {};
                }
                std::string s(reinterpret_cast<char const*>(data.data() + pos), n);
                pos += n;
                return s;
            }
        };
    } // namespace

    std::string toUtf8(std::wstring const& w) {
        if (w.empty()) return {};
        const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
        std::string s(static_cast<size_t>(std::max(n, 0)), '\0');
        if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
        return s;
    }

    std::wstring fromUtf8(std::string const& s) {
        if (s.empty()) return {};
        const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
        std::wstring w(static_cast<size_t>(std::max(n, 0)), L'\0');
        if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
        return w;
    }

    std::wstring niceTitle(std::filesystem::path const& p) {
        // ma4-replay-YYYYMMDD-HHMMSS. (wstring on purpose: path::string() throws for names that are not representable
        // in the ANSI code page, e.g. a replay somebody copied into the folder)
        const std::wstring stem = p.stem().wstring();
        const auto pos = stem.rfind(L"replay-");
        if (pos != std::wstring::npos && stem.size() >= pos + 7 + 15) {
            const std::wstring d = stem.substr(pos + 7, 8);
            const std::wstring t = stem.substr(pos + 7 + 9, 6);
            return d.substr(0, 4) + L"-" + d.substr(4, 2) + L"-" + d.substr(6, 2) + L"  " + t.substr(0, 2) + L":" + t.substr(2, 2) + L":" +
                   t.substr(4, 2);
        }
        return stem;
    }

    bool readHeader(std::filesystem::path const& path, float& duration, uint32_t& markers) {
        std::ifstream in(path, std::ios::binary);
        uint32_t header[4] = {};
        float dur = 0.f;
        if (in.read(reinterpret_cast<char*>(header), sizeof(header)) && in.read(reinterpret_cast<char*>(&dur), sizeof(dur)) && header[0] == kMagic) {
            duration = dur;
            markers = header[3];
            return true;
        }
        return false;
    }

    bool save(std::filesystem::path const& path, ios::ReplayClip const& current) {
        std::vector<uint8_t> buf;
        buf.reserve(1024 * 64);
        put<uint32_t>(buf, kMagic);
        put<uint32_t>(buf, kVersion);
        put<uint32_t>(buf, static_cast<uint32_t>(current.frames.size()));
        put<uint32_t>(buf, static_cast<uint32_t>(current.markers.size()));
        put<float>(buf, current.duration);
        for (auto const& m : current.markers) {
            put<float>(buf, m.t);
            put<float>(buf, m.x);
            put<float>(buf, m.z);
        }
        for (auto const& fr : current.frames) {
            put<float>(buf, fr.t);
            put<float>(buf, fr.px);
            put<float>(buf, fr.py);
            put<float>(buf, fr.pz);
            put<float>(buf, fr.yaw);
            put<float>(buf, fr.pitch);
            put<uint8_t>(buf, fr.selfPose); // version 5
            put<uint16_t>(buf, static_cast<uint16_t>(std::min<size_t>(fr.entities.size(), 0xFFFF)));
            for (size_t i = 0; i < fr.entities.size() && i < 0xFFFF; ++i) {
                auto const& e = fr.entities[i];
                put<uint32_t>(buf, e.id);
                put<uint32_t>(buf, e.type);
                put<uint8_t>(buf, e.player ? 1 : 0);
                put<float>(buf, e.x);
                put<float>(buf, e.y);
                put<float>(buf, e.z);
                put<float>(buf, e.yaw);
                put<uint8_t>(buf, e.pose); // version 5
                std::string nm = toUtf8(e.name);
                if (nm.size() > 255) nm.resize(255);
                put<uint8_t>(buf, static_cast<uint8_t>(nm.size()));
                buf.insert(buf.end(), nm.begin(), nm.end());
            }
        }

        put<uint32_t>(buf, static_cast<uint32_t>(current.terrain.size()));
        for (auto const& chunk : current.terrain) {
            put<int32_t>(buf, chunk.cx);
            put<int32_t>(buf, chunk.cz);
            buf.insert(buf.end(), chunk.rgb.begin(), chunk.rgb.end());
            for (auto h : chunk.height) put<int16_t>(buf, h);
        }

        // world section (version 3): palette, then the sections as runs of (block, count) in column order
        put<uint32_t>(buf, static_cast<uint32_t>(current.world.palette.size()));
        for (auto const& b : current.world.palette) {
            put<uint8_t>(buf, b.kind);
            for (int i = 0; i < 3; ++i) put<uint8_t>(buf, b.rgb[i]);
            std::string nm = b.name;
            if (nm.size() > 255) nm.resize(255);
            put<uint8_t>(buf, static_cast<uint8_t>(nm.size()));
            buf.insert(buf.end(), nm.begin(), nm.end());
        }
        put<uint32_t>(buf, static_cast<uint32_t>(current.world.sections.size()));
        for (auto const& sec : current.world.sections) {
            put<int32_t>(buf, sec.cx);
            put<int32_t>(buf, sec.cz);
            put<int16_t>(buf, sec.sy);
            const size_t countAt = buf.size();
            put<uint32_t>(buf, 0u);
            uint32_t runs = 0;
            size_t i = 0;
            while (i < sec.ids.size()) {
                size_t j = i + 1;
                while (j < sec.ids.size() && sec.ids[j] == sec.ids[i]) ++j;
                put<uint16_t>(buf, sec.ids[i]);
                put<uint16_t>(buf, static_cast<uint16_t>(j - i));
                ++runs;
                i = j;
            }
            std::memcpy(buf.data() + countAt, &runs, sizeof(runs));
        }

        // entity type names + skins (version 4)
        put<uint32_t>(buf, static_cast<uint32_t>(std::min<size_t>(current.entityTypes.size(), 4000)));
        for (size_t i = 0; i < current.entityTypes.size() && i < 4000; ++i) {
            put<uint32_t>(buf, current.entityTypes[i].first);
            std::string nm = current.entityTypes[i].second;
            if (nm.size() > 120) nm.resize(120);
            put<uint8_t>(buf, static_cast<uint8_t>(nm.size()));
            buf.insert(buf.end(), nm.begin(), nm.end());
        }
        {
            std::string self = toUtf8(current.selfName);
            if (self.size() > 60) self.resize(60);
            put<uint8_t>(buf, static_cast<uint8_t>(self.size()));
            buf.insert(buf.end(), self.begin(), self.end());
        }
        put<uint32_t>(buf, static_cast<uint32_t>(std::min<size_t>(current.skins.size(), 64)));
        for (size_t i = 0; i < current.skins.size() && i < 64; ++i) {
            auto const& sk = current.skins[i];
            std::string nm = toUtf8(sk.name);
            if (nm.size() > 60) nm.resize(60);
            put<uint8_t>(buf, static_cast<uint8_t>(nm.size()));
            buf.insert(buf.end(), nm.begin(), nm.end());
            put<uint16_t>(buf, sk.width);
            put<uint16_t>(buf, sk.height);
            put<uint8_t>(buf, sk.slim ? 1 : 0);
            // pixel runs: (count - 1 as u8, pixel as u32); skins are mostly flat colour and empty overlay areas
            size_t at = 0;
            const size_t total = sk.px.size();
            const size_t runCountAt = buf.size();
            put<uint32_t>(buf, 0u);
            uint32_t runs = 0;
            while (at < total) {
                size_t j = at + 1;
                while (j < total && j - at < 256 && sk.px[j] == sk.px[at]) ++j;
                put<uint8_t>(buf, static_cast<uint8_t>(j - at - 1));
                put<uint32_t>(buf, sk.px[at]);
                ++runs;
                at = j;
            }
            std::memcpy(buf.data() + runCountAt, &runs, sizeof(runs));
        }

        std::ofstream out(path, std::ios::binary);
        if (!out) return false;
        out.write(reinterpret_cast<char const*>(buf.data()), static_cast<std::streamsize>(buf.size()));
        return out.good();
    }

    std::shared_ptr<ios::ReplayClip> load(std::filesystem::path const& path) {
        std::ifstream in(path, std::ios::binary | std::ios::ate);
        if (!in) return nullptr;
        const auto size = static_cast<size_t>(in.tellg());
        if (size < 20 || size > 512ull * 1024ull * 1024ull) return nullptr;
        std::vector<uint8_t> data(size);
        in.seekg(0);
        in.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(size));

        Reader r { data };
        if (r.get<uint32_t>() != kMagic) return nullptr;
        const uint32_t version = r.get<uint32_t>();
        if (version < 1 || version > kVersion) return nullptr;
        const uint32_t frames = r.get<uint32_t>();
        const uint32_t markers = r.get<uint32_t>();
        auto clip = std::make_shared<ios::ReplayClip>();
        clip->duration = r.get<float>();
        clip->title = niceTitle(path);
        if (frames > 4000000u || markers > 100000u) return nullptr;

        for (uint32_t i = 0; i < markers && r.ok; ++i) {
            ios::ReplayMarker m;
            m.t = r.get<float>();
            m.x = r.get<float>();
            m.z = r.get<float>();
            clip->markers.push_back(m);
        }
        clip->frames.reserve(frames);
        for (uint32_t i = 0; i < frames && r.ok; ++i) {
            ios::ReplayFrame fr;
            fr.t = r.get<float>();
            fr.px = r.get<float>();
            fr.py = r.get<float>();
            fr.pz = r.get<float>();
            fr.yaw = r.get<float>();
            fr.pitch = r.get<float>();
            if (version >= 5) fr.selfPose = r.get<uint8_t>();
            const uint16_t count = r.get<uint16_t>();
            for (uint16_t k = 0; k < count && r.ok; ++k) {
                ios::ReplayEntity e;
                e.id = r.get<uint32_t>();
                e.type = r.get<uint32_t>();
                e.player = r.get<uint8_t>() != 0;
                e.x = r.get<float>();
                e.y = r.get<float>();
                e.z = r.get<float>();
                e.yaw = r.get<float>();
                if (version >= 5) e.pose = r.get<uint8_t>();
                const uint8_t n = r.get<uint8_t>();
                e.name = fromUtf8(r.str(n));
                fr.entities.push_back(std::move(e));
            }
            if (r.ok) clip->frames.push_back(std::move(fr));
        }
        if (version >= 2 && r.ok) {
            const uint32_t chunkCount = r.get<uint32_t>();
            if (chunkCount <= 200000u) {
                clip->terrain.reserve(chunkCount);
                for (uint32_t i = 0; i < chunkCount && r.ok; ++i) {
                    ios::ReplayTerrainChunk chunk;
                    chunk.cx = r.get<int32_t>();
                    chunk.cz = r.get<int32_t>();
                    if (r.pos + chunk.rgb.size() + chunk.height.size() * sizeof(int16_t) > data.size()) break;
                    std::memcpy(chunk.rgb.data(), data.data() + r.pos, chunk.rgb.size());
                    r.pos += chunk.rgb.size();
                    for (auto& h : chunk.height) h = r.get<int16_t>();
                    if (r.ok) clip->terrain.push_back(std::move(chunk));
                }
            }
        }
        if (version >= 3 && r.ok) {
            const uint32_t paletteCount = r.get<uint32_t>();
            if (paletteCount <= 8000u) {
                clip->world.palette.reserve(paletteCount);
                for (uint32_t i = 0; i < paletteCount && r.ok; ++i) {
                    ios::ReplayWorldBlock b;
                    b.kind = r.get<uint8_t>();
                    for (int k = 0; k < 3; ++k) b.rgb[k] = r.get<uint8_t>();
                    const uint8_t n = r.get<uint8_t>();
                    b.name = r.str(n);
                    if (r.ok) clip->world.palette.push_back(std::move(b));
                }
                const uint32_t sectionCount = r.ok ? r.get<uint32_t>() : 0u;
                if (sectionCount <= 60000u && !clip->world.palette.empty()) {
                    clip->world.sections.reserve(sectionCount);
                    for (uint32_t i = 0; i < sectionCount && r.ok; ++i) {
                        ios::ReplayWorldSection sec;
                        sec.cx = r.get<int32_t>();
                        sec.cz = r.get<int32_t>();
                        sec.sy = r.get<int16_t>();
                        const uint32_t runs = r.get<uint32_t>();
                        if (!r.ok || runs > 4096u) break;
                        size_t at = 0;
                        for (uint32_t k = 0; k < runs && r.ok; ++k) {
                            const uint16_t id = r.get<uint16_t>();
                            const uint16_t count = r.get<uint16_t>();
                            if (at + count > sec.ids.size()) {
                                r.ok = false;
                                break;
                            }
                            std::fill_n(sec.ids.begin() + static_cast<std::ptrdiff_t>(at), count, id);
                            at += count;
                        }
                        if (r.ok && at == sec.ids.size()) clip->world.sections.push_back(std::move(sec));
                    }
                }
            }
            // a damaged world section must not cost the rest of the recording
            if (!r.ok) {
                clip->world.sections.clear();
                r.ok = false;
            }
        }
        if (version >= 4 && r.ok) {
            const uint32_t typeCount = r.get<uint32_t>();
            if (typeCount <= 4000u) {
                for (uint32_t i = 0; i < typeCount && r.ok; ++i) {
                    const uint32_t typeId = r.get<uint32_t>();
                    const uint8_t n = r.get<uint8_t>();
                    std::string nm = r.str(n);
                    if (r.ok) clip->entityTypes.emplace_back(typeId, std::move(nm));
                }
                const uint8_t selfLen = r.get<uint8_t>();
                clip->selfName = fromUtf8(r.str(selfLen));
                const uint32_t skinCount = r.ok ? r.get<uint32_t>() : 0u;
                for (uint32_t i = 0; i < skinCount && i < 64u && r.ok; ++i) {
                    ios::ReplaySkin sk;
                    const uint8_t n = r.get<uint8_t>();
                    sk.name = fromUtf8(r.str(n));
                    sk.width = r.get<uint16_t>();
                    sk.height = r.get<uint16_t>();
                    sk.slim = r.get<uint8_t>() != 0;
                    const uint32_t runs = r.get<uint32_t>();
                    const size_t total = static_cast<size_t>(sk.width) * sk.height;
                    if (!r.ok || sk.width < 32 || sk.width > 512 || sk.height < 16 || sk.height > 512 || runs > total) {
                        r.ok = false;
                        break;
                    }
                    sk.px.reserve(total);
                    for (uint32_t k = 0; k < runs && r.ok; ++k) {
                        const size_t count = static_cast<size_t>(r.get<uint8_t>()) + 1u;
                        const uint32_t px = r.get<uint32_t>();
                        if (sk.px.size() + count > total) {
                            r.ok = false;
                            break;
                        }
                        sk.px.insert(sk.px.end(), count, px);
                    }
                    if (r.ok && sk.px.size() == total) clip->skins.push_back(std::move(sk));
                }
            }
            // damaged skins are not worth losing the recording: the viewer falls back to a plain colour model
            if (!r.ok) {
                clip->skins.clear();
                clip->entityTypes.clear();
            }
        }
        if (clip->frames.size() < 2) return nullptr;
        return clip;
    }

} // namespace replayfile
