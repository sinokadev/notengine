#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <shared_mutex>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <knot/error.h>

namespace knot {

/** @brief Access mode for a VFS backend mount. */
enum class VfsAccess {
    ReadOnly,
    ReadWrite,
};

/** @brief Kind of backing storage behind a VFS backend. */
enum class VfsBackendKind {
    LocalDirectory,
    Archive,
};

/** @brief Metadata returned by VFS stat queries. */
struct VfsStat {
    std::uint64_t size = 0;
    std::uint64_t mtimeUnixSec = 0;            ///< Always 0 for ArchiveBackend to preserve determinism.
    std::optional<std::uint32_t> contentCrc32; ///< TOC CRC32 for ArchiveBackend; nullopt for LocalDirectory.
    bool isDirectory = false;
    bool readOnly = true;
    VfsBackendKind backendKind = VfsBackendKind::LocalDirectory;
};

/** @brief Minimal read-only seekable stream abstraction for VFS backends. */
class IVfsReadStream {
public:
    virtual ~IVfsReadStream() = default;

    /** @brief Reads up to dst.size() bytes and returns the number of bytes actually read. */
    virtual Result<std::size_t> read(std::span<std::byte> dst) = 0;
    /** @brief Seeks to an absolute byte offset within the file. */
    virtual VoidResult seek(std::uint64_t offset) = 0;
    /** @brief Returns the current byte offset within the file. */
    virtual std::uint64_t tell() const = 0;
    /** @brief Returns the total file size in bytes. */
    virtual std::uint64_t size() const = 0;
};

/** @brief Interface implemented by VFS storage backends. */
class IVfsBackend {
public:
    virtual ~IVfsBackend() = default;

    virtual VfsBackendKind kind() const noexcept = 0;
    virtual bool isReadOnly() const noexcept = 0;

    virtual bool exists(std::string_view relPath) const = 0;
    virtual Result<VfsStat> stat(std::string_view relPath) const = 0;
    virtual Result<std::vector<std::string>> list(std::string_view relDir) const = 0;

    virtual Result<std::vector<std::byte>> readBytes(std::string_view relPath) const = 0;
    virtual Result<std::unique_ptr<IVfsReadStream>> openRead(std::string_view relPath) const = 0;

    /** @brief Atomically writes data; ReadOnly backends always return ErrorCode::IoFailed. */
    virtual VoidResult writeBytesAtomic(std::string_view relPath, std::span<const std::byte> data) = 0;
    /** @brief Removes a file; ReadOnly backends always return ErrorCode::IoFailed. */
    virtual VoidResult remove(std::string_view relPath) = 0;
};

/** @brief VFS backend backed by a local OS directory with containment and atomic write guarantees. */
class LocalDirBackend final : public IVfsBackend {
public:
    /** @brief Creates a LocalDirBackend rooted at rootDir. Fails with InvalidArgument if rootDir is empty. */
    static Result<std::shared_ptr<LocalDirBackend>> create(const std::filesystem::path& rootDir, VfsAccess access = VfsAccess::ReadOnly);

    const std::filesystem::path& rootDir() const noexcept {
        return m_rootDir;
    }

    VfsBackendKind kind() const noexcept override {
        return VfsBackendKind::LocalDirectory;
    }
    bool isReadOnly() const noexcept override {
        return m_access == VfsAccess::ReadOnly;
    }

    bool exists(std::string_view relPath) const override;
    Result<VfsStat> stat(std::string_view relPath) const override;
    Result<std::vector<std::string>> list(std::string_view relDir) const override;

    Result<std::vector<std::byte>> readBytes(std::string_view relPath) const override;
    Result<std::unique_ptr<IVfsReadStream>> openRead(std::string_view relPath) const override;

    VoidResult writeBytesAtomic(std::string_view relPath, std::span<const std::byte> data) override;
    VoidResult remove(std::string_view relPath) override;

private:
    LocalDirBackend(std::filesystem::path rootDir, VfsAccess access);

    std::filesystem::path m_rootDir;
    VfsAccess m_access = VfsAccess::ReadOnly;
};

/** @brief Virtual file system supporting prioritized segment-boundary mounts and thread-safe reads. */
class Vfs {
public:
    Vfs() = default;

    /** @brief Returns the process-global singleton VFS instance. */
    static Vfs& get();

    /** @brief Mounts a backend at mountPoint. Higher priority wins; newer mount breaks ties. */
    VoidResult mount(std::string mountPoint, std::shared_ptr<IVfsBackend> backend, int priority = 0);
    /** @brief Unmounts a specific backend (or all backends if backend is null) at mountPoint. */
    VoidResult unmount(std::string_view mountPoint, const std::shared_ptr<IVfsBackend>& backend = nullptr);
    /** @brief Removes all mounts from this VFS instance. */
    void clearMounts();

    /** @brief Convenience helper to mount a local OS directory. */
    VoidResult mountLocalDir(std::string mountPoint, const std::filesystem::path& rootDir, VfsAccess access = VfsAccess::ReadOnly, int priority = 0);
    /** @brief Convenience helper to mount a .notpak archive. */
    VoidResult mountArchive(std::string mountPoint, const std::filesystem::path& archivePath, int priority = 0);

    bool exists(std::string_view logicalPath) const;
    Result<VfsStat> stat(std::string_view logicalPath) const;
    /** @brief Returns sorted, deduplicated direct child entry names under logicalDir. */
    Result<std::vector<std::string>> list(std::string_view logicalDir) const;

    Result<std::vector<std::byte>> readBytes(std::string_view logicalPath) const;
    Result<std::string> readText(std::string_view logicalPath) const;
    Result<std::unique_ptr<IVfsReadStream>> openRead(std::string_view logicalPath) const;

    /** @brief Writes atomically to the highest-priority ReadWrite mount matching logicalPath. */
    VoidResult writeBytesAtomic(std::string_view logicalPath, std::span<const std::byte> data);
    /** @brief Removes from the highest-priority ReadWrite mount matching logicalPath. */
    VoidResult remove(std::string_view logicalPath);

    /**
     * @brief Normalizes a raw logical path into a POSIX absolute path ('/...').
     * Rejects empty paths, NUL bytes, '.' / '..' segments, drive letters, and UNC prefixes.
     */
    static Result<std::string> normalizePath(std::string_view rawPath);

private:
    struct MountEntry {
        std::string mountPoint;
        std::shared_ptr<IVfsBackend> backend;
        int priority = 0;
        std::uint64_t sequence = 0;
    };

    struct ResolvedMount {
        std::shared_ptr<IVfsBackend> backend;
        std::string relPath;
    };

    std::vector<ResolvedMount> resolveMounts(std::string_view normalizedPath) const;

    mutable std::shared_mutex m_mutex;
    std::vector<MountEntry> m_mounts;
    std::uint64_t m_nextSequence = 1;
};

} // namespace knot
