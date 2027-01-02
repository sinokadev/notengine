#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace knot::internal {

constexpr std::array<std::uint32_t, 256> makeCrc32Table() noexcept {
    std::array<std::uint32_t, 256> table{};
    for (std::uint32_t i = 0; i < 256; ++i) {
        std::uint32_t c = i;
        for (int j = 0; j < 8; ++j) {
            if ((c & 1u) != 0u) {
                c = 0xEDB88320u ^ (c >> 1u);
            } else {
                c >>= 1u;
            }
        }
        table[i] = c;
    }
    return table;
}

inline constexpr std::array<std::uint32_t, 256> kCrc32Table = makeCrc32Table();

/** @brief Incremental IEEE 802.3 CRC32 update (initial state should be 0xFFFFFFFFu). */
inline std::uint32_t crc32Update(std::uint32_t state, std::span<const std::byte> data) noexcept {
    std::uint32_t c = state;
    for (const std::byte b : data) {
        const auto idx = static_cast<std::size_t>((c ^ static_cast<std::uint32_t>(b)) & 0xFFu);
        c = kCrc32Table[idx] ^ (c >> 8u);
    }
    return c;
}

inline std::uint32_t crc32Finalize(std::uint32_t state) noexcept {
    return state ^ 0xFFFFFFFFu;
}

/** @brief One-shot IEEE 802.3 CRC32 over a byte span. */
inline std::uint32_t crc32(std::span<const std::byte> data) noexcept {
    return crc32Finalize(crc32Update(0xFFFFFFFFu, data));
}

/** @brief FNV-1a 64-bit hash over a byte sequence. */
inline std::uint64_t fnv1a64(std::span<const std::byte> data) noexcept {
    constexpr std::uint64_t kOffsetBasis = 14695981039346656037ull;
    constexpr std::uint64_t kPrime = 1099511628211ull;
    std::uint64_t hash = kOffsetBasis;
    for (const std::byte b : data) {
        hash ^= static_cast<std::uint64_t>(b);
        hash *= kPrime;
    }
    return hash;
}

inline std::uint64_t fnv1a64(std::string_view text) noexcept {
    return fnv1a64(std::as_bytes(std::span{text.data(), text.size()}));
}

// Explicit Little-Endian serialization helpers (avoid raw struct memcpy).

inline void writeU16LE(std::span<std::byte> dst, std::size_t offset, std::uint16_t value) noexcept {
    dst[offset + 0] = static_cast<std::byte>(value & 0xFFu);
    dst[offset + 1] = static_cast<std::byte>((value >> 8u) & 0xFFu);
}

inline void writeU32LE(std::span<std::byte> dst, std::size_t offset, std::uint32_t value) noexcept {
    dst[offset + 0] = static_cast<std::byte>(value & 0xFFu);
    dst[offset + 1] = static_cast<std::byte>((value >> 8u) & 0xFFu);
    dst[offset + 2] = static_cast<std::byte>((value >> 16u) & 0xFFu);
    dst[offset + 3] = static_cast<std::byte>((value >> 24u) & 0xFFu);
}

inline void writeU64LE(std::span<std::byte> dst, std::size_t offset, std::uint64_t value) noexcept {
    for (std::size_t i = 0; i < 8; ++i) {
        dst[offset + i] = static_cast<std::byte>((value >> (i * 8u)) & 0xFFu);
    }
}

inline std::uint16_t readU16LE(std::span<const std::byte> src, std::size_t offset) noexcept {
    return static_cast<std::uint16_t>(static_cast<std::uint16_t>(src[offset + 0]) | (static_cast<std::uint16_t>(src[offset + 1]) << 8u));
}

inline std::uint32_t readU32LE(std::span<const std::byte> src, std::size_t offset) noexcept {
    return static_cast<std::uint32_t>(src[offset + 0]) | (static_cast<std::uint32_t>(src[offset + 1]) << 8u) |
           (static_cast<std::uint32_t>(src[offset + 2]) << 16u) | (static_cast<std::uint32_t>(src[offset + 3]) << 24u);
}

inline std::uint64_t readU64LE(std::span<const std::byte> src, std::size_t offset) noexcept {
    std::uint64_t value = 0;
    for (std::size_t i = 0; i < 8; ++i) {
        value |= static_cast<std::uint64_t>(src[offset + i]) << (i * 8u);
    }
    return value;
}

} // namespace knot::internal
