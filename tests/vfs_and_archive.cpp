#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <knot/archive.h>
#include <knot/error.h>
#include <knot/vfs.h>

#include "../src/hash_utils.h"

namespace {

namespace fs = std::filesystem;

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

std::vector<std::byte> toBytes(std::string_view s) {
    std::vector<std::byte> out(s.size());
    if (!s.empty()) {
        std::memcpy(out.data(), s.data(), s.size());
    }
    return out;
}

std::string toString(std::span<const std::byte> b) {
    return std::string(reinterpret_cast<const char*>(b.data()), b.size());
}

std::vector<std::byte> readFileRaw(const fs::path& p) {
    std::ifstream in(p, std::ios::binary | std::ios::ate);
    require(in.is_open(), "readFileRaw failed to open file");
    const auto sz = in.tellg();
    in.seekg(0, std::ios::beg);
    std::vector<std::byte> out(static_cast<std::size_t>(sz));
    if (!out.empty()) {
        in.read(reinterpret_cast<char*>(out.data()), sz);
    }
    return out;
}

void writeFileRaw(const fs::path& p, std::span<const std::byte> bytes) {
    fs::create_directories(p.parent_path());
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    require(out.is_open(), "writeFileRaw failed to open file");
    if (!bytes.empty()) {
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
    require(static_cast<bool>(out), "writeFileRaw failed writing");
}

// Builds a synthetic .notpak file whose StringTable contains a raw (unvalidated) path for Zip Slip testing.
void writeMalformedPathArchive(const fs::path& outPath, std::string_view badPath) {
    using namespace knot;
    const std::string payload = "evil";
    const std::uint64_t dataOffset = kArchiveHeaderSize;
    const std::uint64_t tocOffset = 80; // aligned to 16 after 64+4=68
    const std::uint64_t strOffset = tocOffset + kArchiveEntrySize;

    std::vector<std::byte> file(strOffset + badPath.size(), std::byte{0});
    std::memcpy(file.data() + dataOffset, payload.data(), payload.size());
    std::memcpy(file.data() + strOffset, badPath.data(), badPath.size());

    std::span<std::byte> entrySpan(file.data() + tocOffset, kArchiveEntrySize);
    internal::writeU64LE(entrySpan, 0, internal::fnv1a64(badPath));
    internal::writeU64LE(entrySpan, 8, dataOffset);
    internal::writeU64LE(entrySpan, 16, payload.size());
    internal::writeU64LE(entrySpan, 24, payload.size());
    internal::writeU32LE(entrySpan, 32, 0u);
    internal::writeU32LE(entrySpan, 36, static_cast<std::uint32_t>(badPath.size()));
    internal::writeU32LE(entrySpan, 40, internal::crc32(std::as_bytes(std::span{payload.data(), payload.size()})));
    internal::writeU16LE(entrySpan, 44, kArchiveCodecNone);
    internal::writeU16LE(entrySpan, 46, 0u);

    const std::uint32_t tocCrc = internal::crc32(std::span<const std::byte>(file.data() + tocOffset, kArchiveEntrySize + badPath.size()));

    std::span<std::byte> hdr(file.data(), kArchiveHeaderSize);
    std::memcpy(hdr.data(), kArchiveMagic.data(), 4);
    internal::writeU16LE(hdr, 4, kArchiveVersion);
    internal::writeU16LE(hdr, 6, 0u);
    internal::writeU32LE(hdr, 8, kArchiveHeaderSize);
    internal::writeU32LE(hdr, 12, 1u);
    internal::writeU64LE(hdr, 16, tocOffset);
    internal::writeU64LE(hdr, 24, kArchiveEntrySize);
    internal::writeU64LE(hdr, 32, strOffset);
    internal::writeU64LE(hdr, 40, static_cast<std::uint64_t>(badPath.size()));
    internal::writeU32LE(hdr, 48, tocCrc);
    internal::writeU32LE(hdr, 52, 0u);
    const std::uint32_t hdrCrc = internal::crc32(hdr);
    internal::writeU32LE(hdr, 52, hdrCrc);

    writeFileRaw(outPath, file);
}

struct TempDirGuard {
    fs::path path;
    explicit TempDirGuard(const std::string& name) {
        path = fs::temp_directory_path() / name;
        std::error_code ec;
        fs::remove_all(path, ec);
        fs::create_directories(path);
    }
    ~TempDirGuard() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

} // namespace

int main() {
    using namespace knot;

    try {
        TempDirGuard tmp("notengine_test_vfs_and_archive");

        // 1. Path normalization & rejection
        {
            const auto ok = Vfs::normalizePath("assets\\sub//tex.png/");
            require(ok && *ok == "/assets/sub/tex.png", "normalizePath should normalize slashes and trim trailing /");
            const auto root = Vfs::normalizePath("/");
            require(root && *root == "/", "normalizePath should keep root '/'");

            require(!Vfs::normalizePath(""), "empty path must fail");
            require(!Vfs::normalizePath("/a/../b"), "'..' segment must fail");
            require(!Vfs::normalizePath("/a/./b"), "'.' segment must fail");
            require(!Vfs::normalizePath("C:/windows/system32"), "drive letter path must fail");
            require(!Vfs::normalizePath("\\\\server\\share\\file"), "UNC path must fail");
            std::string withNul = "/assets/a";
            withNul.push_back('\0');
            withNul += "b";
            require(!Vfs::normalizePath(withNul), "NUL byte path must fail");
        }

        // 2. Local directory, segment-boundary mount matching, symlink escape defense
        const fs::path assetsDir = tmp.path / "assets";
        const fs::path assetsOldDir = tmp.path / "assets_old";
        const fs::path cacheDir = tmp.path / "cache";
        const fs::path outsideFile = tmp.path / "secret.txt";
        writeFileRaw(assetsDir / "tex.png", toBytes("local_tex"));
        writeFileRaw(assetsDir / "only_local.txt", toBytes("local_only"));
        writeFileRaw(assetsOldDir / "tex.png", toBytes("old_tex"));
        writeFileRaw(outsideFile, toBytes("secret"));

        std::error_code ec;
        fs::create_symlink(outsideFile, assetsDir / "evil_link.txt", ec);
        const bool symlinkCreated = !ec;

        Vfs vfs;
        require(static_cast<bool>(vfs.mountLocalDir("/assets", assetsDir, VfsAccess::ReadOnly, 100)), "mountLocalDir /assets should succeed");
        require(static_cast<bool>(vfs.mountLocalDir("/assets_old", assetsOldDir, VfsAccess::ReadOnly, 100)),
                "mountLocalDir /assets_old should succeed");
        require(static_cast<bool>(vfs.mountLocalDir("/cache", cacheDir, VfsAccess::ReadWrite, 100)), "mountLocalDir /cache should succeed");

        const auto texText = vfs.readText("/assets/tex.png");
        require(texText && *texText == "local_tex", "segment-boundary mount should serve /assets/tex.png");
        const auto oldText = vfs.readText("/assets_old/tex.png");
        require(oldText && *oldText == "old_tex", "segment-boundary mount should serve /assets_old/tex.png");

        if (symlinkCreated) {
            const auto escaped = vfs.readBytes("/assets/evil_link.txt");
            require(!escaped && escaped.error().code == ErrorCode::InvalidArgument, "symlink escaping mount root must be rejected");
        }

        // ReadOnly write/remove must return IoFailed
        const auto roWrite = vfs.writeBytesAtomic("/assets/new.txt", toBytes("nope"));
        require(!roWrite && roWrite.error().code == ErrorCode::IoFailed, "ReadOnly write must return IoFailed");
        const auto roRemove = vfs.remove("/assets/tex.png");
        require(!roRemove && roRemove.error().code == ErrorCode::IoFailed, "ReadOnly remove must return IoFailed");

        // Atomic write & no .tmp residue
        const auto wRes = vfs.writeBytesAtomic("/cache/item.bin", toBytes("hello_atomic"));
        require(static_cast<bool>(wRes), "atomic write to /cache should succeed");
        const auto rRes = vfs.readText("/cache/item.bin");
        require(rRes && *rRes == "hello_atomic", "read back atomic write mismatch");
        for (const auto& entry : fs::directory_iterator(cacheDir)) {
            require(entry.path().extension() != ".tmp", "no .tmp file should remain after atomic write");
        }

        // 3. ArchiveWriter -> ArchiveBackend roundtrip & deterministic packing
        const fs::path pak1 = tmp.path / "pack1.notpak";
        const fs::path pak2 = tmp.path / "pack2.notpak";
        {
            ArchiveWriter writer1;
            require(static_cast<bool>(writer1.addBytes("z/last.txt", toBytes("last"))), "add z/last.txt");
            require(static_cast<bool>(writer1.addBytes("tex.png", toBytes("archive_tex"))), "add tex.png");
            require(static_cast<bool>(writer1.addBytes("only_pak.txt", toBytes("pak_only"))), "add only_pak.txt");
            const auto dup = writer1.addBytes("tex.png", toBytes("dup"));
            require(!dup && dup.error().code == ErrorCode::AlreadyExists, "duplicate entry must return AlreadyExists");
            require(static_cast<bool>(writer1.writeToFile(pak1)), "write pack1");

            ArchiveWriter writer2;
            require(static_cast<bool>(writer2.addBytes("only_pak.txt", toBytes("pak_only"))), "add only_pak.txt");
            require(static_cast<bool>(writer2.addBytes("tex.png", toBytes("archive_tex"))), "add tex.png");
            require(static_cast<bool>(writer2.addBytes("z/last.txt", toBytes("last"))), "add z/last.txt");
            require(static_cast<bool>(writer2.writeToFile(pak2)), "write pack2");

            require(readFileRaw(pak1) == readFileRaw(pak2), "deterministic packing must produce identical bytes");
        }

        // Empty archive
        {
            const fs::path emptyPak = tmp.path / "empty.notpak";
            ArchiveWriter emptyWriter;
            require(static_cast<bool>(emptyWriter.writeToFile(emptyPak)), "write empty archive");
            auto opened = ArchiveBackend::open(emptyPak);
            require(static_cast<bool>(opened), "open empty archive");
            require((*opened)->entries().empty(), "empty archive must have 0 entries");
            require(static_cast<bool>((*opened)->verifyAllPayloads()), "verify empty archive");
        }

        // Priority mount, list merge/dedupe/sort, stat determinism
        require(static_cast<bool>(vfs.mountArchive("/assets", pak1, 10)), "mountArchive lower priority");
        const auto overridden = vfs.readText("/assets/tex.png");
        require(overridden && *overridden == "local_tex", "higher-priority local should override archive");
        const auto fromPak = vfs.readText("/assets/only_pak.txt");
        require(fromPak && *fromPak == "pak_only", "missing local should fall back to archive");

        const auto pakStat = vfs.stat("/assets/only_pak.txt");
        require(pakStat && pakStat->mtimeUnixSec == 0, "ArchiveBackend stat mtimeUnixSec must be 0");
        require(pakStat && pakStat->contentCrc32.has_value(), "ArchiveBackend stat must expose contentCrc32");

        const auto mergedList = vfs.list("/assets");
        require(mergedList.has_value(), "list(/assets) should succeed");
        const std::size_t texCount = std::count(mergedList->begin(), mergedList->end(), std::string("tex.png"));
        require(texCount == 1, "list() must deduplicate entries across backends");
        require(std::is_sorted(mergedList->begin(), mergedList->end()), "list() must be sorted");

        // remove() on ReadWrite mount re-exposes lower archive
        {
            Vfs overlayVfs;
            require(static_cast<bool>(overlayVfs.mountArchive("/data", pak1, 10)), "mount archive /data");
            require(static_cast<bool>(overlayVfs.mountLocalDir("/data", cacheDir, VfsAccess::ReadWrite, 100)), "mount local rw /data");
            require(static_cast<bool>(overlayVfs.writeBytesAtomic("/data/tex.png", toBytes("override"))), "write override");
            require(*overlayVfs.readText("/data/tex.png") == "override", "overlay should win");
            require(static_cast<bool>(overlayVfs.remove("/data/tex.png")), "remove overlay");
            require(*overlayVfs.readText("/data/tex.png") == "archive_tex", "remove() should re-expose lower priority archive entry");
        }

        // Concurrent reads
        {
            std::atomic<bool> failed{false};
            std::vector<std::thread> threads;
            for (int t = 0; t < 4; ++t) {
                threads.emplace_back([&]() {
                    for (int i = 0; i < 64; ++i) {
                        const auto res = vfs.readText("/assets/only_pak.txt");
                        if (!res || *res != "pak_only") {
                            failed.store(true);
                        }
                    }
                });
            }
            for (auto& th : threads) {
                th.join();
            }
            require(!failed.load(), "concurrent archive reads must succeed");
        }

        // 4. Corruption detection
        {
            auto raw = readFileRaw(pak1);
            // Flip byte in magic
            auto badMagic = raw;
            badMagic[0] = std::byte{'X'};
            const fs::path badMagicPath = tmp.path / "bad_magic.notpak";
            writeFileRaw(badMagicPath, badMagic);
            const auto resMagic = ArchiveBackend::open(badMagicPath);
            require(!resMagic && resMagic.error().code == ErrorCode::ParseFailed, "bad magic must fail ParseFailed");

            // Flip byte in payload (offset 64)
            auto badPayload = raw;
            badPayload[64] = static_cast<std::byte>(std::to_integer<unsigned char>(badPayload[64]) ^ 0xFFu);
            const fs::path badPayloadPath = tmp.path / "bad_payload.notpak";
            writeFileRaw(badPayloadPath, badPayload);
            auto openedBad = ArchiveBackend::open(badPayloadPath);
            require(static_cast<bool>(openedBad), "header/TOC intact so open succeeds");
            const auto verifyBad = (*openedBad)->verifyAllPayloads();
            require(!verifyBad && verifyBad.error().code == ErrorCode::ParseFailed, "corrupted payload must fail verifyAllPayloads with ParseFailed");
        }

        // 5. Zip Slip defense in ArchiveBackend::open()
        for (const std::string_view badPath : {std::string_view("../escape.txt"), std::string_view("/abs/escape.txt"),
                                               std::string_view("C:/win/escape.txt"), std::string_view("dir/bad\0name.txt", 16)}) {
            const fs::path slipPath = tmp.path / "zip_slip.notpak";
            writeMalformedPathArchive(slipPath, badPath);
            const auto res = ArchiveBackend::open(slipPath);
            require(!res && res.error().code == ErrorCode::ParseFailed,
                    "ArchiveBackend::open must reject Zip Slip StringTable entry with ParseFailed");
        }
    } catch (const std::exception& error) {
        std::cerr << "[FAIL] " << error.what() << '\n';
        return 1;
    }

    return 0;
}
