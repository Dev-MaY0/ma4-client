#include "IosWorldAssets.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <fstream>
#include <map>
#include <regex>
#include <set>
#include <thread>
#include <unordered_map>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <nlohmann/json.hpp>

namespace ios {

    namespace fs = std::filesystem;
    using Microsoft::WRL::ComPtr;

    // ======================================================================================== classification
    namespace {

        bool has(std::string const& s, char const* token) { return s.find(token) != std::string::npos; }

        bool endsWith(std::string const& s, char const* suffix) {
            const size_t n = std::strlen(suffix);
            return s.size() >= n && s.compare(s.size() - n, n, suffix) == 0;
        }

        bool startsWith(std::string const& s, char const* prefix) {
            const size_t n = std::strlen(prefix);
            return s.size() >= n && s.compare(0, n, prefix) == 0;
        }

        template <size_t N>
        bool oneOf(std::string const& s, char const* const (&list)[N]) {
            for (auto const* item : list) {
                if (s == item) return true;
            }
            return false;
        }

        template <size_t N>
        bool anyToken(std::string const& s, char const* const (&list)[N]) {
            for (auto const* item : list) {
                if (has(s, item)) return true;
            }
            return false;
        }

        constexpr char const* kNone[] = { "air", "cave_air", "void_air", "barrier", "light_block", "structure_void", "structure_block", "moving_block",
                                          "bubble_column", "border_block", "allow", "deny", "jigsaw", "command_block",
                                          "invisible_bedrock", "info_update", "info_update2", "reserved6", "unknown", "client_request_placeholder_block" };
        constexpr char const* kNoneTokens[] = { "_sign", "sign_", "banner", "_button", "lever", "ladder", "tripwire", "item_frame", "_head", "_skull",
                                                "_hanging_sign" };
        constexpr char const* kCrossExact[] = { "short_grass", "tall_grass", "tallgrass", "fern", "large_fern", "deadbush", "dead_bush", "seagrass",
                                                "tall_seagrass", "sugar_cane", "reeds", "kelp", "web", "cobweb", "fire", "soul_fire", "vine", "glow_lichen",
                                                "sculk_vein", "hanging_roots", "spore_blossom", "nether_sprouts", "crimson_roots", "warped_roots",
                                                "crimson_fungus", "warped_fungus", "brown_mushroom", "red_mushroom", "sweet_berry_bush", "wheat",
                                                "carrots", "potatoes", "beetroot", "pumpkin_stem", "melon_stem", "nether_wart", "cave_vines",
                                                "twisting_vines", "weeping_vines", "pitcher_plant", "pitcher_crop", "torchflower", "torchflower_crop",
                                                "bush", "firefly_bush", "cactus_flower", "double_plant", "yellow_flower", "red_flower", "small_dripleaf_block",
                                                "mangrove_propagule", "bamboo_sapling", "sea_pickle", "kelp_plant", "unknown_plant", "sweet_berry",
                                                "oak_sapling" };
        constexpr char const* kCrossTokens[] = { "sapling", "dandelion", "poppy", "orchid", "allium", "bluet", "tulip", "oxeye", "cornflower",
                                                 "lily_of_the_valley", "rose_bush", "peony", "lilac", "sunflower", "coral_fan", "propagule", "eyeblossom",
                                                 "wither_rose", "cave_vines", "_crop" };
        constexpr char const* kFlatTokens[] = { "carpet", "snow_layer", "pressure_plate", "rail", "waterlily", "lily_pad", "pink_petals", "leaf_litter",
                                                "wildflowers", "redstone_wire", "trapdoor", "frogspawn" };
        constexpr char const* kTorchTokens[] = { "torch", "lantern", "candle", "flower_pot" };
        constexpr char const* kPostTokens[] = { "glass_pane", "iron_bars", "_bars", "chain", "bamboo", "end_rod", "lightning_rod", "_fence", "fence_gate",
                                                "_pane" };
        constexpr char const* kEmissiveTokens[] = { "lava", "glowstone", "sea_lantern", "shroomlight", "froglight", "lit_", "magma", "beacon", "torch",
                                                    "lantern", "fire", "jack_o_lantern", "redstone_lamp", "end_rod" };
        constexpr char const* kGrassTint[] = { "grass_block", "short_grass", "tall_grass", "tallgrass", "fern", "sugar_cane", "reeds", "vine", "grass" };

        uint32_t packRgb(uint8_t const rgb[3]) { return 0xFF000000u | (uint32_t(rgb[0]) << 16) | (uint32_t(rgb[1]) << 8) | uint32_t(rgb[2]); }
    } // namespace

    WMaterial classifyWorldBlock(ReplayWorldBlock const& block) {
        WMaterial m;
        m.flat = packRgb(block.rgb);
        std::string n = block.name;
        for (auto& c : n) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (startsWith(n, "minecraft:")) n.erase(0, 10);

        if (block.kind == 0 || oneOf(n, kNone) || anyToken(n, kNoneTokens)) {
            m.shape = WShape::None;
            return m;
        }
        if (block.kind == 2 || n == "water" || n == "flowing_water" || n == "lava" || n == "flowing_lava") {
            m.shape = WShape::Liquid;
            if (has(n, "lava")) {
                m.cls = WClass::Emissive;
            } else {
                m.cls = WClass::Translucent;
                m.tint = 3;
                m.alpha = 0.66f;
            }
            return m;
        }

        // leaves: cut-out textures, tinted by the biome (a fixed plains colour here)
        if (has(n, "leaves") && !has(n, "litter")) {
            m.cls = WClass::Cutout;
            if (startsWith(n, "spruce")) m.tint = 4;
            else if (startsWith(n, "birch")) m.tint = 5;
            else if (!has(n, "cherry") && !has(n, "azalea") && !has(n, "pale")) m.tint = 2;
            return m;
        }

        if (oneOf(n, kCrossExact) || (anyToken(n, kCrossTokens) && !has(n, "flowering") && !has(n, "pot") && !has(n, "block"))) {
            m.shape = WShape::Cross;
            m.cls = WClass::Cutout;
            if (anyToken(n, kGrassTint) && !has(n, "block") && !has(n, "path")) m.tint = 1;
            if (n == "fire" || n == "soul_fire") m.cls = WClass::Emissive;
            return m;
        }

        if (anyToken(n, kFlatTokens)) {
            m.shape = WShape::Flat;
            if (has(n, "waterlily") || has(n, "lily_pad")) m.tint = 2;
            return m;
        }
        if (endsWith(n, "_slab") || n == "stone_slab" || has(n, "_slab") || has(n, "slab_")) {
            if (!has(n, "double")) {
                m.shape = WShape::Slab;
                return m;
            }
        }
        if (n == "cactus") {
            m.shape = WShape::Cactus;
            return m;
        }
        if (has(n, "_wall") && !has(n, "sign") && !has(n, "banner")) {
            m.shape = WShape::Wall;
            return m;
        }
        if (anyToken(n, kTorchTokens)) {
            m.shape = WShape::Torch;
            if (anyToken(n, kEmissiveTokens)) m.cls = WClass::Emissive;
            return m;
        }
        if (anyToken(n, kPostTokens) && !has(n, "command")) {
            m.shape = WShape::Post;
            if (has(n, "glass") || has(n, "bars")) m.cls = WClass::Cutout;
            return m;
        }

        // transparent full blocks
        if (has(n, "glass")) {
            m.cls = WClass::Translucent;
            m.alpha = has(n, "tinted") ? 0.9f : (has(n, "stained") || has(n, "glass_") ? 0.62f : 0.f);
            return m;
        }
        if (n == "ice" || n == "frosted_ice") {
            m.cls = WClass::Translucent;
            m.alpha = 0.74f;
            return m;
        }
        if (has(n, "slime") || has(n, "honey")) {
            m.cls = WClass::Translucent;
            m.alpha = 0.8f;
            return m;
        }
        if (anyToken(n, kEmissiveTokens)) m.cls = WClass::Emissive;
        if (anyToken(n, kGrassTint) && (n == "grass_block" || n == "grass")) m.tint = 1;
        return m;
    }

    // ======================================================================================== folders
    fs::path findPacksDir() {
        std::error_code ec;
        wchar_t env[1024] = {};
        if (GetEnvironmentVariableW(L"MA4_PACKS", env, 1024) > 0 && fs::is_directory(env, ec)) return env;

        wchar_t exe[1024] = {};
        if (GetModuleFileNameW(nullptr, exe, 1024) > 0) {
            fs::path p = fs::path(exe).parent_path() / L"data" / L"resource_packs";
            if (fs::is_directory(p, ec)) return p;
        }
        for (wchar_t d = L'C'; d <= L'Z'; ++d) {
            fs::path p = fs::path(std::wstring(1, d) + L":\\XboxGames\\Minecraft for Windows\\Content\\data\\resource_packs");
            if (fs::is_directory(p, ec)) return p;
        }
        return {};
    }

    // ======================================================================================== pack index
    namespace {

        struct Blob {
            fs::path file;
            uint64_t offset = 0; // absolute
            uint32_t size = 0;
            bool tga = false;
            bool inArchive = true;
        };

        std::string lower(std::string s) {
            for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return s;
        }

        // blocks.json / terrain_texture.json carry // comments and trailing commas
        std::string cleanJson(std::string const& in) {
            std::string out;
            out.reserve(in.size());
            size_t i = 0;
            if (in.size() >= 3 && static_cast<unsigned char>(in[0]) == 0xEF && static_cast<unsigned char>(in[1]) == 0xBB &&
                static_cast<unsigned char>(in[2]) == 0xBF) {
                i = 3;
            }
            bool inString = false;
            for (; i < in.size(); ++i) {
                const char c = in[i];
                if (inString) {
                    out.push_back(c);
                    if (c == '\\' && i + 1 < in.size()) {
                        out.push_back(in[++i]);
                    } else if (c == '"') {
                        inString = false;
                    }
                    continue;
                }
                if (c == '"') {
                    inString = true;
                    out.push_back(c);
                } else if (c == '/' && i + 1 < in.size() && in[i + 1] == '/') {
                    while (i < in.size() && in[i] != '\n') ++i;
                    if (i < in.size()) out.push_back('\n');
                } else if (c == '/' && i + 1 < in.size() && in[i + 1] == '*') {
                    i += 2;
                    while (i + 1 < in.size() && !(in[i] == '*' && in[i + 1] == '/')) ++i;
                    ++i;
                } else {
                    out.push_back(c);
                }
            }
            // trailing commas: a comma whose next significant character closes the object / array
            std::string fixed;
            fixed.reserve(out.size());
            inString = false;
            for (size_t k = 0; k < out.size(); ++k) {
                const char c = out[k];
                if (inString) {
                    fixed.push_back(c);
                    if (c == '\\' && k + 1 < out.size()) {
                        fixed.push_back(out[++k]);
                    } else if (c == '"') {
                        inString = false;
                    }
                    continue;
                }
                if (c == '"') {
                    inString = true;
                    fixed.push_back(c);
                } else if (c == ',') {
                    size_t j = k + 1;
                    while (j < out.size() && std::isspace(static_cast<unsigned char>(out[j]))) ++j;
                    if (j < out.size() && (out[j] == '}' || out[j] == ']')) continue; // drop it
                    fixed.push_back(c);
                } else {
                    fixed.push_back(c);
                }
            }
            return fixed;
        }

        bool readFile(fs::path const& p, std::string& out) {
            std::ifstream in(p, std::ios::binary | std::ios::ate);
            if (!in) return false;
            const auto size = static_cast<size_t>(in.tellg());
            if (size > 64u * 1024u * 1024u) return false;
            out.resize(size);
            in.seekg(0);
            in.read(out.data(), static_cast<std::streamsize>(size));
            return in.good() || in.eof();
        }

        nlohmann::json loadJson(fs::path const& p) {
            std::string text;
            if (!readFile(p, text)) return nullptr;
            return nlohmann::json::parse(cleanJson(text), nullptr, false);
        }

        void indexBrarchive(fs::path const& file, std::unordered_map<std::string, Blob>& blobs) {
            std::ifstream in(file, std::ios::binary);
            if (!in) return;
            uint8_t head[16];
            in.read(reinterpret_cast<char*>(head), 16);
            if (!in || std::memcmp(head, "\x31\xF0\x83\xEF", 0) != 0) {
                // the magic is not checked: the layout (count at byte 8) is what identifies the container
            }
            uint32_t count = 0;
            std::memcpy(&count, head + 8, 4);
            if (count == 0 || count > 200000u) return;
            std::vector<uint8_t> index(static_cast<size_t>(count) * 256u);
            in.read(reinterpret_cast<char*>(index.data()), static_cast<std::streamsize>(index.size()));
            if (!in) return;
            const uint64_t base = 16ull + static_cast<uint64_t>(count) * 256ull;
            for (uint32_t i = 0; i < count; ++i) {
                const uint8_t* e = index.data() + static_cast<size_t>(i) * 256u;
                const size_t n = std::min<size_t>(e[0], 247u);
                std::string name = lower(std::string(reinterpret_cast<const char*>(e + 1), n));
                uint32_t off = 0, size = 0;
                std::memcpy(&off, e + 248, 4);
                std::memcpy(&size, e + 252, 4);
                bool tga = false;
                if (endsWith(name, ".png")) {
                    name.resize(name.size() - 4);
                } else if (endsWith(name, ".tga")) {
                    name.resize(name.size() - 4);
                    tga = true;
                } else {
                    continue;
                }
                if (endsWith(name, "_mers") || endsWith(name, "_normal") || endsWith(name, "_heightmap")) continue;
                auto found = blobs.find(name);
                if (found != blobs.end() && tga && !found->second.tga) continue; // keep the PNG
                blobs[name] = Blob { file, base + off, size, tga, true };
            }
        }

        struct Index {
            std::unordered_map<std::string, Blob> blobs;               // "grass_top", "deepslate/deepslate"
            std::unordered_map<std::string, nlohmann::json> blocks;    // blocks.json entries
            std::unordered_map<std::string, std::string> terrain;      // terrain_texture key -> texture path stem
            int packs = 0;
        };

        std::array<int, 3> packVersion(std::string const& dir, bool& ok) {
            ok = false;
            std::smatch m;
            if (dir == "vanilla") {
                ok = true;
                return { 0, 0, 0 };
            }
            static const std::regex re("^vanilla_(\\d+)\\.(\\d+)(?:\\.(\\d+))?$");
            if (std::regex_match(dir, m, re)) {
                ok = true;
                return { std::stoi(m[1]), std::stoi(m[2]), m[3].matched ? std::stoi(m[3]) : 0 };
            }
            return { 0, 0, 0 };
        }

        std::string textureStem(std::string path) {
            for (auto& c : path) {
                if (c == '\\') c = '/';
            }
            path = lower(path);
            const std::string prefix = "textures/blocks/";
            if (startsWith(path, prefix.c_str())) path.erase(0, prefix.size());
            for (char const* ext : { ".png", ".tga" }) {
                if (endsWith(path, ext)) path.resize(path.size() - 4);
            }
            return path;
        }

        void buildIndex(fs::path const& packsDir, Index& idx) {
            std::error_code ec;
            struct Pack {
                std::array<int, 3> v;
                fs::path dir;
            };
            std::vector<Pack> packs;
            for (auto const& entry : fs::directory_iterator(packsDir, ec)) {
                if (!entry.is_directory(ec)) continue;
                bool ok = false;
                auto v = packVersion(entry.path().filename().string(), ok);
                if (ok) packs.push_back({ v, entry.path() });
            }
            std::sort(packs.begin(), packs.end(), [](Pack const& a, Pack const& b) { return a.v < b.v; });

            for (auto const& pk : packs) {
                ++idx.packs;
                // textures: archive first, loose files after (they win)
                indexBrarchive(pk.dir / L"__brarchive" / L"textures" / L"blocks.brarchive", idx.blobs);
                fs::path loose = pk.dir / L"textures" / L"blocks";
                if (fs::is_directory(loose, ec)) {
                    for (auto it = fs::recursive_directory_iterator(loose, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
                        if (!it->is_regular_file(ec)) continue;
                        std::string ext = lower(it->path().extension().string());
                        if (ext != ".png" && ext != ".tga") continue;
                        std::string rel = textureStem(fs::relative(it->path(), loose, ec).generic_string());
                        if (endsWith(rel, "_mers") || endsWith(rel, "_normal") || endsWith(rel, "_heightmap")) continue;
                        auto found = idx.blobs.find(rel);
                        if (found != idx.blobs.end() && ext == ".tga" && !found->second.tga && !found->second.inArchive) continue;
                        idx.blobs[rel] = Blob { it->path(), 0, 0, ext == ".tga", false };
                    }
                }
                // blocks.json
                auto blocks = loadJson(pk.dir / L"blocks.json");
                if (blocks.is_object()) {
                    for (auto it = blocks.begin(); it != blocks.end(); ++it) {
                        if (it.key() == "format_version" || !it.value().is_object()) continue;
                        idx.blocks[lower(it.key())] = it.value();
                    }
                }
                auto terrain = loadJson(pk.dir / L"textures" / L"terrain_texture.json");
                if (terrain.is_object() && terrain.contains("texture_data") && terrain["texture_data"].is_object()) {
                    for (auto it = terrain["texture_data"].begin(); it != terrain["texture_data"].end(); ++it) {
                        auto const& tex = it.value().contains("textures") ? it.value()["textures"] : nlohmann::json();
                        std::string path;
                        auto take = [&](nlohmann::json const& v) {
                            if (v.is_string()) path = v.get<std::string>();
                            else if (v.is_object() && v.contains("path") && v["path"].is_string()) path = v["path"].get<std::string>();
                        };
                        if (tex.is_array() && !tex.empty()) take(tex[0]);
                        else take(tex);
                        if (!path.empty()) idx.terrain[lower(it.key())] = textureStem(path);
                    }
                }
            }
        }

        // ---- image decoding
        bool readBlob(Blob const& b, std::vector<uint8_t>& out) {
            std::ifstream in(b.file, std::ios::binary | std::ios::ate);
            if (!in) return false;
            const auto total = static_cast<uint64_t>(in.tellg());
            uint64_t off = b.inArchive ? b.offset : 0;
            uint64_t size = b.inArchive ? b.size : total;
            if (size == 0 || off + size > total || size > 32ull * 1024ull * 1024ull) return false;
            out.resize(static_cast<size_t>(size));
            in.seekg(static_cast<std::streamoff>(off));
            in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(size));
            return static_cast<bool>(in);
        }

        bool decodeTga(std::vector<uint8_t> const& d, std::vector<uint32_t>& px, int& w, int& h) {
            if (d.size() < 18) return false;
            const uint8_t idLen = d[0], type = d[2];
            w = d[12] | (d[13] << 8);
            h = d[14] | (d[15] << 8);
            const int bpp = d[16];
            const bool topDown = (d[17] & 0x20) != 0;
            if (w <= 0 || h <= 0 || w > 4096 || h > 8192 || (bpp != 24 && bpp != 32) || (type != 2 && type != 10) || d[1] != 0) return false;
            const int bytes = bpp / 8;
            size_t pos = 18u + idLen;
            std::vector<uint32_t> raw(static_cast<size_t>(w) * static_cast<size_t>(h));
            size_t n = 0;
            auto put = [&](const uint8_t* p) {
                if (n < raw.size()) raw[n++] = (bpp == 32 ? uint32_t(p[3]) : 255u) << 24 | uint32_t(p[2]) << 16 | uint32_t(p[1]) << 8 | uint32_t(p[0]);
            };
            if (type == 2) {
                while (n < raw.size() && pos + static_cast<size_t>(bytes) <= d.size()) {
                    put(&d[pos]);
                    pos += static_cast<size_t>(bytes);
                }
            } else {
                while (n < raw.size() && pos < d.size()) {
                    const uint8_t hdr = d[pos++];
                    const int cnt = (hdr & 0x7F) + 1;
                    if (hdr & 0x80) {
                        if (pos + static_cast<size_t>(bytes) > d.size()) break;
                        for (int i = 0; i < cnt; ++i) put(&d[pos]);
                        pos += static_cast<size_t>(bytes);
                    } else {
                        for (int i = 0; i < cnt && pos + static_cast<size_t>(bytes) <= d.size(); ++i) {
                            put(&d[pos]);
                            pos += static_cast<size_t>(bytes);
                        }
                    }
                }
            }
            if (n < raw.size()) return false;
            px.resize(raw.size());
            for (int y = 0; y < h; ++y) {
                const int sy = topDown ? y : h - 1 - y;
                std::memcpy(&px[static_cast<size_t>(y) * static_cast<size_t>(w)], &raw[static_cast<size_t>(sy) * static_cast<size_t>(w)],
                            static_cast<size_t>(w) * 4u);
            }
            return true;
        }

        bool decodePng(IWICImagingFactory* factory, std::vector<uint8_t> const& d, std::vector<uint32_t>& px, int& w, int& h) {
            ComPtr<IWICStream> stream;
            if (FAILED(factory->CreateStream(&stream))) return false;
            if (FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(d.data()), static_cast<DWORD>(d.size())))) return false;
            ComPtr<IWICBitmapDecoder> dec;
            if (FAILED(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &dec))) return false;
            ComPtr<IWICBitmapFrameDecode> frame;
            if (FAILED(dec->GetFrame(0, &frame))) return false;
            ComPtr<IWICBitmapSource> conv;
            if (FAILED(WICConvertBitmapSource(GUID_WICPixelFormat32bppBGRA, frame.Get(), &conv))) return false;
            UINT uw = 0, uh = 0;
            if (FAILED(conv->GetSize(&uw, &uh)) || uw == 0 || uh == 0 || uw > 4096 || uh > 16384) return false;
            w = static_cast<int>(uw);
            h = static_cast<int>(uh);
            px.resize(static_cast<size_t>(w) * static_cast<size_t>(h));
            return SUCCEEDED(conv->CopyPixels(nullptr, uw * 4u, static_cast<UINT>(px.size() * 4u), reinterpret_cast<BYTE*>(px.data())));
        }

        /// 16 x 16 texture from the top square of an image (animated textures are strips of frames).
        void toTexture16(std::vector<uint32_t> const& px, int w, int h, WTexture& out) {
            const int s = std::min(w, h);
            for (int ty = 0; ty < 16; ++ty) {
                for (int tx = 0; tx < 16; ++tx) {
                    const int x0 = tx * s / 16, x1 = std::max(x0 + 1, (tx + 1) * s / 16);
                    const int y0 = ty * s / 16, y1 = std::max(y0 + 1, (ty + 1) * s / 16);
                    double a = 0, r = 0, g = 0, b = 0;
                    int cnt = 0;
                    for (int y = y0; y < y1 && y < s; ++y) {
                        for (int x = x0; x < x1 && x < s; ++x) {
                            const uint32_t p = px[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)];
                            const double pa = (p >> 24) & 255u;
                            a += pa;
                            r += pa * ((p >> 16) & 255u);
                            g += pa * ((p >> 8) & 255u);
                            b += pa * (p & 255u);
                            ++cnt;
                        }
                    }
                    uint32_t o = 0;
                    if (cnt > 0 && a > 0.5) {
                        o = (static_cast<uint32_t>(std::lround(a / cnt)) << 24) | (static_cast<uint32_t>(std::lround(r / a)) << 16) |
                            (static_cast<uint32_t>(std::lround(g / a)) << 8) | static_cast<uint32_t>(std::lround(b / a));
                    }
                    out.px[static_cast<size_t>(ty * 16 + tx)] = o;
                }
            }
            double sa = 0, sr = 0, sg = 0, sb = 0;
            out.hasAlpha = false;
            for (uint32_t p : out.px) {
                const double pa = (p >> 24) & 255u;
                if (pa < 250.0) out.hasAlpha = true;
                sa += pa;
                sr += pa * ((p >> 16) & 255u);
                sg += pa * ((p >> 8) & 255u);
                sb += pa * (p & 255u);
            }
            if (sa > 0.5) {
                out.avg = (static_cast<uint32_t>(std::lround(sa / 256.0)) << 24) | (static_cast<uint32_t>(std::lround(sr / sa)) << 16) |
                          (static_cast<uint32_t>(std::lround(sg / sa)) << 8) | static_cast<uint32_t>(std::lround(sb / sa));
            } else {
                out.avg = 0x00808080u;
            }
        }

        uint32_t tintColor(uint8_t tint) {
            switch (tint) {
            case 1: return 0x79C05Au;
            case 2: return 0x77AB2Fu;
            case 3: return 0x3F76E4u;
            case 4: return 0x619961u;
            case 5: return 0x80A755u;
            default: return 0xFFFFFFu;
            }
        }

        void applyTint(WTexture& t, uint8_t tint) {
            if (!tint) return;
            const uint32_t tc = tintColor(tint);
            const float tr = static_cast<float>((tc >> 16) & 255u) / 255.f, tg = static_cast<float>((tc >> 8) & 255u) / 255.f,
                        tb = static_cast<float>(tc & 255u) / 255.f;
            const float boost = tint == 3 ? 1.55f : 1.f; // the grey water texture is dark
            auto one = [&](uint32_t p) {
                const int r = (p >> 16) & 255, g = (p >> 8) & 255, b = p & 255;
                const int span = std::max({ r, g, b }) - std::min({ r, g, b });
                if (span > 16) return p; // coloured texel (dirt under the grass fringe, flowers on leaves): keep it
                const auto c = [&](int v, float k) { return static_cast<uint32_t>(std::clamp(static_cast<float>(v) * k * boost, 0.f, 255.f)); };
                return (p & 0xFF000000u) | (c(r, tr) << 16) | (c(g, tg) << 8) | c(b, tb);
            };
            double sa = 0, sr = 0, sg = 0, sb = 0;
            for (auto& p : t.px) {
                p = one(p);
                const double pa = (p >> 24) & 255u;
                sa += pa;
                sr += pa * ((p >> 16) & 255u);
                sg += pa * ((p >> 8) & 255u);
                sb += pa * (p & 255u);
            }
            if (sa > 0.5) {
                t.avg = (static_cast<uint32_t>(std::lround(sa / 256.0)) << 24) | (static_cast<uint32_t>(std::lround(sr / sa)) << 16) |
                        (static_cast<uint32_t>(std::lround(sg / sa)) << 8) | static_cast<uint32_t>(std::lround(sb / sa));
            }
        }

        // face order: up, down, north (-z), south (+z), west (-x), east (+x)
        using FaceNames = std::array<std::string, 6>;

        std::string textureValue(nlohmann::json const& v) {
            if (v.is_string()) return v.get<std::string>();
            if (v.is_object() && v.contains("path") && v["path"].is_string()) return v["path"].get<std::string>();
            return {};
        }

        FaceNames facesFromBlockJson(nlohmann::json const& entry) {
            FaceNames f;
            if (!entry.contains("textures")) return f;
            auto const& t = entry["textures"];
            if (t.is_string()) {
                for (auto& s : f) s = t.get<std::string>();
                return f;
            }
            if (!t.is_object()) return f;
            auto get = [&](char const* key) { return t.contains(key) ? textureValue(t[key]) : std::string(); };
            const std::string side = get("side"), up = get("up"), down = get("down");
            f[0] = up;
            f[1] = down;
            for (int i = 2; i < 6; ++i) f[static_cast<size_t>(i)] = side;
            if (std::string v = get("north"); !v.empty()) f[2] = v;
            if (std::string v = get("south"); !v.empty()) f[3] = v;
            if (std::string v = get("west"); !v.empty()) f[4] = v;
            if (std::string v = get("east"); !v.empty()) f[5] = v;
            // missing faces borrow from the others
            std::string any = !side.empty() ? side : (!up.empty() ? up : down);
            if (f[0].empty()) f[0] = any;
            if (f[1].empty()) f[1] = f[0].empty() ? any : f[0];
            for (int i = 2; i < 6; ++i) {
                if (f[static_cast<size_t>(i)].empty()) f[static_cast<size_t>(i)] = any;
            }
            return f;
        }

        struct Loader {
            Index idx;
            IWICImagingFactory* wic = nullptr;
            MaterialSet* out = nullptr;
            std::map<std::string, int> cache; // "stem|tint" -> texture index (-1 = not found)

            Blob const* blobFor(std::string const& stem) const {
                auto it = idx.blobs.find(stem);
                return it == idx.blobs.end() ? nullptr : &it->second;
            }

            /// terrain_texture key (or a file name) -> blob stem that exists, or empty
            std::string stemFor(std::string const& key) const {
                if (key.empty()) return {};
                const std::string k = lower(key);
                if (auto it = idx.terrain.find(k); it != idx.terrain.end() && blobFor(it->second)) return it->second;
                const std::string direct = textureStem(k);
                if (blobFor(direct)) return direct;
                return {};
            }

            int textureIndex(std::string const& stem, uint8_t tint) {
                const std::string ck = stem + "|" + std::to_string(tint);
                if (auto it = cache.find(ck); it != cache.end()) return it->second;
                int result = -1;
                Blob const* blob = blobFor(stem);
                std::vector<uint8_t> data;
                std::vector<uint32_t> px;
                int w = 0, h = 0;
                if (blob && readBlob(*blob, data) && (blob->tga ? decodeTga(data, px, w, h) : decodePng(wic, data, px, w, h))) {
                    WTexture t;
                    toTexture16(px, w, h, t);
                    applyTint(t, tint);
                    out->textures.push_back(t);
                    result = static_cast<int>(out->textures.size()) - 1;
                }
                cache[ck] = result;
                return result;
            }

            FaceNames faces(std::string const& name) const {
                static const std::unordered_map<std::string, std::string> alias = {
                    { "grass_block", "grass" }, { "short_grass", "tallgrass" }, { "tall_grass", "double_plant" }, { "dirt_path", "grass_path" },
                    { "oak_sapling", "sapling" }, { "cobweb", "web" }, { "lily_pad", "waterlily" }, { "bush", "short_bush" }
                };
                std::vector<std::string> names { name };
                if (auto it = alias.find(name); it != alias.end()) names.push_back(it->second);
                for (auto const& n : names) {
                    if (auto it = idx.blocks.find(n); it != idx.blocks.end()) {
                        FaceNames f = facesFromBlockJson(it->second);
                        bool any = false;
                        for (auto& s : f) {
                            if (!stemFor(s).empty()) any = true;
                        }
                        if (any) return f;
                    }
                }
                // flat names that have a file of the same name: oak_planks.png, oak_log_top.png ...
                FaceNames f;
                for (auto const& n : names) {
                    const std::string top = blobFor(n + "_top") ? n + "_top" : (blobFor(n + "_up") ? n + "_up" : "");
                    const std::string side = blobFor(n + "_side") ? n + "_side" : (blobFor(n + "_front") ? n + "_front" : (blobFor(n) ? n : ""));
                    const std::string bottom = blobFor(n + "_bottom") ? n + "_bottom" : "";
                    if (top.empty() && side.empty()) continue;
                    f[0] = top.empty() ? side : top;
                    f[1] = bottom.empty() ? (top.empty() ? side : top) : bottom;
                    for (int i = 2; i < 6; ++i) f[static_cast<size_t>(i)] = side.empty() ? f[0] : side;
                    return f;
                }
                return f;
            }
        };

        struct ComScope {
            bool inited = false;
            ComScope() {
                const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                inited = SUCCEEDED(hr);
            }
            ~ComScope() {
                if (inited) CoUninitialize();
            }
        };

    } // namespace

    // ======================================================================================== public
    std::shared_ptr<MaterialSet> buildMaterials(std::vector<ReplayWorldBlock> const& palette, fs::path packs) {
        auto set = std::make_shared<MaterialSet>();
        set->mats.resize(palette.size());
        for (size_t i = 0; i < palette.size(); ++i) set->mats[i] = classifyWorldBlock(palette[i]);

        try {
            ComScope com;
            if (packs.empty()) packs = findPacksDir();
            std::error_code ec;
            if (!packs.empty() && fs::is_directory(packs, ec)) {
                ComPtr<IWICImagingFactory> wic;
                if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) {
                    Loader ld;
                    ld.wic = wic.Get();
                    ld.out = set.get();
                    buildIndex(packs, ld.idx);
                    set->texturesFound = !ld.idx.blobs.empty();

                    for (size_t i = 0; i < palette.size(); ++i) {
                        WMaterial& m = set->mats[i];
                        if (m.shape == WShape::None) continue;
                        std::string n = lower(palette[i].name);
                        if (startsWith(n, "minecraft:")) n.erase(0, 10);
                        FaceNames faces = ld.faces(n);
                        if (m.shape == WShape::Liquid) {
                            // water / lava: the still texture on every face
                            const bool lava = m.cls == WClass::Emissive;
                            std::string stem = ld.stemFor(lava ? "lava_still" : "still_water_grey");
                            if (stem.empty()) stem = ld.stemFor(lava ? "lava_still" : "water_still_grey");
                            if (stem.empty()) stem = ld.stemFor(lava ? "lava_still" : "water_still");
                            for (auto& f : faces) f = stem;
                        }
                        bool any = false;
                        for (size_t f = 0; f < 6; ++f) {
                            const std::string stem = ld.stemFor(faces[f]);
                            if (stem.empty()) continue;
                            const int ti = ld.textureIndex(stem, m.tint);
                            if (ti >= 0) {
                                m.tex[f] = ti;
                                any = true;
                            }
                        }
                        if (any) {
                            ++set->resolved;
                            // opaque blocks whose texture has see-through texels (iron trapdoor, scaffolding, azalea ...)
                            if (m.cls == WClass::Opaque) {
                                for (int ti : m.tex) {
                                    if (ti < 0) continue;
                                    int holes = 0;
                                    for (uint32_t p : set->textures[static_cast<size_t>(ti)].px) {
                                        if (((p >> 24) & 255u) < 128u) ++holes;
                                    }
                                    if (holes > 6) {
                                        m.cls = WClass::Cutout;
                                        break;
                                    }
                                }
                            }
                            // texture-driven blocks without a hand-set strength: take the texture's own alpha
                            if (m.cls == WClass::Translucent && m.alpha <= 0.f) m.alpha = 1.f;
                        } else if (m.cls == WClass::Translucent && m.alpha <= 0.f) {
                            m.alpha = 0.5f;
                        }
                    }
                }
            }
        } catch (...) {
            // textures are optional: the flat colours already in `mats` are used
        }
        for (auto& m : set->mats) {
            if (m.cls == WClass::Translucent && m.alpha <= 0.f) m.alpha = 0.6f;
        }
        set->done.store(true, std::memory_order_release);
        return set;
    }

    std::shared_ptr<MaterialSet> buildMaterialsAsync(std::vector<ReplayWorldBlock> palette, fs::path packs) {
        // the thread owns the palette; the result is handed over through the shared set (its `done` flag)
        auto set = std::make_shared<MaterialSet>(); // stays empty until `done`: callers use their own flat materials meanwhile
        std::thread([set, palette = std::move(palette), packs = std::move(packs)]() mutable {
            auto built = buildMaterials(palette, packs);
            set->textures = std::move(built->textures);
            set->mats = std::move(built->mats);
            set->texturesFound = built->texturesFound;
            set->resolved = built->resolved;
            set->done.store(true, std::memory_order_release);
        }).detach();
        return set;
    }

} // namespace ios
