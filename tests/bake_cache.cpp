#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <knot/archive.h>
#include <knot/error.h>
#include <knot/utility/bake_cache.h>
#include <knot/vfs.h>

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

void writeFileRaw(const fs::path& p, std::span<const std::byte> bytes) {
    fs::create_directories(p.parent_path());
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    require(out.is_open(), "writeFileRaw failed");
    if (!bytes.empty()) {
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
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
        TempDirGuard tmp("notengine_test_bake_cache");

        // 1. BakeKeyBuilder framing, float normalization, NaN canonicalization
        {
            BakeKeyBuilder a;
            a.addString("ab", "c");
            BakeKeyBuilder b;
            b.addString("a", "bc");
            const BakeKey ka = a.finish();
            const BakeKey kb = b.finish();
            require(ka != kb, "type/length-prefixed framing must prevent ('ab','c') == ('a','bc')");
            require(ka.toHex().size() == 32, "BakeKey::toHex() must be 32 lowercase hex chars");

            BakeKeyBuilder posZero;
            posZero.addFloat("f", +0.0f);
            BakeKeyBuilder negZero;
            negZero.addFloat("f", -0.0f);
            require(posZero.finish() == negZero.finish(), "-0.0f and +0.0f must produce identical BakeKey");

            BakeKeyBuilder nan1;
            nan1.addFloat("f", std::numeric_limits<float>::quiet_NaN());
            BakeKeyBuilder nan2;
            nan2.addFloat("f", -std::numeric_limits<float>::quiet_NaN());
            require(nan1.finish() == nan2.finish(), "distinct NaN bit patterns must produce identical BakeKey");
        }

        // 2. Roundtrip for SHProbeGrid, Lightmap, ReflectionProbe + label slug validation
        const fs::path assetsDir = tmp.path / "assets";
        const fs::path cacheDir = tmp.path / "cache";
        writeFileRaw(assetsDir / "scene.seno", toBytes("scene_data_v1"));
        writeFileRaw(assetsDir / "env.hdr", toBytes("hdr_data_v1"));

        Vfs devVfs;
        require(static_cast<bool>(devVfs.mountLocalDir("/assets", assetsDir, VfsAccess::ReadOnly, 100)), "mount dev /assets");
        require(static_cast<bool>(devVfs.mountLocalDir("/cache", cacheDir, VfsAccess::ReadWrite, 100)), "mount dev /cache");

        BakeCache devCache(devVfs, "/cache");
        BakeFingerprintCache fpCache;

        BakeKeyBuilder keyBuilder;
        keyBuilder.addString("scene", "bistro").addUint64("samples", 64).addFloat("exposure", 1.0f);
        require(static_cast<bool>(keyBuilder.addVfsFileFingerprint(devVfs, "/assets/scene.seno", &fpCache)), "fingerprint scene.seno");
        require(static_cast<bool>(keyBuilder.addVfsFileFingerprint(devVfs, "/assets/env.hdr", &fpCache)), "fingerprint env.hdr");
        const BakeKey devKey = keyBuilder.finish();

        // Invalid label slugs
        require(!devCache.resolveLogicalPath(BakeKind::Lightmap, "BadUpper", devKey), "uppercase label must fail");
        require(!devCache.resolveLogicalPath(BakeKind::Lightmap, "../escape", devKey), "path label must fail");
        require(!devCache.resolveLogicalPath(BakeKind::Lightmap, "", devKey), "empty label must fail");

        const auto payload = toBytes("baked_probe_payload_bytes");
        for (const BakeKind kind : {BakeKind::SHProbeGrid, BakeKind::Lightmap, BakeKind::ReflectionProbe}) {
            require(static_cast<bool>(devCache.save(kind, "bistro_main", devKey, 7u, payload)), "save bake entry");
            require(devCache.isValid(kind, "bistro_main", devKey, 7u, false), "isValid header check");
            require(devCache.isValid(kind, "bistro_main", devKey, 7u, true), "isValid full payload check");

            const auto loaded = devCache.load(kind, "bistro_main", devKey, 7u);
            require(loaded.has_value(), "load bake entry should succeed");
            require(loaded->data == payload, "loaded payload must match saved payload");
        }

        // 3. NotFound vs ParseFailed distinction & invalidation idempotency
        BakeKey missingKey{.lo = 1, .hi = 2};
        const auto notFound = devCache.load(BakeKind::SHProbeGrid, "bistro_main", missingKey, 7u);
        require(!notFound && notFound.error().code == ErrorCode::NotFound, "missing cache must return NotFound");

        const auto wrongAlgo = devCache.load(BakeKind::SHProbeGrid, "bistro_main", devKey, 8u);
        require(!wrongAlgo && wrongAlgo.error().code == ErrorCode::ParseFailed, "algoVersion mismatch must return ParseFailed");

        // Corrupt last byte of ReflectionProbe file
        const auto rpPath = devCache.resolveLogicalPath(BakeKind::ReflectionProbe, "bistro_main", devKey);
        require(rpPath.has_value(), "resolveLogicalPath");
        const fs::path rpOsPath = cacheDir / rpPath->substr(std::string_view("/cache/").size());
        {
            std::ifstream in(rpOsPath, std::ios::binary | std::ios::ate);
            const auto sz = in.tellg();
            in.seekg(0, std::ios::beg);
            std::vector<std::byte> raw(static_cast<std::size_t>(sz));
            if (!raw.empty()) {
                in.read(reinterpret_cast<char*>(raw.data()), sz);
            }
            raw.back() = static_cast<std::byte>(std::to_integer<unsigned char>(raw.back()) ^ 0xFFu);
            writeFileRaw(rpOsPath, raw);
        }
        const auto corrupted = devCache.load(BakeKind::ReflectionProbe, "bistro_main", devKey, 7u);
        require(!corrupted && corrupted.error().code == ErrorCode::ParseFailed, "corrupted payload CRC must return ParseFailed");
        require(!devCache.isValid(BakeKind::ReflectionProbe, "bistro_main", devKey, 7u, true),
                "isValid(verifyPayload=true) must reject corrupted payload");

        // Idempotent invalidate on missing entry and kind
        require(static_cast<bool>(devCache.invalidate(BakeKind::SHProbeGrid, "bistro_main", missingKey)),
                "invalidate missing entry must be idempotent");
        require(static_cast<bool>(devCache.invalidateKind(BakeKind::Custom)), "invalidateKind missing dir must be idempotent");

        // 4. Thread-safe BakeFingerprintCache concurrent access
        {
            BakeKeyBuilder baselineBuilder;
            require(static_cast<bool>(baselineBuilder.addVfsFileFingerprint(devVfs, "/assets/scene.seno", &fpCache)),
                    "baseline single-file fingerprint");
            const BakeKey baselineKey = baselineBuilder.finish();

            std::atomic<bool> failed{false};
            std::vector<std::thread> threads;
            for (int t = 0; t < 4; ++t) {
                threads.emplace_back([&]() {
                    for (int i = 0; i < 32; ++i) {
                        BakeKeyBuilder kb;
                        if (!kb.addVfsFileFingerprint(devVfs, "/assets/scene.seno", &fpCache)) {
                            failed.store(true);
                            return;
                        }
                        if (kb.finish() != baselineKey) {
                            failed.store(true);
                            return;
                        }
                    }
                });
            }
            for (auto& th : threads) {
                th.join();
            }
            require(!failed.load(), "concurrent BakeFingerprintCache access must succeed");
        }

        // 5. Dev -> Release key equivalence (LocalDirBackend -> ArchiveBackend ReadOnly)
        const fs::path assetsPak = tmp.path / "assets.notpak";
        const fs::path bakesPak = tmp.path / "bakes.notpak";
        {
            ArchiveWriter aw;
            require(static_cast<bool>(aw.addFile("scene.seno", assetsDir / "scene.seno")), "pack scene.seno");
            require(static_cast<bool>(aw.addFile("env.hdr", assetsDir / "env.hdr")), "pack env.hdr");
            require(static_cast<bool>(aw.writeToFile(assetsPak)), "write assets.notpak");

            ArchiveWriter bw;
            const auto shPath = devCache.resolveLogicalPath(BakeKind::SHProbeGrid, "bistro_main", devKey);
            require(shPath.has_value(), "resolve shPath");
            const std::string rel = shPath->substr(std::string_view("/cache/").size());
            require(static_cast<bool>(bw.addFile(rel, cacheDir / rel)), "pack sh probe cache");
            require(static_cast<bool>(bw.writeToFile(bakesPak)), "write bakes.notpak");
        }

        Vfs relVfs;
        require(static_cast<bool>(relVfs.mountArchive("/assets", assetsPak, 100)), "mount release /assets");
        require(static_cast<bool>(relVfs.mountArchive("/cache", bakesPak, 100)), "mount release /cache");
        BakeCache relCache(relVfs, "/cache");

        BakeKeyBuilder relKeyBuilder;
        relKeyBuilder.addString("scene", "bistro").addUint64("samples", 64).addFloat("exposure", 1.0f);
        require(static_cast<bool>(relKeyBuilder.addVfsFileFingerprint(relVfs, "/assets/scene.seno")), "fingerprint archive scene.seno");
        require(static_cast<bool>(relKeyBuilder.addVfsFileFingerprint(relVfs, "/assets/env.hdr")), "fingerprint archive env.hdr");
        const BakeKey relKey = relKeyBuilder.finish();

        require(relKey == devKey, "ArchiveBackend BakeKey must match LocalDirBackend BakeKey 100%");
        const auto relLoaded = relCache.load(BakeKind::SHProbeGrid, "bistro_main", relKey, 7u);
        require(relLoaded && relLoaded->data == payload, "release archive cache hit must succeed");

        const auto roSave = relCache.save(BakeKind::SHProbeGrid, "bistro_main", relKey, 7u, payload);
        require(!roSave && roSave.error().code == ErrorCode::IoFailed, "save on ReadOnly archive must fail IoFailed");
        const auto roInv = relCache.invalidate(BakeKind::SHProbeGrid, "bistro_main", relKey);
        require(!roInv && roInv.error().code == ErrorCode::IoFailed, "invalidate on ReadOnly archive must fail IoFailed");
        const auto roInvKind = relCache.invalidateKind(BakeKind::Custom);
        require(!roInvKind && roInvKind.error().code == ErrorCode::IoFailed, "invalidateKind on ReadOnly archive must fail IoFailed");
    } catch (const std::exception& error) {
        std::cerr << "[FAIL] " << error.what() << '\n';
        return 1;
    }

    return 0;
}
