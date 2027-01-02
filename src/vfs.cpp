#include <knot/vfs.h>

#include <knot/archive.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>

#include "scene_asset_path.h"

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
#include <fcntl.h>
#include <unistd.h>
#endif

namespace knot {

namespace {

namespace fs = std::filesystem;

std::atomic<std::uint64_t> gTempFileSeq{1};

std::uint64_t currentProcessId() noexcept {
#ifdef _WIN32
    return static_cast<std::uint64_t>(_getpid());
#else
    return static_cast<std::uint64_t>(::getpid());
#endif
}

std::string currentThreadTag() {
    std::ostringstream oss;
    oss << std::this_thread::get_id();
    return oss.str();
}

std::uint64_t fileTimeToUnixSec(const fs::file_time_type& ftime) noexcept {
    const auto sysNow = std::chrono::system_clock::now();
    const auto fileNow = fs::file_time_type::clock::now();
    const auto sysTime = std::chrono::time_point_cast<std::chrono::seconds>(sysNow + (ftime - fileNow));
    const auto sec = sysTime.time_since_epoch().count();
    return sec > 0 ? static_cast<std::uint64_t>(sec) : 0;
}

bool matchMountPoint(std::string_view normalizedPath, std::string_view mountPoint, std::string& outRelPath) {
    if (mountPoint == "/") {
        outRelPath = (normalizedPath == "/") ? std::string{} : std::string(normalizedPath.substr(1));
        return true;
    }

    if (normalizedPath == mountPoint) {
        outRelPath.clear();
        return true;
    }

    if (normalizedPath.size() > mountPoint.size() && normalizedPath.starts_with(mountPoint) && normalizedPath[mountPoint.size()] == '/') {
        outRelPath = std::string(normalizedPath.substr(mountPoint.size() + 1));
        return true;
    }

    return false;
}

bool isDriveLetterPrefix(std::string_view path) noexcept {
    return path.size() >= 2 && std::isalpha(static_cast<unsigned char>(path[0])) != 0 && path[1] == ':';
}

bool isUncPrefix(std::string_view rawPath) noexcept {
    return rawPath.size() >= 2 && ((rawPath[0] == '\\' && rawPath[1] == '\\') || (rawPath[0] == '/' && rawPath[1] == '/'));
}

Result<fs::path> resolveLocalPath(const fs::path& rootDir, std::string_view relPath, bool allowRoot, bool requireRegularFile) {
    if (relPath.find('\0') != std::string_view::npos) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "VFS relative path contains NUL byte"));
    }

    std::error_code ec;
    const fs::path rootCanon = fs::weakly_canonical(rootDir, ec);
    if (ec || rootCanon.empty()) {
        return std::unexpected(make_error(ErrorCode::IoFailed, "Failed to resolve VFS local root directory"));
    }

    if (relPath.empty()) {
        if (!allowRoot) {
            return std::unexpected(make_error(ErrorCode::InvalidArgument, "Empty relative path is not allowed"));
        }
        return rootCanon;
    }

    const auto contained = resolveContained(std::string(relPath), rootCanon, rootCanon, requireRegularFile);
    if (!contained) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Path escapes VFS local root or is invalid"));
    }
    return *contained;
}

VoidResult writeTempFileAndCommit(const fs::path& finalPath, std::span<const std::byte> data) {
    std::error_code ec;
    const fs::path parent = finalPath.parent_path();
    if (!parent.empty()) {
        fs::create_directories(parent, ec);
        if (ec) {
            return std::unexpected(make_error(ErrorCode::IoFailed, "Failed to create parent directory: " + ec.message()));
        }
    }

    const std::uint64_t seq = gTempFileSeq.fetch_add(1, std::memory_order_relaxed);
    const std::string tmpName =
        finalPath.filename().string() + "." + std::to_string(currentProcessId()) + "." + currentThreadTag() + "." + std::to_string(seq) + ".tmp";
    const fs::path tmpPath = parent / tmpName;

    auto cleanupTmp = [&]() {
        std::error_code rmEc;
        fs::remove(tmpPath, rmEc);
    };

#ifdef _WIN32
    HANDLE handle = CreateFileW(tmpPath.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, CREATE_NEW,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return std::unexpected(make_error(ErrorCode::IoFailed, "Failed to create temporary file for atomic write"));
    }

    std::size_t writtenTotal = 0;
    while (writtenTotal < data.size()) {
        const std::size_t remaining = data.size() - writtenTotal;
        const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(remaining, static_cast<std::size_t>(1u << 24u)));
        DWORD written = 0;
        if (!WriteFile(handle, data.data() + writtenTotal, chunk, &written, nullptr) || written == 0) {
            CloseHandle(handle);
            cleanupTmp();
            return std::unexpected(make_error(ErrorCode::IoFailed, "Failed while writing temporary file"));
        }
        writtenTotal += written;
    }

    if (!FlushFileBuffers(handle)) {
        CloseHandle(handle);
        cleanupTmp();
        return std::unexpected(make_error(ErrorCode::IoFailed, "FlushFileBuffers failed during atomic write"));
    }
    CloseHandle(handle);

    if (!MoveFileExW(tmpPath.c_str(), finalPath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        cleanupTmp();
        return std::unexpected(make_error(ErrorCode::IoFailed, "MoveFileExW failed during atomic write"));
    }
    return {};
#else
    const int fd = ::open(tmpPath.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (fd < 0) {
        return std::unexpected(make_error(ErrorCode::IoFailed, "Failed to create temporary file for atomic write"));
    }

    std::size_t writtenTotal = 0;
    while (writtenTotal < data.size()) {
        const ssize_t n = ::write(fd, data.data() + writtenTotal, data.size() - writtenTotal);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            ::close(fd);
            cleanupTmp();
            return std::unexpected(make_error(ErrorCode::IoFailed, "Failed while writing temporary file"));
        }
        writtenTotal += static_cast<std::size_t>(n);
    }

    if (::fsync(fd) != 0) {
        ::close(fd);
        cleanupTmp();
        return std::unexpected(make_error(ErrorCode::IoFailed, "fsync failed during atomic write"));
    }

    if (::close(fd) != 0) {
        cleanupTmp();
        return std::unexpected(make_error(ErrorCode::IoFailed, "close failed during atomic write"));
    }

    if (::rename(tmpPath.c_str(), finalPath.c_str()) != 0) {
        cleanupTmp();
        return std::unexpected(make_error(ErrorCode::IoFailed, "rename failed during atomic write"));
    }
    return {};
#endif
}

class LocalFileReadStream final : public IVfsReadStream {
public:
#ifdef _WIN32
    LocalFileReadStream(HANDLE handle, std::uint64_t size) : m_handle(handle), m_size(size) {
    }
    ~LocalFileReadStream() override {
        if (m_handle != INVALID_HANDLE_VALUE) {
            CloseHandle(m_handle);
        }
    }

    Result<std::size_t> read(std::span<std::byte> dst) override {
        if (dst.empty()) {
            return std::size_t{0};
        }
        std::size_t total = 0;
        while (total < dst.size()) {
            const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(dst.size() - total, static_cast<std::size_t>(1u << 24u)));
            DWORD bytesRead = 0;
            if (!ReadFile(m_handle, dst.data() + total, chunk, &bytesRead, nullptr)) {
                return std::unexpected(make_error(ErrorCode::IoFailed, "ReadFile failed on local VFS stream"));
            }
            if (bytesRead == 0) {
                break;
            }
            total += bytesRead;
            m_pos += bytesRead;
        }
        return total;
    }

    VoidResult seek(std::uint64_t offset) override {
        if (offset > m_size) {
            return std::unexpected(make_error(ErrorCode::InvalidArgument, "Seek offset exceeds file size"));
        }
        LARGE_INTEGER dist{};
        dist.QuadPart = static_cast<LONGLONG>(offset);
        if (!SetFilePointerEx(m_handle, dist, nullptr, FILE_BEGIN)) {
            return std::unexpected(make_error(ErrorCode::IoFailed, "SetFilePointerEx failed on local VFS stream"));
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
    std::uint64_t m_size = 0;
    std::uint64_t m_pos = 0;
#else
    LocalFileReadStream(std::ifstream stream, std::uint64_t size) : m_stream(std::move(stream)), m_size(size) {
    }

    Result<std::size_t> read(std::span<std::byte> dst) override {
        if (dst.empty()) {
            return std::size_t{0};
        }
        if (m_pos >= m_size) {
            return std::size_t{0};
        }
        m_stream.read(reinterpret_cast<char*>(dst.data()), static_cast<std::streamsize>(dst.size()));
        const auto got = m_stream.gcount();
        if (got < 0) {
            return std::unexpected(make_error(ErrorCode::IoFailed, "Failed reading from local VFS stream"));
        }
        if (m_stream.bad()) {
            return std::unexpected(make_error(ErrorCode::IoFailed, "I/O error on local VFS stream"));
        }
        if (m_stream.eof()) {
            m_stream.clear();
        }
        m_pos += static_cast<std::uint64_t>(got);
        return static_cast<std::size_t>(got);
    }

    VoidResult seek(std::uint64_t offset) override {
        if (offset > m_size) {
            return std::unexpected(make_error(ErrorCode::InvalidArgument, "Seek offset exceeds file size"));
        }
        m_stream.clear();
        m_stream.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
        if (!m_stream) {
            return std::unexpected(make_error(ErrorCode::IoFailed, "Seek failed on local VFS stream"));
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
    std::ifstream m_stream;
    std::uint64_t m_size = 0;
    std::uint64_t m_pos = 0;
#endif
};

} // namespace

// ============================================================================
// LocalDirBackend
// ============================================================================

LocalDirBackend::LocalDirBackend(fs::path rootDir, VfsAccess access) : m_rootDir(std::move(rootDir)), m_access(access) {
}

Result<std::shared_ptr<LocalDirBackend>> LocalDirBackend::create(const fs::path& rootDir, VfsAccess access) {
    if (rootDir.empty()) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "LocalDirBackend rootDir must not be empty"));
    }

    std::error_code ec;
    const fs::path canonical = fs::weakly_canonical(rootDir, ec);
    if (ec || canonical.empty()) {
        return std::unexpected(make_error(ErrorCode::IoFailed, "Failed to resolve LocalDirBackend rootDir: " + rootDir.string()));
    }

    return std::shared_ptr<LocalDirBackend>(new LocalDirBackend(canonical, access));
}

bool LocalDirBackend::exists(std::string_view relPath) const {
    const auto resolved = resolveLocalPath(m_rootDir, relPath, true, false);
    if (!resolved) {
        return false;
    }
    std::error_code ec;
    return fs::exists(*resolved, ec) && !ec;
}

Result<VfsStat> LocalDirBackend::stat(std::string_view relPath) const {
    const auto resolved = resolveLocalPath(m_rootDir, relPath, true, false);
    if (!resolved) {
        return std::unexpected(resolved.error());
    }

    std::error_code ec;
    const fs::file_status st = fs::status(*resolved, ec);
    if (ec || !fs::exists(st)) {
        return std::unexpected(make_error(ErrorCode::NotFound, "VFS entry not found: " + std::string(relPath)));
    }

    VfsStat result{};
    result.isDirectory = fs::is_directory(st);
    result.readOnly = isReadOnly();
    result.backendKind = VfsBackendKind::LocalDirectory;
    result.contentCrc32 = std::nullopt;

    if (!result.isDirectory) {
        const auto sz = fs::file_size(*resolved, ec);
        if (ec) {
            return std::unexpected(make_error(ErrorCode::IoFailed, "Failed to query file size"));
        }
        result.size = static_cast<std::uint64_t>(sz);
    }

    const auto mtime = fs::last_write_time(*resolved, ec);
    if (!ec) {
        result.mtimeUnixSec = fileTimeToUnixSec(mtime);
    }

    return result;
}

Result<std::vector<std::string>> LocalDirBackend::list(std::string_view relDir) const {
    const auto resolved = resolveLocalPath(m_rootDir, relDir, true, false);
    if (!resolved) {
        return std::unexpected(resolved.error());
    }

    std::error_code ec;
    if (!fs::exists(*resolved, ec) || ec) {
        return std::unexpected(make_error(ErrorCode::NotFound, "VFS directory not found: " + std::string(relDir)));
    }
    if (!fs::is_directory(*resolved, ec) || ec) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "VFS path is not a directory"));
    }

    std::vector<std::string> entries;
    for (fs::directory_iterator it(*resolved, fs::directory_options::skip_permission_denied, ec); it != fs::directory_iterator(); it.increment(ec)) {
        if (ec) {
            break;
        }
        entries.push_back(it->path().filename().string());
    }
    std::sort(entries.begin(), entries.end());
    return entries;
}

Result<std::unique_ptr<IVfsReadStream>> LocalDirBackend::openRead(std::string_view relPath) const {
    const auto resolved = resolveLocalPath(m_rootDir, relPath, false, true);
    if (!resolved) {
        if (resolved.error().code == ErrorCode::InvalidArgument) {
            // Distinguish missing file from escaping path.
            const auto lax = resolveLocalPath(m_rootDir, relPath, false, false);
            if (lax) {
                std::error_code ec;
                if (!fs::exists(*lax, ec)) {
                    return std::unexpected(make_error(ErrorCode::NotFound, "VFS file not found: " + std::string(relPath)));
                }
            }
        }
        return std::unexpected(resolved.error());
    }

    std::error_code ec;
    const auto fileSize = fs::file_size(*resolved, ec);
    if (ec) {
        return std::unexpected(make_error(ErrorCode::IoFailed, "Failed to query local file size"));
    }

#ifdef _WIN32
    HANDLE handle = CreateFileW(resolved->c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return std::unexpected(make_error(ErrorCode::IoFailed, "Failed to open local VFS file"));
    }
    return std::unique_ptr<IVfsReadStream>(std::make_unique<LocalFileReadStream>(handle, static_cast<std::uint64_t>(fileSize)));
#else
    std::ifstream stream(*resolved, std::ios::binary);
    if (!stream.is_open()) {
        return std::unexpected(make_error(ErrorCode::IoFailed, "Failed to open local VFS file"));
    }
    return std::unique_ptr<IVfsReadStream>(std::make_unique<LocalFileReadStream>(std::move(stream), static_cast<std::uint64_t>(fileSize)));
#endif
}

Result<std::vector<std::byte>> LocalDirBackend::readBytes(std::string_view relPath) const {
    auto streamResult = openRead(relPath);
    if (!streamResult) {
        return std::unexpected(streamResult.error());
    }
    auto& stream = *streamResult;
    const std::uint64_t fileSize = stream->size();
    std::vector<std::byte> buffer(static_cast<std::size_t>(fileSize));
    std::size_t offset = 0;
    while (offset < buffer.size()) {
        const auto got = stream->read(std::span<std::byte>(buffer.data() + offset, buffer.size() - offset));
        if (!got) {
            return std::unexpected(got.error());
        }
        if (*got == 0) {
            return std::unexpected(make_error(ErrorCode::IoFailed, "Unexpected EOF reading local VFS file"));
        }
        offset += *got;
    }
    return buffer;
}

VoidResult LocalDirBackend::writeBytesAtomic(std::string_view relPath, std::span<const std::byte> data) {
    if (isReadOnly()) {
        return std::unexpected(make_error(ErrorCode::IoFailed, "Cannot write to ReadOnly VFS backend"));
    }

    const auto resolved = resolveLocalPath(m_rootDir, relPath, false, false);
    if (!resolved) {
        return std::unexpected(resolved.error());
    }

    return writeTempFileAndCommit(*resolved, data);
}

VoidResult LocalDirBackend::remove(std::string_view relPath) {
    if (isReadOnly()) {
        return std::unexpected(make_error(ErrorCode::IoFailed, "Cannot remove from ReadOnly VFS backend"));
    }

    const auto resolved = resolveLocalPath(m_rootDir, relPath, false, false);
    if (!resolved) {
        return std::unexpected(resolved.error());
    }

    std::error_code ec;
    fs::remove(*resolved, ec);
    if (ec) {
        return std::unexpected(make_error(ErrorCode::IoFailed, "Failed to remove VFS entry: " + ec.message()));
    }
    return {};
}

// ============================================================================
// Vfs
// ============================================================================

Vfs& Vfs::get() {
    static Vfs instance;
    return instance;
}

Result<std::string> Vfs::normalizePath(std::string_view rawPath) {
    if (rawPath.empty()) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "VFS path must not be empty"));
    }
    if (rawPath.find('\0') != std::string_view::npos) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "VFS path must not contain NUL byte"));
    }
    if (isUncPrefix(rawPath)) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "UNC paths are not allowed in VFS"));
    }
    if (isDriveLetterPrefix(rawPath)) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "OS drive prefixes are not allowed in VFS"));
    }

    std::string normalized;
    normalized.reserve(rawPath.size() + 1);
    normalized.push_back('/');

    std::size_t i = 0;
    while (i < rawPath.size()) {
        while (i < rawPath.size() && (rawPath[i] == '/' || rawPath[i] == '\\')) {
            ++i;
        }
        if (i >= rawPath.size()) {
            break;
        }
        std::size_t end = i;
        while (end < rawPath.size() && rawPath[end] != '/' && rawPath[end] != '\\') {
            ++end;
        }
        const std::string_view segment = rawPath.substr(i, end - i);
        if (segment == "." || segment == "..") {
            return std::unexpected(make_error(ErrorCode::InvalidArgument, "Relative '.' or '..' segments are not allowed in VFS"));
        }
        if (isDriveLetterPrefix(segment)) {
            return std::unexpected(make_error(ErrorCode::InvalidArgument, "OS drive prefixes are not allowed in VFS"));
        }
        if (normalized.size() > 1) {
            normalized.push_back('/');
        }
        normalized.append(segment);
        i = end;
    }

    return normalized;
}

VoidResult Vfs::mount(std::string mountPoint, std::shared_ptr<IVfsBackend> backend, int priority) {
    if (!backend) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "VFS backend must not be null"));
    }
    const auto normalized = normalizePath(mountPoint);
    if (!normalized) {
        return std::unexpected(normalized.error());
    }

    std::unique_lock lock(m_mutex);
    MountEntry entry{};
    entry.mountPoint = *normalized;
    entry.backend = std::move(backend);
    entry.priority = priority;
    entry.sequence = m_nextSequence++;
    m_mounts.push_back(std::move(entry));

    std::stable_sort(m_mounts.begin(), m_mounts.end(), [](const MountEntry& a, const MountEntry& b) {
        if (a.mountPoint.size() != b.mountPoint.size()) {
            return a.mountPoint.size() > b.mountPoint.size();
        }
        if (a.priority != b.priority) {
            return a.priority > b.priority;
        }
        return a.sequence > b.sequence;
    });

    return {};
}

VoidResult Vfs::unmount(std::string_view mountPoint, const std::shared_ptr<IVfsBackend>& backend) {
    const auto normalized = normalizePath(mountPoint);
    if (!normalized) {
        return std::unexpected(normalized.error());
    }

    std::unique_lock lock(m_mutex);
    const auto oldSize = m_mounts.size();
    std::erase_if(m_mounts, [&](const MountEntry& entry) {
        if (entry.mountPoint != *normalized) {
            return false;
        }
        return !backend || entry.backend == backend;
    });

    if (m_mounts.size() == oldSize) {
        return std::unexpected(make_error(ErrorCode::NotFound, "VFS mount point not found: " + *normalized));
    }
    return {};
}

void Vfs::clearMounts() {
    std::unique_lock lock(m_mutex);
    m_mounts.clear();
}

VoidResult Vfs::mountLocalDir(std::string mountPoint, const fs::path& rootDir, VfsAccess access, int priority) {
    auto backend = LocalDirBackend::create(rootDir, access);
    if (!backend) {
        return std::unexpected(backend.error());
    }
    return mount(std::move(mountPoint), *backend, priority);
}

VoidResult Vfs::mountArchive(std::string mountPoint, const fs::path& archivePath, int priority) {
    auto backend = ArchiveBackend::open(archivePath);
    if (!backend) {
        return std::unexpected(backend.error());
    }
    return mount(std::move(mountPoint), *backend, priority);
}

std::vector<Vfs::ResolvedMount> Vfs::resolveMounts(std::string_view normalizedPath) const {
    std::shared_lock lock(m_mutex);
    std::vector<ResolvedMount> matches;
    for (const auto& entry : m_mounts) {
        std::string relPath;
        if (matchMountPoint(normalizedPath, entry.mountPoint, relPath)) {
            matches.push_back(ResolvedMount{entry.backend, std::move(relPath)});
        }
    }
    return matches;
}

bool Vfs::exists(std::string_view logicalPath) const {
    const auto normalized = normalizePath(logicalPath);
    if (!normalized) {
        return false;
    }
    const auto matches = resolveMounts(*normalized);
    for (const auto& match : matches) {
        if (match.backend->exists(match.relPath)) {
            return true;
        }
    }
    return false;
}

Result<VfsStat> Vfs::stat(std::string_view logicalPath) const {
    const auto normalized = normalizePath(logicalPath);
    if (!normalized) {
        return std::unexpected(normalized.error());
    }
    const auto matches = resolveMounts(*normalized);
    for (const auto& match : matches) {
        auto result = match.backend->stat(match.relPath);
        if (result) {
            return result;
        }
        if (result.error().code != ErrorCode::NotFound) {
            return std::unexpected(result.error());
        }
    }
    return std::unexpected(make_error(ErrorCode::NotFound, "VFS entry not found: " + *normalized));
}

Result<std::vector<std::string>> Vfs::list(std::string_view logicalDir) const {
    const auto normalized = normalizePath(logicalDir);
    if (!normalized) {
        return std::unexpected(normalized.error());
    }
    const auto matches = resolveMounts(*normalized);
    std::set<std::string> merged;
    bool foundAny = false;
    std::optional<Error> lastError;

    for (const auto& match : matches) {
        auto result = match.backend->list(match.relPath);
        if (result) {
            foundAny = true;
            for (auto& name : *result) {
                merged.insert(std::move(name));
            }
        } else if (result.error().code != ErrorCode::NotFound) {
            lastError = result.error();
        }
    }

    if (!foundAny) {
        if (lastError) {
            return std::unexpected(*lastError);
        }
        return std::unexpected(make_error(ErrorCode::NotFound, "VFS directory not found: " + *normalized));
    }

    return std::vector<std::string>(merged.begin(), merged.end());
}

Result<std::vector<std::byte>> Vfs::readBytes(std::string_view logicalPath) const {
    const auto normalized = normalizePath(logicalPath);
    if (!normalized) {
        return std::unexpected(normalized.error());
    }
    const auto matches = resolveMounts(*normalized);
    for (const auto& match : matches) {
        auto result = match.backend->readBytes(match.relPath);
        if (result) {
            return result;
        }
        if (result.error().code != ErrorCode::NotFound) {
            return std::unexpected(result.error());
        }
    }
    return std::unexpected(make_error(ErrorCode::NotFound, "VFS file not found: " + *normalized));
}

Result<std::string> Vfs::readText(std::string_view logicalPath) const {
    auto bytes = readBytes(logicalPath);
    if (!bytes) {
        return std::unexpected(bytes.error());
    }
    return std::string(reinterpret_cast<const char*>(bytes->data()), bytes->size());
}

Result<std::unique_ptr<IVfsReadStream>> Vfs::openRead(std::string_view logicalPath) const {
    const auto normalized = normalizePath(logicalPath);
    if (!normalized) {
        return std::unexpected(normalized.error());
    }
    const auto matches = resolveMounts(*normalized);
    for (const auto& match : matches) {
        auto result = match.backend->openRead(match.relPath);
        if (result) {
            return result;
        }
        if (result.error().code != ErrorCode::NotFound) {
            return std::unexpected(result.error());
        }
    }
    return std::unexpected(make_error(ErrorCode::NotFound, "VFS file not found: " + *normalized));
}

VoidResult Vfs::writeBytesAtomic(std::string_view logicalPath, std::span<const std::byte> data) {
    const auto normalized = normalizePath(logicalPath);
    if (!normalized) {
        return std::unexpected(normalized.error());
    }
    const auto matches = resolveMounts(*normalized);
    for (const auto& match : matches) {
        if (!match.backend->isReadOnly()) {
            return match.backend->writeBytesAtomic(match.relPath, data);
        }
    }
    return std::unexpected(make_error(ErrorCode::IoFailed, "No writable VFS mount for path: " + *normalized));
}

VoidResult Vfs::remove(std::string_view logicalPath) {
    const auto normalized = normalizePath(logicalPath);
    if (!normalized) {
        return std::unexpected(normalized.error());
    }
    const auto matches = resolveMounts(*normalized);
    for (const auto& match : matches) {
        if (!match.backend->isReadOnly()) {
            return match.backend->remove(match.relPath);
        }
    }
    return std::unexpected(make_error(ErrorCode::IoFailed, "No writable VFS mount for path: " + *normalized));
}

} // namespace knot
