#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <shared_mutex>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <knot/error.h>
#include <knot/vfs.h>

namespace knot {

inline constexpr std::array<char, 4> kBakeMagic = {'N', 'B', 'A', 'K'};
inline constexpr std::uint16_t kBakeContainerVersion = 1;
inline constexpr std::uint32_t kBakeHeaderSize = 48;

/** @brief Logical category of a cached bake artifact. */
enum class BakeKind : std::uint16_t {
    SHProbeGrid = 1,
    Lightmap = 2,
    ReflectionProbe = 3,
    Custom = 100,
};

/** @brief Common 48-byte NBAK envelope header (serialized explicitly as Little-Endian). */
struct BakeEntryHeader {
    char magic[4] = {'N', 'B', 'A', 'K'};
    std::uint16_t containerVersion = kBakeContainerVersion;
    std::uint16_t kind = 0;
    std::uint32_t algoVersion = 0;
    std::uint32_t flags = 0;
    std::uint64_t keyHashLo = 0;
    std::uint64_t keyHashHi = 0;
    std::uint64_t payloadSize = 0;
    std::uint32_t payloadCrc32 = 0;
    std::uint32_t headerCrc32 = 0;
};
static_assert(sizeof(BakeEntryHeader) == 48);

/** @brief Deterministic 128-bit bake cache key. */
struct BakeKey {
    std::uint64_t lo = 0;
    std::uint64_t hi = 0;

    /** @brief Formats the 128-bit key as 32 lowercase hex characters. */
    std::string toHex() const;
    bool operator==(const BakeKey&) const = default;
};

/**
 * @brief Thread-safe in-memory stat cache mapping (logicalPath, size, mtimeUnixSec) -> contentCrc32.
 *
 * Protected internally by std::shared_mutex so multiple worker threads may share a single instance
 * safely when calling BakeKeyBuilder::addVfsFileFingerprint(). VFS stat() and CRC32 streaming reads
 * are always performed outside the lock.
 */
class BakeFingerprintCache {
public:
    bool lookup(const std::string& normalizedPath, std::uint64_t size, std::uint64_t mtimeUnixSec, std::uint32_t& outCrc32) const;
    void store(std::string normalizedPath, std::uint64_t size, std::uint64_t mtimeUnixSec, std::uint32_t crc32);
    void clear();

private:
    struct Entry {
        std::uint64_t size = 0;
        std::uint64_t mtimeUnixSec = 0;
        std::uint32_t crc32 = 0;
    };

    mutable std::shared_mutex m_mutex;
    std::unordered_map<std::string, Entry> m_entries;
};

/**
 * @brief Builds deterministic 128-bit BakeKeys using MurmurHash3-x64-128 with type/length-prefixed framing.
 * Never mixes file mtime into the key, guaranteeing identical keys between LocalDirBackend and ArchiveBackend.
 */
class BakeKeyBuilder {
public:
    BakeKeyBuilder& addString(std::string_view tag, std::string_view value);
    BakeKeyBuilder& addBytes(std::string_view tag, std::span<const std::byte> bytes);
    BakeKeyBuilder& addUint64(std::string_view tag, std::uint64_t value);
    /** @brief Normalizes -0.0f to +0.0f and all NaN bit patterns to canonical quiet NaN (0x7FC00000u). */
    BakeKeyBuilder& addFloat(std::string_view tag, float value);

    /**
     * @brief Mixes normalized logical path + file size + content CRC32 into the key.
     * Uses ArchiveEntry::crc32 in O(1) for ArchiveBackend; reuses devStatCache when non-null for LocalDirBackend.
     * devStatCache (BakeFingerprintCache) is internally protected by std::shared_mutex and safe for shared use.
     */
    VoidResult addVfsFileFingerprint(const Vfs& vfs, std::string_view logicalPath, BakeFingerprintCache* devStatCache = nullptr);

    BakeKey finish() const;

private:
    void appendField(std::uint8_t typeTag, std::string_view tag, std::span<const std::byte> valueBytes);

    std::vector<std::byte> m_buffer;
};

/** @brief Loaded NBAK envelope header and payload bytes. */
struct BakePayload {
    BakeEntryHeader header{};
    std::vector<std::byte> data;
};

/** @brief VFS-backed global bake cache utility using the NBAK envelope format. */
class BakeCache {
public:
    explicit BakeCache(Vfs& vfs = Vfs::get(), std::string cacheRoot = "/cache");

    /** @brief Validates label slug ([a-z0-9_-], 1..64 chars) and builds the logical .nbak path. */
    Result<std::string> resolveLogicalPath(BakeKind kind, std::string_view label, const BakeKey& key) const;

    /** @brief Serializes the NBAK header + CRC32 and writes atomically via Vfs::writeBytesAtomic(). */
    VoidResult save(BakeKind kind, std::string_view label, const BakeKey& key, std::uint32_t algoVersion, std::span<const std::byte> payload);

    /**
     * @brief Opens a stream, validates the 48-byte NBAK header first, then reads payloadSize in one allocation.
     * Returns ErrorCode::NotFound if absent, ErrorCode::ParseFailed on truncation/mismatch/CRC32 corruption.
     */
    Result<BakePayload> load(BakeKind kind, std::string_view label, const BakeKey& key, std::uint32_t algoVersion) const;

    /** @brief Validates the 48-byte header (and payload CRC32 when verifyPayload is true). */
    bool isValid(BakeKind kind, std::string_view label, const BakeKey& key, std::uint32_t algoVersion, bool verifyPayload = false) const;

    /** @brief Removes a single cache entry (idempotent if missing on ReadWrite mount; IoFailed on ReadOnly). */
    VoidResult invalidate(BakeKind kind, std::string_view label, const BakeKey& key);
    /** @brief Removes all cache entries for a kind (idempotent if missing on ReadWrite mount; IoFailed on ReadOnly). */
    VoidResult invalidateKind(BakeKind kind);

private:
    static std::string_view kindSubdir(BakeKind kind) noexcept;

    Vfs& m_vfs;
    std::string m_cacheRoot;
};

} // namespace knot
