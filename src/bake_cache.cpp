#include <knot/utility/bake_cache.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <mutex>

#include "hash_utils.h"

namespace knot {

namespace {

constexpr std::uint64_t kMurmurSeed = 0x4E4F54454E47494Eull; // "NOTENGIN"

inline std::uint64_t rotl64(std::uint64_t x, int8_t r) noexcept {
    return (x << r) | (x >> (64 - r));
}

inline std::uint64_t fmix64(std::uint64_t k) noexcept {
    k ^= k >> 33u;
    k *= 0xFF51AFD7ED558CCDull;
    k ^= k >> 33u;
    k *= 0xC4CEB9FE1A85EC53ull;
    k ^= k >> 33u;
    return k;
}

BakeKey murmurHash3_x64_128(std::span<const std::byte> data, std::uint64_t seed) noexcept {
    constexpr std::uint64_t c1 = 0x87C37B91114253D5ull;
    constexpr std::uint64_t c2 = 0x4CF5AD432745937Full;

    std::uint64_t h1 = seed;
    std::uint64_t h2 = seed;

    const std::size_t nblocks = data.size() / 16;
    for (std::size_t i = 0; i < nblocks; ++i) {
        std::uint64_t k1 = internal::readU64LE(data, i * 16);
        std::uint64_t k2 = internal::readU64LE(data, i * 16 + 8);

        k1 *= c1;
        k1 = rotl64(k1, 31);
        k1 *= c2;
        h1 ^= k1;
        h1 = rotl64(h1, 27);
        h1 += h2;
        h1 = h1 * 5 + 0x52DCE729ull;

        k2 *= c2;
        k2 = rotl64(k2, 33);
        k2 *= c1;
        h2 ^= k2;
        h2 = rotl64(h2, 31);
        h2 += h1;
        h2 = h2 * 5 + 0x38495AB5ull;
    }

    const std::size_t tailOffset = nblocks * 16;
    const std::size_t tailLen = data.size() & 15u;
    std::uint64_t k1 = 0;
    std::uint64_t k2 = 0;

    switch (tailLen) {
    case 15:
        k2 ^= static_cast<std::uint64_t>(data[tailOffset + 14]) << 48u;
        [[fallthrough]];
    case 14:
        k2 ^= static_cast<std::uint64_t>(data[tailOffset + 13]) << 40u;
        [[fallthrough]];
    case 13:
        k2 ^= static_cast<std::uint64_t>(data[tailOffset + 12]) << 32u;
        [[fallthrough]];
    case 12:
        k2 ^= static_cast<std::uint64_t>(data[tailOffset + 11]) << 24u;
        [[fallthrough]];
    case 11:
        k2 ^= static_cast<std::uint64_t>(data[tailOffset + 10]) << 16u;
        [[fallthrough]];
    case 10:
        k2 ^= static_cast<std::uint64_t>(data[tailOffset + 9]) << 8u;
        [[fallthrough]];
    case 9:
        k2 ^= static_cast<std::uint64_t>(data[tailOffset + 8]);
        k2 *= c2;
        k2 = rotl64(k2, 33);
        k2 *= c1;
        h2 ^= k2;
        [[fallthrough]];
    case 8:
        k1 ^= static_cast<std::uint64_t>(data[tailOffset + 7]) << 56u;
        [[fallthrough]];
    case 7:
        k1 ^= static_cast<std::uint64_t>(data[tailOffset + 6]) << 48u;
        [[fallthrough]];
    case 6:
        k1 ^= static_cast<std::uint64_t>(data[tailOffset + 5]) << 40u;
        [[fallthrough]];
    case 5:
        k1 ^= static_cast<std::uint64_t>(data[tailOffset + 4]) << 32u;
        [[fallthrough]];
    case 4:
        k1 ^= static_cast<std::uint64_t>(data[tailOffset + 3]) << 24u;
        [[fallthrough]];
    case 3:
        k1 ^= static_cast<std::uint64_t>(data[tailOffset + 2]) << 16u;
        [[fallthrough]];
    case 2:
        k1 ^= static_cast<std::uint64_t>(data[tailOffset + 1]) << 8u;
        [[fallthrough]];
    case 1:
        k1 ^= static_cast<std::uint64_t>(data[tailOffset + 0]);
        k1 *= c1;
        k1 = rotl64(k1, 31);
        k1 *= c2;
        h1 ^= k1;
        break;
    default:
        break;
    }

    h1 ^= static_cast<std::uint64_t>(data.size());
    h2 ^= static_cast<std::uint64_t>(data.size());

    h1 += h2;
    h2 += h1;

    h1 = fmix64(h1);
    h2 = fmix64(h2);

    h1 += h2;
    h2 += h1;

    return BakeKey{.lo = h1, .hi = h2};
}

bool isValidLabelSlug(std::string_view label) noexcept {
    if (label.empty() || label.size() > 64) {
        return false;
    }
    for (const char c : label) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (!ok) {
            return false;
        }
    }
    return true;
}

void serializeBakeHeader(const BakeEntryHeader& h, std::span<std::byte, kBakeHeaderSize> dst) noexcept {
    for (std::size_t i = 0; i < 4; ++i) {
        dst[i] = static_cast<std::byte>(h.magic[i]);
    }
    internal::writeU16LE(dst, 4, h.containerVersion);
    internal::writeU16LE(dst, 6, h.kind);
    internal::writeU32LE(dst, 8, h.algoVersion);
    internal::writeU32LE(dst, 12, h.flags);
    internal::writeU64LE(dst, 16, h.keyHashLo);
    internal::writeU64LE(dst, 24, h.keyHashHi);
    internal::writeU64LE(dst, 32, h.payloadSize);
    internal::writeU32LE(dst, 40, h.payloadCrc32);
    internal::writeU32LE(dst, 44, 0u);
    const std::uint32_t headerCrc = internal::crc32(dst);
    internal::writeU32LE(dst, 44, headerCrc);
}

Result<BakeEntryHeader> deserializeAndValidateBakeHeader(std::span<const std::byte, kBakeHeaderSize> src, std::uint64_t streamSize,
                                                         BakeKind expectedKind, const BakeKey& expectedKey, std::uint32_t expectedAlgoVersion) {
    BakeEntryHeader h{};
    for (std::size_t i = 0; i < 4; ++i) {
        h.magic[i] = static_cast<char>(src[i]);
    }
    if (std::memcmp(h.magic, kBakeMagic.data(), 4) != 0) {
        return std::unexpected(make_error(ErrorCode::ParseFailed, "Invalid NBAK magic bytes"));
    }

    h.containerVersion = internal::readU16LE(src, 4);
    h.kind = internal::readU16LE(src, 6);
    h.algoVersion = internal::readU32LE(src, 8);
    h.flags = internal::readU32LE(src, 12);
    h.keyHashLo = internal::readU64LE(src, 16);
    h.keyHashHi = internal::readU64LE(src, 24);
    h.payloadSize = internal::readU64LE(src, 32);
    h.payloadCrc32 = internal::readU32LE(src, 40);
    h.headerCrc32 = internal::readU32LE(src, 44);

    std::array<std::byte, kBakeHeaderSize> crcBuf{};
    std::copy_n(src.begin(), kBakeHeaderSize, crcBuf.begin());
    internal::writeU32LE(crcBuf, 44, 0u);
    if (internal::crc32(crcBuf) != h.headerCrc32) {
        return std::unexpected(make_error(ErrorCode::ParseFailed, "NBAK header CRC32 mismatch"));
    }

    if (h.containerVersion != kBakeContainerVersion) {
        return std::unexpected(make_error(ErrorCode::ParseFailed, "NBAK containerVersion mismatch"));
    }
    if (h.kind != static_cast<std::uint16_t>(expectedKind)) {
        return std::unexpected(make_error(ErrorCode::ParseFailed, "NBAK kind mismatch"));
    }
    if (h.algoVersion != expectedAlgoVersion) {
        return std::unexpected(make_error(ErrorCode::ParseFailed, "NBAK algoVersion mismatch"));
    }
    if (h.flags != 0) {
        return std::unexpected(make_error(ErrorCode::ParseFailed, "Unsupported NBAK header flags"));
    }
    if (h.keyHashLo != expectedKey.lo || h.keyHashHi != expectedKey.hi) {
        return std::unexpected(make_error(ErrorCode::ParseFailed, "NBAK keyHash mismatch"));
    }
    if (streamSize != static_cast<std::uint64_t>(kBakeHeaderSize) + h.payloadSize) {
        return std::unexpected(make_error(ErrorCode::ParseFailed, "NBAK file size does not match header payloadSize"));
    }

    return h;
}

Result<std::size_t> readExactFromStream(IVfsReadStream& stream, std::span<std::byte> dst) {
    std::size_t total = 0;
    while (total < dst.size()) {
        const auto got = stream.read(dst.subspan(total));
        if (!got) {
            return std::unexpected(got.error());
        }
        if (*got == 0) {
            break;
        }
        total += *got;
    }
    return total;
}

Result<std::uint32_t> computeStreamCrc32(IVfsReadStream& stream) {
    std::vector<std::byte> chunk(64 * 1024);
    std::uint32_t state = 0xFFFFFFFFu;
    while (true) {
        const auto got = stream.read(chunk);
        if (!got) {
            return std::unexpected(got.error());
        }
        if (*got == 0) {
            break;
        }
        state = internal::crc32Update(state, std::span<const std::byte>(chunk.data(), *got));
    }
    return internal::crc32Finalize(state);
}

enum class FieldTypeTag : std::uint8_t {
    String = 1,
    Bytes = 2,
    Uint64 = 3,
    Float = 4,
    FileFingerprint = 5,
};

} // namespace

// ============================================================================
// BakeKey
// ============================================================================

std::string BakeKey::toHex() const {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out(32, '0');
    auto writeWord = [&](std::uint64_t word, std::size_t startIdx) {
        for (std::size_t i = 0; i < 16; ++i) {
            const unsigned shift = static_cast<unsigned>((15 - i) * 4);
            out[startIdx + i] = kHex[(word >> shift) & 0xFu];
        }
    };
    writeWord(hi, 0);
    writeWord(lo, 16);
    return out;
}

// ============================================================================
// BakeFingerprintCache
// ============================================================================

bool BakeFingerprintCache::lookup(const std::string& normalizedPath, std::uint64_t size, std::uint64_t mtimeUnixSec, std::uint32_t& outCrc32) const {
    std::shared_lock lock(m_mutex);
    const auto it = m_entries.find(normalizedPath);
    if (it == m_entries.end()) {
        return false;
    }
    if (it->second.size != size || it->second.mtimeUnixSec != mtimeUnixSec) {
        return false;
    }
    outCrc32 = it->second.crc32;
    return true;
}

void BakeFingerprintCache::store(std::string normalizedPath, std::uint64_t size, std::uint64_t mtimeUnixSec, std::uint32_t crc32) {
    std::unique_lock lock(m_mutex);
    m_entries.insert_or_assign(std::move(normalizedPath), Entry{.size = size, .mtimeUnixSec = mtimeUnixSec, .crc32 = crc32});
}

void BakeFingerprintCache::clear() {
    std::unique_lock lock(m_mutex);
    m_entries.clear();
}

// ============================================================================
// BakeKeyBuilder
// ============================================================================

void BakeKeyBuilder::appendField(std::uint8_t typeTag, std::string_view tag, std::span<const std::byte> valueBytes) {
    const std::size_t start = m_buffer.size();
    const std::size_t added = 1 + 4 + tag.size() + 4 + valueBytes.size();
    m_buffer.resize(start + added);

    m_buffer[start] = static_cast<std::byte>(typeTag);
    internal::writeU32LE(m_buffer, start + 1, static_cast<std::uint32_t>(tag.size()));
    std::size_t cursor = start + 5;
    if (!tag.empty()) {
        std::memcpy(m_buffer.data() + cursor, tag.data(), tag.size());
        cursor += tag.size();
    }
    internal::writeU32LE(m_buffer, cursor, static_cast<std::uint32_t>(valueBytes.size()));
    cursor += 4;
    if (!valueBytes.empty()) {
        std::memcpy(m_buffer.data() + cursor, valueBytes.data(), valueBytes.size());
    }
}

BakeKeyBuilder& BakeKeyBuilder::addString(std::string_view tag, std::string_view value) {
    appendField(static_cast<std::uint8_t>(FieldTypeTag::String), tag, std::as_bytes(std::span{value.data(), value.size()}));
    return *this;
}

BakeKeyBuilder& BakeKeyBuilder::addBytes(std::string_view tag, std::span<const std::byte> bytes) {
    appendField(static_cast<std::uint8_t>(FieldTypeTag::Bytes), tag, bytes);
    return *this;
}

BakeKeyBuilder& BakeKeyBuilder::addUint64(std::string_view tag, std::uint64_t value) {
    std::array<std::byte, 8> encoded{};
    internal::writeU64LE(encoded, 0, value);
    appendField(static_cast<std::uint8_t>(FieldTypeTag::Uint64), tag, encoded);
    return *this;
}

BakeKeyBuilder& BakeKeyBuilder::addFloat(std::string_view tag, float value) {
    std::uint32_t bits = 0;
    if (std::isnan(value)) {
        bits = 0x7FC00000u; // Canonical quiet NaN
    } else if (value == 0.0f) {
        bits = 0x00000000u; // Normalize -0.0f to +0.0f
    } else {
        bits = std::bit_cast<std::uint32_t>(value);
    }
    std::array<std::byte, 4> encoded{};
    internal::writeU32LE(encoded, 0, bits);
    appendField(static_cast<std::uint8_t>(FieldTypeTag::Float), tag, encoded);
    return *this;
}

VoidResult BakeKeyBuilder::addVfsFileFingerprint(const Vfs& vfs, std::string_view logicalPath, BakeFingerprintCache* devStatCache) {
    const auto normalized = Vfs::normalizePath(logicalPath);
    if (!normalized) {
        return std::unexpected(normalized.error());
    }

    // All VFS I/O and hashing execute without holding BakeFingerprintCache locks.
    const auto st = vfs.stat(*normalized);
    if (!st) {
        return std::unexpected(st.error());
    }
    if (st->isDirectory) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Cannot fingerprint a directory: " + *normalized));
    }

    std::uint32_t contentCrc = 0;
    if (st->contentCrc32.has_value()) {
        // ArchiveBackend provides CRC32 in O(1) from TOC.
        contentCrc = *st->contentCrc32;
    } else {
        bool hit = false;
        if (devStatCache != nullptr) {
            hit = devStatCache->lookup(*normalized, st->size, st->mtimeUnixSec, contentCrc);
        }
        if (!hit) {
            auto stream = vfs.openRead(*normalized);
            if (!stream) {
                return std::unexpected(stream.error());
            }
            const auto computed = computeStreamCrc32(**stream);
            if (!computed) {
                return std::unexpected(computed.error());
            }
            contentCrc = *computed;
            if (devStatCache != nullptr) {
                devStatCache->store(*normalized, st->size, st->mtimeUnixSec, contentCrc);
            }
        }
    }

    // Never mix mtime into BakeKey so LocalDirBackend and ArchiveBackend produce identical keys.
    std::vector<std::byte> encoded(8 + 4 + normalized->size());
    internal::writeU64LE(encoded, 0, st->size);
    internal::writeU32LE(encoded, 8, contentCrc);
    std::memcpy(encoded.data() + 12, normalized->data(), normalized->size());

    appendField(static_cast<std::uint8_t>(FieldTypeTag::FileFingerprint), *normalized, encoded);
    return {};
}

BakeKey BakeKeyBuilder::finish() const {
    return murmurHash3_x64_128(m_buffer, kMurmurSeed);
}

// ============================================================================
// BakeCache
// ============================================================================

BakeCache::BakeCache(Vfs& vfs, std::string cacheRoot) : m_vfs(vfs), m_cacheRoot(std::move(cacheRoot)) {
    if (const auto norm = Vfs::normalizePath(m_cacheRoot)) {
        m_cacheRoot = *norm;
    }
}

std::string_view BakeCache::kindSubdir(BakeKind kind) noexcept {
    switch (kind) {
    case BakeKind::SHProbeGrid:
        return "sh_probes";
    case BakeKind::Lightmap:
        return "lightmaps";
    case BakeKind::ReflectionProbe:
        return "reflection_probes";
    case BakeKind::Custom:
    default:
        return "custom";
    }
}

Result<std::string> BakeCache::resolveLogicalPath(BakeKind kind, std::string_view label, const BakeKey& key) const {
    if (!isValidLabelSlug(label)) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "BakeCache label must be 1..64 chars of [a-z0-9_-]"));
    }

    const std::string base = (m_cacheRoot == "/") ? std::string() : m_cacheRoot;
    std::string raw = base + "/" + std::string(kindSubdir(kind)) + "/" + std::string(label) + "_" + key.toHex() + ".nbak";
    return Vfs::normalizePath(raw);
}

VoidResult BakeCache::save(BakeKind kind, std::string_view label, const BakeKey& key, std::uint32_t algoVersion, std::span<const std::byte> payload) {
    const auto path = resolveLogicalPath(kind, label, key);
    if (!path) {
        return std::unexpected(path.error());
    }

    BakeEntryHeader header{};
    header.containerVersion = kBakeContainerVersion;
    header.kind = static_cast<std::uint16_t>(kind);
    header.algoVersion = algoVersion;
    header.flags = 0;
    header.keyHashLo = key.lo;
    header.keyHashHi = key.hi;
    header.payloadSize = static_cast<std::uint64_t>(payload.size());
    header.payloadCrc32 = internal::crc32(payload);

    std::vector<std::byte> fileBytes(kBakeHeaderSize + payload.size());
    serializeBakeHeader(header, std::span<std::byte, kBakeHeaderSize>(fileBytes.data(), kBakeHeaderSize));
    if (!payload.empty()) {
        std::memcpy(fileBytes.data() + kBakeHeaderSize, payload.data(), payload.size());
    }

    return m_vfs.writeBytesAtomic(*path, fileBytes);
}

Result<BakePayload> BakeCache::load(BakeKind kind, std::string_view label, const BakeKey& key, std::uint32_t algoVersion) const {
    const auto path = resolveLogicalPath(kind, label, key);
    if (!path) {
        return std::unexpected(path.error());
    }

    auto streamResult = m_vfs.openRead(*path);
    if (!streamResult) {
        return std::unexpected(streamResult.error());
    }
    auto& stream = *streamResult;

    const std::uint64_t streamSize = stream->size();
    if (streamSize < kBakeHeaderSize) {
        return std::unexpected(make_error(ErrorCode::ParseFailed, "NBAK cache entry is truncated"));
    }

    std::array<std::byte, kBakeHeaderSize> headerBuf{};
    const auto headerRead = readExactFromStream(*stream, headerBuf);
    if (!headerRead) {
        return std::unexpected(headerRead.error());
    }
    if (*headerRead != kBakeHeaderSize) {
        return std::unexpected(make_error(ErrorCode::ParseFailed, "Failed to read complete NBAK header"));
    }

    const auto header = deserializeAndValidateBakeHeader(headerBuf, streamSize, kind, key, algoVersion);
    if (!header) {
        return std::unexpected(header.error());
    }

    BakePayload out{};
    out.header = *header;
    out.data.resize(static_cast<std::size_t>(header->payloadSize));
    if (!out.data.empty()) {
        const auto payloadRead = readExactFromStream(*stream, out.data);
        if (!payloadRead) {
            return std::unexpected(payloadRead.error());
        }
        if (*payloadRead != out.data.size()) {
            return std::unexpected(make_error(ErrorCode::ParseFailed, "NBAK payload is truncated"));
        }
    }

    const std::uint32_t actualCrc = internal::crc32(out.data);
    if (actualCrc != header->payloadCrc32) {
        return std::unexpected(make_error(ErrorCode::ParseFailed, "NBAK payload CRC32 mismatch"));
    }

    return out;
}

bool BakeCache::isValid(BakeKind kind, std::string_view label, const BakeKey& key, std::uint32_t algoVersion, bool verifyPayload) const {
    const auto path = resolveLogicalPath(kind, label, key);
    if (!path) {
        return false;
    }

    auto streamResult = m_vfs.openRead(*path);
    if (!streamResult) {
        return false;
    }
    auto& stream = *streamResult;

    const std::uint64_t streamSize = stream->size();
    if (streamSize < kBakeHeaderSize) {
        return false;
    }

    std::array<std::byte, kBakeHeaderSize> headerBuf{};
    const auto headerRead = readExactFromStream(*stream, headerBuf);
    if (!headerRead || *headerRead != kBakeHeaderSize) {
        return false;
    }

    const auto header = deserializeAndValidateBakeHeader(headerBuf, streamSize, kind, key, algoVersion);
    if (!header) {
        return false;
    }

    if (!verifyPayload) {
        return true;
    }

    const auto actualCrc = computeStreamCrc32(*stream);
    return actualCrc.has_value() && *actualCrc == header->payloadCrc32;
}

VoidResult BakeCache::invalidate(BakeKind kind, std::string_view label, const BakeKey& key) {
    const auto path = resolveLogicalPath(kind, label, key);
    if (!path) {
        return std::unexpected(path.error());
    }

    const auto res = m_vfs.remove(*path);
    if (!res && res.error().code == ErrorCode::NotFound) {
        return {};
    }
    return res;
}

VoidResult BakeCache::invalidateKind(BakeKind kind) {
    const std::string base = (m_cacheRoot == "/") ? std::string() : m_cacheRoot;
    const auto dirPath = Vfs::normalizePath(base + "/" + std::string(kindSubdir(kind)));
    if (!dirPath) {
        return std::unexpected(dirPath.error());
    }

    const auto entries = m_vfs.list(*dirPath);
    if (!entries) {
        if (entries.error().code == ErrorCode::NotFound) {
            // Still ensure ReadOnly mounts report IoFailed.
            return m_vfs.remove(*dirPath + "/__nonexistent__");
        }
        return std::unexpected(entries.error());
    }

    for (const auto& name : *entries) {
        const auto res = m_vfs.remove(*dirPath + "/" + name);
        if (!res && res.error().code != ErrorCode::NotFound) {
            return res;
        }
    }
    return {};
}

} // namespace knot
