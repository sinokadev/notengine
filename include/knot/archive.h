#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <knot/error.h>
#include <knot/vfs.h>

namespace knot {

inline constexpr std::array<char, 4> kArchiveMagic = {'N', 'P', 'A', 'K'};
inline constexpr std::uint16_t kArchiveVersion = 1;
inline constexpr std::uint32_t kArchiveHeaderSize = 64;
inline constexpr std::uint32_t kArchiveEntrySize = 48;
inline constexpr std::uint64_t kArchiveAlignment = 16;
inline constexpr std::uint16_t kArchiveCodecNone = 0;

/** @brief On-disk .notpak archive header (64 bytes, serialized explicitly as Little-Endian). */
struct ArchiveHeader {
    char magic[4] = {'N', 'P', 'A', 'K'};
    std::uint16_t version = kArchiveVersion;
    std::uint16_t flags = 0;
    std::uint32_t headerSize = kArchiveHeaderSize;
    std::uint32_t entryCount = 0;
    std::uint64_t tocOffset = 0;
    std::uint64_t tocSize = 0;
    std::uint64_t stringTableOffset = 0;
    std::uint64_t stringTableSize = 0;
    std::uint32_t tocCrc32 = 0;
    std::uint32_t headerCrc32 = 0;
    std::uint8_t reserved[8]{};
};
static_assert(sizeof(ArchiveHeader) == 64);

/** @brief On-disk .notpak TOC entry (48 bytes, serialized explicitly as Little-Endian). */
struct ArchiveEntry {
    std::uint64_t pathHash = 0;
    std::uint64_t dataOffset = 0;
    std::uint64_t storedSize = 0;
    std::uint64_t uncompressedSize = 0;
    std::uint32_t pathOffset = 0;
    std::uint32_t pathLength = 0;
    std::uint32_t crc32 = 0;
    std::uint16_t compressionCodec = kArchiveCodecNone;
    std::uint16_t flags = 0;
};
static_assert(sizeof(ArchiveEntry) == 48);

/** @brief Metadata summary for a single entry inside an opened ArchiveBackend. */
struct ArchiveEntryInfo {
    std::string path;
    std::uint64_t dataOffset = 0;
    std::uint64_t storedSize = 0;
    std::uint64_t uncompressedSize = 0;
    std::uint32_t crc32 = 0;
    std::uint16_t compressionCodec = kArchiveCodecNone;
};

/** @brief Read-only VFS backend backed by a .notpak archive file. */
class ArchiveBackend final : public IVfsBackend {
public:
    ~ArchiveBackend() override;

    /**
     * @brief Opens and validates a .notpak archive file.
     * Validates magic, version, header/TOC CRC32, offsets, codec/flags, and every StringTable path via
     * Vfs::normalizePath() (Zip Slip defense). Returns ErrorCode::ParseFailed on corruption or invalid entries.
     */
    static Result<std::shared_ptr<ArchiveBackend>> open(const std::filesystem::path& archivePath);

    VfsBackendKind kind() const noexcept override {
        return VfsBackendKind::Archive;
    }
    bool isReadOnly() const noexcept override {
        return true;
    }

    bool exists(std::string_view relPath) const override;
    Result<VfsStat> stat(std::string_view relPath) const override;
    Result<std::vector<std::string>> list(std::string_view relDir) const override;

    /** @brief Reads the full entry payload and verifies its CRC32 (ErrorCode::ParseFailed on mismatch). */
    Result<std::vector<std::byte>> readBytes(std::string_view relPath) const override;
    /** @brief Opens a seekable read stream (does not force full-entry CRC32 during partial reads). */
    Result<std::unique_ptr<IVfsReadStream>> openRead(std::string_view relPath) const override;

    VoidResult writeBytesAtomic(std::string_view relPath, std::span<const std::byte> data) override;
    VoidResult remove(std::string_view relPath) override;

    /** @brief Returns metadata for all entries in archive order. */
    const std::vector<ArchiveEntryInfo>& entries() const noexcept {
        return m_entries;
    }

    /** @brief Performs full CRC32 verification of every entry payload in the archive. */
    VoidResult verifyAllPayloads() const;

    const std::filesystem::path& archivePath() const noexcept {
        return m_archivePath;
    }

private:
    ArchiveBackend() = default;

    std::optional<std::size_t> findEntryIndex(std::string_view relPath) const;
    VoidResult readRange(std::uint64_t offset, std::span<std::byte> dst) const;

    std::filesystem::path m_archivePath;
    std::uint64_t m_fileSize = 0;
#ifndef _WIN32
    int m_fd = -1;
#endif
    ArchiveHeader m_header{};
    std::vector<ArchiveEntryInfo> m_entries;
    std::unordered_map<std::uint64_t, std::vector<std::size_t>> m_hashIndex;
};

/** @brief Deterministic .notpak archive builder (uncompressed, 16-byte zero-padded alignment). */
class ArchiveWriter {
public:
    /** @brief Adds an in-memory payload under a normalized relative path. Fails on invalid/duplicate paths. */
    VoidResult addBytes(std::string_view rawPath, std::span<const std::byte> data);
    /** @brief Adds a file from disk under a normalized relative path. Fails on invalid/duplicate paths or I/O error. */
    VoidResult addFile(std::string_view rawPath, const std::filesystem::path& filePath);

    /** @brief Returns the number of queued entries. */
    std::size_t entryCount() const noexcept {
        return m_entries.size();
    }

    /** @brief Writes the archive deterministically (entries sorted by normalized path, atomic temp+rename). */
    VoidResult writeToFile(const std::filesystem::path& outputPath) const;

private:
    struct PendingEntry {
        std::string relPath;
        bool fromFile = false;
        std::filesystem::path sourceFile;
        std::vector<std::byte> memoryData;
    };

    std::vector<PendingEntry> m_entries;
    std::unordered_map<std::string, bool> m_seenPaths;
};

} // namespace knot
