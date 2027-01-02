#include <knot/archive.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <limits>
#include <set>
#include <sstream>
#include <thread>

#include "hash_utils.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <process.h>
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace knot {

namespace {

namespace fs = std::filesystem;

std::atomic<std::uint64_t> gArchiveTempSeq{1};

std::uint64_t alignUp(std::uint64_t value, std::uint64_t alignment) noexcept {
    const std::uint64_t rem = value % alignment;
    return rem == 0 ? value : value + (alignment - rem);
}

bool checkedAdd(std::uint64_t a, std::uint64_t b, std::uint64_t& out) noexcept {
    if (a > std::numeric_limits<std::uint64_t>::max() - b) {
        return false;
    }
    out = a + b;
    return true;
}

std::string toRelPath(std::string_view normalized) {
    if (normalized.size() <= 1) {
        return {};
    }
    return std::string(normalized.substr(1));
}

void serializeHeader(const ArchiveHeader& header, std::span<std::byte, kArchiveHeaderSize> dst) noexcept {
    std::fill(dst.begin(), dst.end(), std::byte{0});
    for (std::size_t i = 0; i < 4; ++i) {
        dst[i] = static_cast<std::byte>(header.magic[i]);
    }
    internal::writeU16LE(dst, 4, header.version);
    internal::writeU16LE(dst, 6, header.flags);
    internal::writeU32LE(dst, 8, header.headerSize);
    internal::writeU32LE(dst, 12, header.entryCount);
    internal::writeU64LE(dst, 16, header.tocOffset);
    internal::writeU64LE(dst, 24, header.tocSize);
    internal::writeU64LE(dst, 32, header.stringTableOffset);
    internal::writeU64LE(dst, 40, header.stringTableSize);
    internal::writeU32LE(dst, 48, header.tocCrc32);
    internal::writeU32LE(dst, 52, 0u); // headerCrc32 zeroed during hash calculation
    // reserved[8] at 56..63 remains 0
    const std::uint32_t headerCrc = internal::crc32(dst);
    internal::writeU32LE(dst, 52, headerCrc);
}

Result<ArchiveHeader> deserializeAndValidateHeader(std::span<const std::byte> src, std::uint64_t fileSize) {
    if (src.size() < kArchiveHeaderSize || fileSize < kArchiveHeaderSize) {
        return std::unexpected(make_error(ErrorCode::ParseFailed, "Archive file is smaller than header size"));
    }

    ArchiveHeader h{};
    for (std::size_t i = 0; i < 4; ++i) {
        h.magic[i] = static_cast<char>(src[i]);
    }
    if (std::memcmp(h.magic, kArchiveMagic.data(), 4) != 0) {
        return std::unexpected(make_error(ErrorCode::ParseFailed, "Invalid .notpak magic bytes"));
    }

    h.version = internal::readU16LE(src, 4);
    h.flags = internal::readU16LE(src, 6);
    h.headerSize = internal::readU32LE(src, 8);
    h.entryCount = internal::readU32LE(src, 12);
    h.tocOffset = internal::readU64LE(src, 16);
    h.tocSize = internal::readU64LE(src, 24);
    h.stringTableOffset = internal::readU64LE(src, 32);
    h.stringTableSize = internal::readU64LE(src, 40);
    h.tocCrc32 = internal::readU32LE(src, 48);
    h.headerCrc32 = internal::readU32LE(src, 52);
    for (std::size_t i = 0; i < 8; ++i) {
        h.reserved[i] = static_cast<std::uint8_t>(src[56 + i]);
    }

    if (h.version != kArchiveVersion) {
        return std::unexpected(make_error(ErrorCode::ParseFailed, "Unsupported .notpak version"));
    }
    if (h.flags != 0) {
        return std::unexpected(make_error(ErrorCode::ParseFailed, "Unsupported .notpak header flags"));
    }
    if (h.headerSize != kArchiveHeaderSize) {
        return std::unexpected(make_error(ErrorCode::ParseFailed, "Unexpected .notpak headerSize"));
    }

    std::array<std::byte, kArchiveHeaderSize> crcBuf{};
    std::copy_n(src.begin(), kArchiveHeaderSize, crcBuf.begin());
    internal::writeU32LE(crcBuf, 52, 0u);
    const std::uint32_t expectedHeaderCrc = internal::crc32(crcBuf);
    if (expectedHeaderCrc != h.headerCrc32) {
        return std::unexpected(make_error(ErrorCode::ParseFailed, "Archive header CRC32 mismatch"));
    }

    const std::uint64_t expectedTocSize = static_cast<std::uint64_t>(h.entryCount) * kArchiveEntrySize;
    if (h.tocSize != expectedTocSize) {
        return std::unexpected(make_error(ErrorCode::ParseFailed, "Archive tocSize does not match entryCount"));
    }
    if (h.tocOffset < kArchiveHeaderSize || (h.tocOffset % kArchiveAlignment) != 0) {
        return std::unexpected(make_error(ErrorCode::ParseFailed, "Invalid .notpak tocOffset alignment or range"));
    }

    std::uint64_t tocEnd = 0;
    if (!checkedAdd(h.tocOffset, h.tocSize, tocEnd) || tocEnd > fileSize) {
        return std::unexpected(make_error(ErrorCode::ParseFailed, "Archive TOC exceeds file bounds"));
    }
    if (h.stringTableOffset < tocEnd) {
        return std::unexpected(make_error(ErrorCode::ParseFailed, "Archive stringTableOffset overlaps TOC"));
    }

    std::uint64_t strEnd = 0;
    if (!checkedAdd(h.stringTableOffset, h.stringTableSize, strEnd) || strEnd > fileSize) {
        return std::unexpected(make_error(ErrorCode::ParseFailed, "Archive string table exceeds file bounds"));
    }

    if (h.entryCount == 0 && (h.tocSize != 0 || h.stringTableSize != 0 || h.tocCrc32 != 0)) {
        return std::unexpected(make_error(ErrorCode::ParseFailed, "Empty archive must have zero TOC/string/CRC"));
    }

    return h;
}

void serializeEntry(const ArchiveEntry& entry, std::span<std::byte, kArchiveEntrySize> dst) noexcept {
    internal::writeU64LE(dst, 0, entry.pathHash);
    internal::writeU64LE(dst, 8, entry.dataOffset);
    internal::writeU64LE(dst, 16, entry.storedSize);
    internal::writeU64LE(dst, 24, entry.uncompressedSize);
    internal::writeU32LE(dst, 32, entry.pathOffset);
    internal::writeU32LE(dst, 36, entry.pathLength);
    internal::writeU32LE(dst, 40, entry.crc32);
    internal::writeU16LE(dst, 44, entry.compressionCodec);
    internal::writeU16LE(dst, 46, entry.flags);
}

ArchiveEntry deserializeEntry(std::span<const std::byte> src) noexcept {
    ArchiveEntry e{};
    e.pathHash = internal::readU64LE(src, 0);
    e.dataOffset = internal::readU64LE(src, 8);
    e.storedSize = internal::readU64LE(src, 16);
    e.uncompressedSize = internal::readU64LE(src, 24);
    e.pathOffset = internal::readU32LE(src, 32);
    e.pathLength = internal::readU32LE(src, 36);
    e.crc32 = internal::readU32LE(src, 40);
    e.compressionCodec = internal::readU16LE(src, 44);
    e.flags = internal::readU16LE(src, 46);
    return e;
}

VoidResult writeZeros(std::ofstream& out, std::uint64_t count) {
    static constexpr std::array<std::byte, 4096> kZeros{};
    std::uint64_t remaining = count;
    while (remaining > 0) {
        const std::size_t chunk = static_cast<std::size_t>(std::min<std::uint64_t>(remaining, kZeros.size()));
        out.write(reinterpret_cast<const char*>(kZeros.data()), static_cast<std::streamsize>(chunk));
        if (!out) {
            return std::unexpected(make_error(ErrorCode::IoFailed, "Failed writing padding to archive"));
        }
        remaining -= chunk;
    }
    return {};
}

#ifndef _WIN32
VoidResult preadExact(int fd, std::uint64_t offset, std::span<std::byte> dst) {
    std::size_t total = 0;
    while (total < dst.size()) {
        const ssize_t n = ::pread(fd, dst.data() + total, dst.size() - total, static_cast<off_t>(offset + total));
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return std::unexpected(make_error(ErrorCode::IoFailed, "pread failed on archive file"));
        }
        if (n == 0) {
            return std::unexpected(make_error(ErrorCode::ParseFailed, "Unexpected EOF reading archive file"));
        }
        total += static_cast<std::size_t>(n);
    }
    return {};
}
#endif

class ArchiveReadStream final : public IVfsReadStream {
public:
#ifdef _WIN32
    ArchiveReadStream(HANDLE handle, std::uint64_t baseOffset, std::uint64_t size) : m_handle(handle), m_baseOffset(baseOffset), m_size(size) {
    }
    ~ArchiveReadStream() override {
        if (m_handle != INVALID_HANDLE_VALUE) {
            CloseHandle(m_handle);
        }
    }

    Result<std::size_t> read(std::span<std::byte> dst) override {
        if (dst.empty() || m_pos >= m_size) {
            return std::size_t{0};
        }
        const std::uint64_t remaining = m_size - m_pos;
        const std::size_t toRead = static_cast<std::size_t>(std::min<std::uint64_t>(dst.size(), remaining));

        std::size_t total = 0;
        while (total < toRead) {
            const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(toRead - total, static_cast<std::size_t>(1u << 24u)));
            DWORD got = 0;
            if (!ReadFile(m_handle, dst.data() + total, chunk, &got, nullptr)) {
                return std::unexpected(make_error(ErrorCode::IoFailed, "ReadFile failed on archive stream"));
            }
            if (got == 0) {
                break;
            }
            total += got;
            m_pos += got;
        }
        return total;
    }

    VoidResult seek(std::uint64_t offset) override {
        if (offset > m_size) {
            return std::unexpected(make_error(ErrorCode::InvalidArgument, "Seek offset exceeds archive entry size"));
        }
        LARGE_INTEGER dist{};
        dist.QuadPart = static_cast<LONGLONG>(m_baseOffset + offset);
        if (!SetFilePointerEx(m_handle, dist, nullptr, FILE_BEGIN)) {
            return std::unexpected(make_error(ErrorCode::IoFailed, "SetFilePointerEx failed on archive stream"));
        }
        m_pos = offset;
        return {};
    }

    std::uint64_t tell() const override {
        return m_pos;
    }
    std::uint64_t size() const override {
        return m_size;
    }

private:
    HANDLE m_handle = INVALID_HANDLE_VALUE;
    std::uint64_t m_baseOffset = 0;
    std::uint64_t m_size = 0;
    std::uint64_t m_pos = 0;
#else
    ArchiveReadStream(int fd, std::uint64_t baseOffset, std::uint64_t size) : m_fd(fd), m_baseOffset(baseOffset), m_size(size) {
    }

    Result<std::size_t> read(std::span<std::byte> dst) override {
        if (dst.empty() || m_pos >= m_size) {
            return std::size_t{0};
        }
        const std::uint64_t remaining = m_size - m_pos;
        const std::size_t toRead = static_cast<std::size_t>(std::min<std::uint64_t>(dst.size(), remaining));
        const auto res = preadExact(m_fd, m_baseOffset + m_pos, dst.subspan(0, toRead));
        if (!res) {
            return std::unexpected(res.error());
        }
        m_pos += toRead;
        return toRead;
    }

    VoidResult seek(std::uint64_t offset) override {
        if (offset > m_size) {
            return std::unexpected(make_error(ErrorCode::InvalidArgument, "Seek offset exceeds archive entry size"));
        }
        m_pos = offset;
        return {};
    }

    std::uint64_t tell() const override {
        return m_pos;
    }
    std::uint64_t size() const override {
        return m_size;
    }

private:
    int m_fd = -1;
    std::uint64_t m_baseOffset = 0;
    std::uint64_t m_size = 0;
    std::uint64_t m_pos = 0;
#endif
};

} // namespace

// ============================================================================
// ArchiveBackend
// ============================================================================

ArchiveBackend::~ArchiveBackend() {
#ifndef _WIN32
    if (m_fd >= 0) {
        ::close(m_fd);
        m_fd = -1;
    }
#endif
}

VoidResult ArchiveBackend::readRange(std::uint64_t offset, std::span<std::byte> dst) const {
    if (dst.empty()) {
        return {};
    }
    std::uint64_t end = 0;
    if (!checkedAdd(offset, dst.size(), end) || end > m_fileSize) {
        return std::unexpected(make_error(ErrorCode::ParseFailed, "Archive read range exceeds file bounds"));
    }

#ifdef _WIN32
    HANDLE handle = CreateFileW(m_archivePath.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return std::unexpected(make_error(ErrorCode::IoFailed, "Failed to open archive file for reading"));
    }
    LARGE_INTEGER dist{};
    dist.QuadPart = static_cast<LONGLONG>(offset);
    if (!SetFilePointerEx(handle, dist, nullptr, FILE_BEGIN)) {
        CloseHandle(handle);
        return std::unexpected(make_error(ErrorCode::IoFailed, "SetFilePointerEx failed on archive file"));
    }
    std::size_t total = 0;
    while (total < dst.size()) {
        const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(dst.size() - total, static_cast<std::size_t>(1u << 24u)));
        DWORD got = 0;
        if (!ReadFile(handle, dst.data() + total, chunk, &got, nullptr) || got == 0) {
            CloseHandle(handle);
            return std::unexpected(make_error(ErrorCode::IoFailed, "ReadFile failed on archive file"));
        }
        total += got;
    }
    CloseHandle(handle);
    return {};
#else
    return preadExact(m_fd, offset, dst);
#endif
}

Result<std::shared_ptr<ArchiveBackend>> ArchiveBackend::open(const fs::path& archivePath) {
    std::error_code ec;
    if (!fs::exists(archivePath, ec) || ec) {
        return std::unexpected(make_error(ErrorCode::NotFound, "Archive file not found: " + archivePath.string()));
    }
    const auto sz = fs::file_size(archivePath, ec);
    if (ec) {
        return std::unexpected(make_error(ErrorCode::IoFailed, "Failed to query archive file size"));
    }

    auto backend = std::shared_ptr<ArchiveBackend>(new ArchiveBackend());
    backend->m_archivePath = archivePath;
    backend->m_fileSize = static_cast<std::uint64_t>(sz);

#ifndef _WIN32
    backend->m_fd = ::open(archivePath.c_str(), O_RDONLY);
    if (backend->m_fd < 0) {
        return std::unexpected(make_error(ErrorCode::IoFailed, "Failed to open archive file: " + archivePath.string()));
    }
#endif

    std::array<std::byte, kArchiveHeaderSize> headerBuf{};
    const auto headerRead = backend->readRange(0, headerBuf);
    if (!headerRead) {
        return std::unexpected(headerRead.error());
    }

    auto parsedHeader = deserializeAndValidateHeader(headerBuf, backend->m_fileSize);
    if (!parsedHeader) {
        return std::unexpected(parsedHeader.error());
    }
    backend->m_header = *parsedHeader;

    if (backend->m_header.entryCount == 0) {
        return backend;
    }

    std::vector<std::byte> tocBytes(static_cast<std::size_t>(backend->m_header.tocSize));
    std::vector<std::byte> strBytes(static_cast<std::size_t>(backend->m_header.stringTableSize));

    if (const auto res = backend->readRange(backend->m_header.tocOffset, tocBytes); !res) {
        return std::unexpected(res.error());
    }
    if (const auto res = backend->readRange(backend->m_header.stringTableOffset, strBytes); !res) {
        return std::unexpected(res.error());
    }

    std::uint32_t tocState = 0xFFFFFFFFu;
    tocState = internal::crc32Update(tocState, tocBytes);
    tocState = internal::crc32Update(tocState, strBytes);
    const std::uint32_t tocCrc = internal::crc32Finalize(tocState);
    if (tocCrc != backend->m_header.tocCrc32) {
        return std::unexpected(make_error(ErrorCode::ParseFailed, "Archive TOC/StringTable CRC32 mismatch"));
    }

    backend->m_entries.reserve(backend->m_header.entryCount);
    std::unordered_map<std::string, bool> seenPaths;
    seenPaths.reserve(backend->m_header.entryCount);

    for (std::uint32_t i = 0; i < backend->m_header.entryCount; ++i) {
        const std::size_t off = static_cast<std::size_t>(i) * kArchiveEntrySize;
        const ArchiveEntry entry = deserializeEntry(std::span<const std::byte>(tocBytes.data() + off, kArchiveEntrySize));

        if (entry.compressionCodec != kArchiveCodecNone) {
            return std::unexpected(make_error(ErrorCode::ParseFailed, "Unsupported archive compression codec"));
        }
        if (entry.flags != 0) {
            return std::unexpected(make_error(ErrorCode::ParseFailed, "Unsupported archive entry flags"));
        }
        if (entry.storedSize != entry.uncompressedSize) {
            return std::unexpected(make_error(ErrorCode::ParseFailed, "Uncompressed archive entry storedSize != uncompressedSize"));
        }
        if (entry.dataOffset < kArchiveHeaderSize || (entry.dataOffset % kArchiveAlignment) != 0) {
            return std::unexpected(make_error(ErrorCode::ParseFailed, "Archive entry dataOffset misaligned or invalid"));
        }

        std::uint64_t payloadEnd = 0;
        if (!checkedAdd(entry.dataOffset, entry.storedSize, payloadEnd) || payloadEnd > backend->m_header.tocOffset) {
            return std::unexpected(make_error(ErrorCode::ParseFailed, "Archive entry payload exceeds data region"));
        }

        std::uint64_t pathEnd = 0;
        if (!checkedAdd(entry.pathOffset, entry.pathLength, pathEnd) || pathEnd > strBytes.size()) {
            return std::unexpected(make_error(ErrorCode::ParseFailed, "Archive entry path exceeds StringTable bounds"));
        }

        const std::string_view rawPath(reinterpret_cast<const char*>(strBytes.data() + entry.pathOffset), entry.pathLength);
        // Zip Slip defense: validate every StringTable entry with Vfs::normalizePath().
        if (rawPath.empty() || rawPath.front() == '/' || rawPath.front() == '\\') {
            return std::unexpected(make_error(ErrorCode::ParseFailed, "Archive entry path must be a relative logical path"));
        }
        const auto normalized = Vfs::normalizePath(rawPath);
        if (!normalized || *normalized == "/") {
            return std::unexpected(make_error(ErrorCode::ParseFailed, "Archive entry path failed VFS normalization (Zip Slip defense)"));
        }
        const std::string relPath = toRelPath(*normalized);
        if (relPath != rawPath) {
            return std::unexpected(make_error(ErrorCode::ParseFailed, "Archive entry path is not in canonical normalized form"));
        }

        const std::uint64_t expectedHash = internal::fnv1a64(relPath);
        if (entry.pathHash != expectedHash) {
            return std::unexpected(make_error(ErrorCode::ParseFailed, "Archive entry pathHash mismatch"));
        }
        if (!seenPaths.emplace(relPath, true).second) {
            return std::unexpected(make_error(ErrorCode::ParseFailed, "Archive contains duplicate entry path"));
        }

        const std::size_t idx = backend->m_entries.size();
        backend->m_entries.push_back(ArchiveEntryInfo{
            .path = relPath,
            .dataOffset = entry.dataOffset,
            .storedSize = entry.storedSize,
            .uncompressedSize = entry.uncompressedSize,
            .crc32 = entry.crc32,
            .compressionCodec = entry.compressionCodec,
        });
        backend->m_hashIndex[entry.pathHash].push_back(idx);
    }

    return backend;
}

std::optional<std::size_t> ArchiveBackend::findEntryIndex(std::string_view relPath) const {
    const std::uint64_t hash = internal::fnv1a64(relPath);
    const auto it = m_hashIndex.find(hash);
    if (it == m_hashIndex.end()) {
        return std::nullopt;
    }
    for (const std::size_t idx : it->second) {
        if (m_entries[idx].path == relPath) {
            return idx;
        }
    }
    return std::nullopt;
}

bool ArchiveBackend::exists(std::string_view relPath) const {
    if (relPath.empty()) {
        return true;
    }
    if (findEntryIndex(relPath).has_value()) {
        return true;
    }
    const std::string prefix = std::string(relPath) + "/";
    for (const auto& entry : m_entries) {
        if (entry.path.starts_with(prefix)) {
            return true;
        }
    }
    return false;
}

Result<VfsStat> ArchiveBackend::stat(std::string_view relPath) const {
    if (relPath.empty()) {
        VfsStat dir{};
        dir.isDirectory = true;
        dir.readOnly = true;
        dir.mtimeUnixSec = 0;
        dir.contentCrc32 = std::nullopt;
        dir.backendKind = VfsBackendKind::Archive;
        return dir;
    }

    if (const auto idx = findEntryIndex(relPath)) {
        const auto& entry = m_entries[*idx];
        VfsStat st{};
        st.size = entry.uncompressedSize;
        st.mtimeUnixSec = 0; // Deterministic
        st.contentCrc32 = entry.crc32;
        st.isDirectory = false;
        st.readOnly = true;
        st.backendKind = VfsBackendKind::Archive;
        return st;
    }

    const std::string prefix = std::string(relPath) + "/";
    for (const auto& entry : m_entries) {
        if (entry.path.starts_with(prefix)) {
            VfsStat dir{};
            dir.isDirectory = true;
            dir.readOnly = true;
            dir.mtimeUnixSec = 0;
            dir.contentCrc32 = std::nullopt;
            dir.backendKind = VfsBackendKind::Archive;
            return dir;
        }
    }

    return std::unexpected(make_error(ErrorCode::NotFound, "Archive entry not found: " + std::string(relPath)));
}

Result<std::vector<std::string>> ArchiveBackend::list(std::string_view relDir) const {
    std::string prefix;
    if (!relDir.empty()) {
        prefix = std::string(relDir) + "/";
    }

    std::set<std::string> children;
    bool matchedAny = relDir.empty();

    for (const auto& entry : m_entries) {
        if (!prefix.empty() && !entry.path.starts_with(prefix)) {
            continue;
        }
        matchedAny = true;
        const std::string_view rest = std::string_view(entry.path).substr(prefix.size());
        const std::size_t slash = rest.find('/');
        if (slash == std::string_view::npos) {
            children.emplace(rest);
        } else {
            children.emplace(rest.substr(0, slash));
        }
    }

    if (!matchedAny) {
        return std::unexpected(make_error(ErrorCode::NotFound, "Archive directory not found: " + std::string(relDir)));
    }
    return std::vector<std::string>(children.begin(), children.end());
}

Result<std::vector<std::byte>> ArchiveBackend::readBytes(std::string_view relPath) const {
    const auto idx = findEntryIndex(relPath);
    if (!idx) {
        return std::unexpected(make_error(ErrorCode::NotFound, "Archive entry not found: " + std::string(relPath)));
    }

    const auto& entry = m_entries[*idx];
    std::vector<std::byte> data(static_cast<std::size_t>(entry.storedSize));
    if (const auto res = readRange(entry.dataOffset, data); !res) {
        return std::unexpected(res.error());
    }

    const std::uint32_t actualCrc = internal::crc32(data);
    if (actualCrc != entry.crc32) {
        return std::unexpected(make_error(ErrorCode::ParseFailed, "Archive entry payload CRC32 mismatch: " + entry.path));
    }
    return data;
}

Result<std::unique_ptr<IVfsReadStream>> ArchiveBackend::openRead(std::string_view relPath) const {
    const auto idx = findEntryIndex(relPath);
    if (!idx) {
        return std::unexpected(make_error(ErrorCode::NotFound, "Archive entry not found: " + std::string(relPath)));
    }
    const auto& entry = m_entries[*idx];

#ifdef _WIN32
    HANDLE handle = CreateFileW(m_archivePath.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return std::unexpected(make_error(ErrorCode::IoFailed, "Failed to open archive file for streaming"));
    }
    LARGE_INTEGER dist{};
    dist.QuadPart = static_cast<LONGLONG>(entry.dataOffset);
    if (!SetFilePointerEx(handle, dist, nullptr, FILE_BEGIN)) {
        CloseHandle(handle);
        return std::unexpected(make_error(ErrorCode::IoFailed, "SetFilePointerEx failed opening archive stream"));
    }
    return std::unique_ptr<IVfsReadStream>(std::make_unique<ArchiveReadStream>(handle, entry.dataOffset, entry.storedSize));
#else
    return std::unique_ptr<IVfsReadStream>(std::make_unique<ArchiveReadStream>(m_fd, entry.dataOffset, entry.storedSize));
#endif
}

VoidResult ArchiveBackend::writeBytesAtomic(std::string_view, std::span<const std::byte>) {
    return std::unexpected(make_error(ErrorCode::IoFailed, "ArchiveBackend is read-only"));
}

VoidResult ArchiveBackend::remove(std::string_view) {
    return std::unexpected(make_error(ErrorCode::IoFailed, "ArchiveBackend is read-only"));
}

VoidResult ArchiveBackend::verifyAllPayloads() const {
    std::vector<std::byte> chunk(64 * 1024);
    for (const auto& entry : m_entries) {
        std::uint64_t remaining = entry.storedSize;
        std::uint64_t offset = entry.dataOffset;
        std::uint32_t crcState = 0xFFFFFFFFu;
        while (remaining > 0) {
            const std::size_t n = static_cast<std::size_t>(std::min<std::uint64_t>(remaining, chunk.size()));
            if (const auto res = readRange(offset, std::span<std::byte>(chunk.data(), n)); !res) {
                return std::unexpected(res.error());
            }
            crcState = internal::crc32Update(crcState, std::span<const std::byte>(chunk.data(), n));
            offset += n;
            remaining -= n;
        }
        const std::uint32_t actualCrc = internal::crc32Finalize(crcState);
        if (actualCrc != entry.crc32) {
            return std::unexpected(make_error(ErrorCode::ParseFailed, "Payload CRC32 mismatch for entry: " + entry.path));
        }
    }
    return {};
}

// ============================================================================
// ArchiveWriter
// ============================================================================

VoidResult ArchiveWriter::addBytes(std::string_view rawPath, std::span<const std::byte> data) {
    const auto normalized = Vfs::normalizePath(rawPath);
    if (!normalized || *normalized == "/") {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Invalid archive entry path"));
    }
    const std::string relPath = toRelPath(*normalized);
    if (!m_seenPaths.emplace(relPath, true).second) {
        return std::unexpected(make_error(ErrorCode::AlreadyExists, "Duplicate archive entry path: " + relPath));
    }

    PendingEntry pending{};
    pending.relPath = relPath;
    pending.fromFile = false;
    pending.memoryData.assign(data.begin(), data.end());
    m_entries.push_back(std::move(pending));
    return {};
}

VoidResult ArchiveWriter::addFile(std::string_view rawPath, const fs::path& filePath) {
    const auto normalized = Vfs::normalizePath(rawPath);
    if (!normalized || *normalized == "/") {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Invalid archive entry path"));
    }
    std::error_code ec;
    if (!fs::is_regular_file(filePath, ec) || ec) {
        return std::unexpected(make_error(ErrorCode::NotFound, "Archive source file does not exist: " + filePath.string()));
    }
    const std::string relPath = toRelPath(*normalized);
    if (!m_seenPaths.emplace(relPath, true).second) {
        return std::unexpected(make_error(ErrorCode::AlreadyExists, "Duplicate archive entry path: " + relPath));
    }

    PendingEntry pending{};
    pending.relPath = relPath;
    pending.fromFile = true;
    pending.sourceFile = filePath;
    m_entries.push_back(std::move(pending));
    return {};
}

VoidResult ArchiveWriter::writeToFile(const fs::path& outputPath) const {
    if (outputPath.empty()) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Archive output path must not be empty"));
    }

    std::vector<const PendingEntry*> sorted;
    sorted.reserve(m_entries.size());
    for (const auto& e : m_entries) {
        sorted.push_back(&e);
    }
    std::sort(sorted.begin(), sorted.end(), [](const PendingEntry* a, const PendingEntry* b) { return a->relPath < b->relPath; });

    std::error_code ec;
    const fs::path parent = outputPath.parent_path();
    if (!parent.empty()) {
        fs::create_directories(parent, ec);
        if (ec) {
            return std::unexpected(make_error(ErrorCode::IoFailed, "Failed to create archive output directory"));
        }
    }

    const std::uint64_t seq = gArchiveTempSeq.fetch_add(1, std::memory_order_relaxed);
    std::ostringstream tmpName;
    tmpName << outputPath.filename().string() << "." << std::this_thread::get_id() << "." << seq << ".tmp";
    const fs::path tmpPath = parent / tmpName.str();

    auto cleanupTmp = [&]() {
        std::error_code rmEc;
        fs::remove(tmpPath, rmEc);
    };

    std::ofstream out(tmpPath, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        return std::unexpected(make_error(ErrorCode::IoFailed, "Failed to open temporary archive file"));
    }

    // Reserve header bytes at offset 0 (written once TOC/StringTable offsets are finalized).
    if (const auto res = writeZeros(out, kArchiveHeaderSize); !res) {
        out.close();
        cleanupTmp();
        return res;
    }

    std::uint64_t cursor = kArchiveHeaderSize;
    std::vector<ArchiveEntry> tocEntries;
    tocEntries.reserve(sorted.size());
    std::vector<std::byte> stringTable;

    std::vector<std::byte> readBuf(64 * 1024);

    for (const PendingEntry* pending : sorted) {
        const std::uint64_t aligned = alignUp(cursor, kArchiveAlignment);
        if (aligned > cursor) {
            if (const auto res = writeZeros(out, aligned - cursor); !res) {
                out.close();
                cleanupTmp();
                return res;
            }
            cursor = aligned;
        }

        ArchiveEntry entry{};
        entry.pathHash = internal::fnv1a64(pending->relPath);
        entry.dataOffset = cursor;
        entry.pathOffset = static_cast<std::uint32_t>(stringTable.size());
        entry.pathLength = static_cast<std::uint32_t>(pending->relPath.size());
        entry.compressionCodec = kArchiveCodecNone;
        entry.flags = 0;

        const auto pathBytes = std::as_bytes(std::span{pending->relPath.data(), pending->relPath.size()});
        stringTable.insert(stringTable.end(), pathBytes.begin(), pathBytes.end());

        std::uint32_t crcState = 0xFFFFFFFFu;
        std::uint64_t payloadSize = 0;

        if (!pending->fromFile) {
            const std::span<const std::byte> data = pending->memoryData;
            if (!data.empty()) {
                out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
                if (!out) {
                    out.close();
                    cleanupTmp();
                    return std::unexpected(make_error(ErrorCode::IoFailed, "Failed writing archive payload"));
                }
                crcState = internal::crc32Update(crcState, data);
                payloadSize = data.size();
            }
        } else {
            std::ifstream in(pending->sourceFile, std::ios::binary);
            if (!in.is_open()) {
                out.close();
                cleanupTmp();
                return std::unexpected(make_error(ErrorCode::IoFailed, "Failed opening source file: " + pending->sourceFile.string()));
            }
            while (in) {
                in.read(reinterpret_cast<char*>(readBuf.data()), static_cast<std::streamsize>(readBuf.size()));
                const std::streamsize got = in.gcount();
                if (got > 0) {
                    const std::size_t n = static_cast<std::size_t>(got);
                    out.write(reinterpret_cast<const char*>(readBuf.data()), got);
                    if (!out) {
                        out.close();
                        cleanupTmp();
                        return std::unexpected(make_error(ErrorCode::IoFailed, "Failed writing archive payload"));
                    }
                    crcState = internal::crc32Update(crcState, std::span<const std::byte>(readBuf.data(), n));
                    payloadSize += n;
                }
            }
            if (in.bad()) {
                out.close();
                cleanupTmp();
                return std::unexpected(make_error(ErrorCode::IoFailed, "Error reading source file: " + pending->sourceFile.string()));
            }
        }

        entry.storedSize = payloadSize;
        entry.uncompressedSize = payloadSize;
        entry.crc32 = internal::crc32Finalize(crcState);
        cursor += payloadSize;
        tocEntries.push_back(entry);
    }

    const std::uint64_t tocOffset = alignUp(cursor, kArchiveAlignment);
    if (tocOffset > cursor) {
        if (const auto res = writeZeros(out, tocOffset - cursor); !res) {
            out.close();
            cleanupTmp();
            return res;
        }
        cursor = tocOffset;
    }

    std::vector<std::byte> tocBytes(tocEntries.size() * kArchiveEntrySize);
    for (std::size_t i = 0; i < tocEntries.size(); ++i) {
        serializeEntry(tocEntries[i], std::span<std::byte, kArchiveEntrySize>(tocBytes.data() + i * kArchiveEntrySize, kArchiveEntrySize));
    }

    const std::uint64_t stringTableOffset = tocOffset + tocBytes.size();
    std::uint32_t tocCrc = 0;
    if (!tocEntries.empty()) {
        std::uint32_t st = 0xFFFFFFFFu;
        st = internal::crc32Update(st, tocBytes);
        st = internal::crc32Update(st, stringTable);
        tocCrc = internal::crc32Finalize(st);
    }

    if (!tocBytes.empty()) {
        out.write(reinterpret_cast<const char*>(tocBytes.data()), static_cast<std::streamsize>(tocBytes.size()));
    }
    if (!stringTable.empty()) {
        out.write(reinterpret_cast<const char*>(stringTable.data()), static_cast<std::streamsize>(stringTable.size()));
    }
    if (!out) {
        out.close();
        cleanupTmp();
        return std::unexpected(make_error(ErrorCode::IoFailed, "Failed writing archive TOC or StringTable"));
    }

    ArchiveHeader header{};
    header.tocOffset = tocOffset;
    header.tocSize = tocBytes.size();
    header.stringTableOffset = stringTableOffset;
    header.stringTableSize = stringTable.size();
    header.entryCount = static_cast<std::uint32_t>(tocEntries.size());
    header.tocCrc32 = tocCrc;

    std::array<std::byte, kArchiveHeaderSize> headerBytes{};
    serializeHeader(header, headerBytes);

    out.seekp(0, std::ios::beg);
    out.write(reinterpret_cast<const char*>(headerBytes.data()), static_cast<std::streamsize>(headerBytes.size()));
    out.flush();
    if (!out) {
        out.close();
        cleanupTmp();
        return std::unexpected(make_error(ErrorCode::IoFailed, "Failed writing archive header"));
    }
    out.close();

#ifdef _WIN32
    if (!MoveFileExW(tmpPath.c_str(), outputPath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        cleanupTmp();
        return std::unexpected(make_error(ErrorCode::IoFailed, "MoveFileExW failed committing archive file"));
    }
#else
    if (::rename(tmpPath.c_str(), outputPath.c_str()) != 0) {
        cleanupTmp();
        return std::unexpected(make_error(ErrorCode::IoFailed, "rename failed committing archive file"));
    }
#endif

    return {};
}

} // namespace knot
