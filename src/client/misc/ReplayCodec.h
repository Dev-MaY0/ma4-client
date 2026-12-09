#pragma once
// Game independent knowledge about the packets a replay has to edit before the game sees them again (layouts of
// Minecraft Bedrock 1.26.x as seen in real recordings; see the notes in CLAUDE.md, "Packet replay"):
//
//   * PlayerList (0x3F) / AddPlayer (0x0C): split into per-player records so the mirror can keep who is online, and shift
//     the unique / runtime ids so replayed players never collide with the local world.
//   * ItemV4 stacks (AddPlayer held item, MobEquipment, MobArmorEquipment, AddItemActor): the numeric item id of a server
//     is only valid for that server's item registry; they are translated by name into the local game's registry, items
//     the local game does not know become a vanilla stand-in.
//   * Blocks (SubChunk 0xAE, LevelChunk 0x3A, UpdateBlock 0x15, UpdateBlockSynced 0x6E, UpdateSubChunkBlocks 0xAC): block
//     runtime ids / persistent palette names the local game does not know (server-only blocks) become a vanilla stand-in
//     instead of the "unknown block".
//
// Nothing in here touches the game; tools/replay-codec-test builds it standalone and runs it over real recordings.

#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace rcodec {

    using Bytes = std::string;

    // ---------------------------------------------------------------------------------------------- byte helpers
    bool rdVar(const uint8_t* d, size_t n, size_t& p, uint64_t& v);
    void wrVar(Bytes& out, uint64_t v);
    inline int64_t unzz(uint64_t v) { return static_cast<int64_t>(v >> 1) ^ -static_cast<int64_t>(v & 1); }
    inline uint64_t zz(int64_t v) { return (static_cast<uint64_t>(v) << 1) ^ static_cast<uint64_t>(v >> 63); }

    /// Bounds checked reader; every read past the end clears `ok` and returns 0.
    struct Reader {
        const uint8_t* d;
        size_t n;
        size_t p;
        bool ok = true;
        Reader(const uint8_t* data, size_t size, size_t pos = 0) : d(data), n(size), p(pos) {}
        [[nodiscard]] size_t left() const { return p <= n ? n - p : 0; }
        uint8_t u8();
        uint64_t var();
        int64_t zig() { return unzz(var()); }
        uint16_t u16();
        int16_t i16() { return static_cast<int16_t>(u16()); }
        uint32_t u32();
        int32_t i32() { return static_cast<int32_t>(u32()); }
        uint64_t u64();
        float f32();
        void skip(size_t k);
        /// A string with a varint length; returns its body offset / length.
        bool str(size_t& off, size_t& len);
    };

    // ---------------------------------------------------------------------------------------------- PlayerList
    struct PlayerRecord {
        bool add = false;
        Bytes uuid;         // 16 bytes
        int64_t uid = 0;    // unique entity id (add records)
        std::string name;   // user name (add records)
        Bytes bytes;        // the record exactly as it is in the packet
        size_t uidOff = 0;  // offset of the unique id inside `bytes`
        size_t uidEnd = 0;
    };
    bool parsePlayerList(const uint8_t* d, size_t n, std::vector<PlayerRecord>& out);
    /// Packet 0x3F with these records.
    Bytes buildPlayerList(std::vector<PlayerRecord> const& records);
    /// One remove record for `uuid` (as the records of a PlayerList packet).
    PlayerRecord makeRemoveRecord(Bytes const& uuid);
    /// The record with its unique id moved by `delta` (add records only).
    PlayerRecord shiftPlayerRecord(PlayerRecord const& rec, int64_t delta);
    /// A whole PlayerList packet with the unique ids of its add records shifted; empty on a parse error.
    Bytes shiftPlayerList(const uint8_t* d, size_t n, int64_t delta);

    // ---------------------------------------------------------------------------------------------- AddPlayer
    struct AddPlayerInfo {
        Bytes uuid;
        std::string name;
        uint64_t rid = 0;
        int64_t uid = 0;
        size_t ridOff = 0, ridEnd = 0; // the runtime id varint
        size_t posOff = 0;             // 3 floats (the position the client uses: eye position of a player)
        size_t itemOff = 0, itemEnd = 0; // the held ItemV4
        size_t uidOff = 0;             // li64
    };
    bool parseAddPlayer(const uint8_t* d, size_t n, AddPlayerInfo& out);
    /// AddPlayer with runtime id and unique id moved by `delta`; empty on a parse error.
    Bytes shiftAddPlayer(const uint8_t* d, size_t n, int64_t delta);
    /// A fresh AddPlayer packet (used for the recorder's own avatar). Position is the eye position.
    Bytes buildAddPlayer(Bytes const& uuid, std::string const& name, uint64_t rid, int64_t uid, float x, float y, float z, float pitch,
                         float yaw, float headYaw);
    /// MoveActorAbsolute (0x12) for a player. `y` is the eye position, angles in degrees.
    Bytes buildMoveActorAbsolute(uint64_t rid, float x, float y, float z, float pitch, float yaw, float headYaw, bool onGround, bool teleport);
    /// SetActorData (0x27) that only sets the entity flags (sneaking, sprinting ...).
    Bytes buildSetFlags(uint64_t rid, uint64_t flags);
    /// Animate (0x2C): `action` 1 = swing arm.
    Bytes buildAnimate(uint8_t action, uint64_t rid);

    /// StartGame: unique id / runtime id of the recording player (the first two fields).
    bool parseStartGameIds(const uint8_t* d, size_t n, int64_t& uid, uint64_t& rid);
    /// StartGame: block_network_ids_are_hashes (the flag after the block table); false when the layout did not parse.
    bool parseStartGameHashes(const uint8_t* d, size_t n, bool& hashes);

    // ---------------------------------------------------------------------------------------------- NBT (network format)
    /// Skips one root tag (type, empty name, value). False on a malformed / too deep tag.
    bool skipNetNbt(Reader& r);

    // ---------------------------------------------------------------------------------------------- items
    struct ItemRegistry {
        std::unordered_map<std::string, int16_t> byName;
        std::unordered_map<int16_t, std::string> byId;
    };
    bool parseItemRegistry(const uint8_t* d, size_t n, ItemRegistry& out);

    // ---------------------------------------------------------------------------------------------- block ids
    /// True when `id` is a hashed block runtime id (FNV-1a of the block state NBT) the vanilla game does not know:
    /// a server-only block.
    bool isCustomBlockHash(int32_t id);
    /// Runtime id of a vanilla block (first permutation of its states). `name` without "minecraft:".
    bool vanillaBlockHash(std::string const& name, int32_t& hash);

    // ---------------------------------------------------------------------------------------------- the rewriter
    struct RewriteStats {
        uint64_t items = 0;        // item stacks translated
        uint64_t itemsStandIn = 0; // of which replaced by a stand-in
        uint64_t blocks = 0;       // block ids / palette entries replaced
        uint64_t blocksHashed = 0; // of which hashed runtime ids (the others are persistent palette names)
        uint64_t packets = 0;      // packets that changed
        uint64_t failed = 0;       // packets that did not parse (passed through unchanged)
    };

    class Rewriter {
    public:
        /// Tells the rewriter which item registry the recording came from and which one the local game has. Either
        /// parse failing disables the item translation.
        void setItems(Bytes const& recordedItemRegistryPacket, Bytes const& localItemRegistryPacket);
        /// Blocks: `hashed` = the recording uses hashed runtime ids (StartGame flag); persistent palettes (names) are always handled.
        void setBlocks(bool hashed) { hashedBlocks_ = hashed; }
        /// Block names (with namespace) the local world defines through a behaviour pack (the Hive pack set of the replay
        /// world): a persistent palette entry with one of these names is left alone instead of becoming a stand-in.
        void setCustomBlocks(std::unordered_set<std::string> names) { customBlocks_ = std::move(names); }
        [[nodiscard]] size_t customBlockCount() const { return customBlocks_.size(); }
        /// Diagnostics: counts the names of the persistent palette entries that became a stand-in (the codec test prints
        /// them, to see which server blocks a pack set still lacks). Not owned; nullptr = off.
        void setStandInLog(std::unordered_map<std::string, uint64_t>* log) { standInLog_ = log; }
        void clear();

        /// Rewrites a recorded packet; returns true when `out` holds a changed copy.
        bool rewrite(int packetId, const uint8_t* d, size_t n, Bytes& out);

        [[nodiscard]] RewriteStats const& stats() const { return stats_; }
        [[nodiscard]] bool itemsActive() const { return itemsActive_; }

    private:
        bool rewriteItems(int packetId, const uint8_t* d, size_t n, Bytes& out);
        bool rewriteSubChunkPacket(const uint8_t* d, size_t n, Bytes& out);
        bool rewriteLevelChunk(const uint8_t* d, size_t n, Bytes& out);
        bool rewriteUpdateBlock(int packetId, const uint8_t* d, size_t n, Bytes& out);
        bool rewriteBlockUpdates(const uint8_t* d, size_t n, Bytes& out);
        int32_t mapBlock(int32_t id, bool& changed) const;
        int16_t mapItem(int16_t id, int slotKind, bool& standIn) const;

        bool itemsActive_ = false;
        bool hashedBlocks_ = true;
        std::unordered_set<std::string> customBlocks_;
        std::unordered_map<std::string, uint64_t>* standInLog_ = nullptr;
        std::unordered_map<int16_t, int16_t> itemMap_;    // recorded id -> local id (differing ids only)
        std::unordered_map<int16_t, int16_t> itemStandIn_;  // recorded id -> local stand-in id (items the local game lacks)
        std::unordered_map<int16_t, int16_t> itemStandInArmor_;
        RewriteStats stats_;
    };
}
