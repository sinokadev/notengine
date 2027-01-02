#include <array>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

#include <knot/archive.h>
#include <knot/error.h>
#include <knot/sh_probe_grid.h>
#include <knot/utility/bake_cache.h>
#include <knot/vfs.h>

namespace {

namespace fs = std::filesystem;

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

bool approxEq(float a, float b, float eps = 0.02f) {
    return std::fabs(a - b) <= eps;
}

bool approxVec3(const glm::vec3& a, const glm::vec3& b, float eps = 0.02f) {
    return approxEq(a.x, b.x, eps) && approxEq(a.y, b.y, eps) && approxEq(a.z, b.z, eps);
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
        // 1. Constant radiance cubemap -> Lambertian irradiance equals constant radiance.
        {
            constexpr int kSize = 8;
            const glm::vec3 constantRad(0.8f, 0.5f, 0.25f);
            std::array<std::vector<glm::vec3>, 6> faceData;
            std::array<std::span<const glm::vec3>, 6> faceSpans;
            for (int f = 0; f < 6; ++f) {
                faceData[f].assign(static_cast<std::size_t>(kSize * kSize), constantRad);
                faceSpans[f] = faceData[f];
            }
            float backFaceRatio = -1.0f;
            const auto sh = projectCubemapToShL2(faceSpans, kSize, &backFaceRatio);
            require(approxEq(backFaceRatio, 0.0f, 1e-5f), "constant cubemap backFaceRatio must be 0");

            const glm::vec3 irrUp = evaluateShIrradiance(sh, glm::vec3(0.0f, 1.0f, 0.0f));
            const glm::vec3 irrSide = evaluateShIrradiance(sh, glm::vec3(1.0f, 0.0f, 0.0f));
            require(approxVec3(irrUp, constantRad, 0.03f), "uniform SH irradiance (+Y) should match input radiance");
            require(approxVec3(irrSide, constantRad, 0.03f), "uniform SH irradiance (+X) should match input radiance");
        }

        // 2. Directional cubemap (+Y bright, -Y dark) & dead-probe ratio detection.
        {
            constexpr int kSize = 8;
            std::array<std::vector<glm::vec3>, 6> faceData;
            std::array<std::span<const glm::vec3>, 6> faceSpans;
            for (int f = 0; f < 6; ++f) {
                const glm::vec3 color = (f == 2) ? glm::vec3(2.0f, 2.0f, 2.0f) : glm::vec3(0.1f, 0.1f, 0.1f);
                faceData[f].assign(static_cast<std::size_t>(kSize * kSize), color);
                faceSpans[f] = faceData[f];
            }
            // Mark half of -Y face invalid to check backFaceRatio reporting.
            for (int i = 0; i < (kSize * kSize) / 2; ++i) {
                faceData[3][static_cast<std::size_t>(i)] = glm::vec3(-1.0f);
            }
            float backFaceRatio = 0.0f;
            const auto sh = projectCubemapToShL2(faceSpans, kSize, &backFaceRatio);
            require(backFaceRatio > 0.05f && backFaceRatio < 0.12f, "backFaceRatio should reflect invalid texels");
            const glm::vec3 irrUp = evaluateShIrradiance(sh, glm::vec3(0.0f, 1.0f, 0.0f));
            const glm::vec3 irrDown = evaluateShIrradiance(sh, glm::vec3(0.0f, -1.0f, 0.0f));
            require(irrUp.x > irrDown.x * 2.0f, "+Y hemisphere irradiance must exceed -Y hemisphere irradiance");
        }

        // 3. Grid init, dead-probe 26-neighbor repair, and validity-weighted trilinear sampling.
        ShProbeGridConfig cfg = ShProbeGridConfig::fromSpacing(glm::vec3(0.0f), glm::vec3(10.0f), 5.0f, 16);
        require(cfg.dim == glm::ivec3(3, 3, 3), "fromSpacing(0..10, 5) should yield 3x3x3 grid");

        ShProbeGrid grid;
        require(static_cast<bool>(grid.init(cfg)), "grid.init should succeed");
        const glm::vec3 validColor(0.4f, 0.6f, 0.8f);
        constexpr float kY0 = 0.28209479177387814f;
        for (auto& probe : grid.probes()) {
            probe.sh[0] = validColor / kY0;
            probe.validity = 1.0f;
        }
        // Place a dead probe at the center (1, 1, 1) with zeroed SH.
        const std::size_t centerIdx = grid.probeIndex(1, 1, 1);
        grid.probes()[centerIdx].sh = {};
        grid.probes()[centerIdx].validity = 0.0f;

        const std::size_t repaired = grid.repairDeadProbes();
        require(repaired == 1, "repairDeadProbes should repair exactly 1 dead probe");
        require(grid.probes()[centerIdx].validity == 0.0f, "repaired dead probe keeps validity=0");
        require(approxVec3(evaluateShIrradiance(grid.probes()[centerIdx].sh, glm::vec3(0.0f, 1.0f, 0.0f)), validColor, 0.02f),
                "repaired dead probe should inherit 26-neighbor average");

        float edgeWeightCenter = 0.0f;
        const glm::vec3 sampledCenter = grid.sampleDiffuseGI(glm::vec3(5.0f, 5.0f, 5.0f), glm::vec3(0.0f, 1.0f, 0.0f), &edgeWeightCenter);
        require(approxEq(edgeWeightCenter, 1.0f, 1e-4f), "center edgeWeight must be 1");
        require(approxVec3(sampledCenter, validColor, 0.02f), "center sample should match valid neighbors");

        float edgeWeightOutside = 1.0f;
        grid.sampleDiffuseGI(glm::vec3(-1.0f, 5.0f, 5.0f), glm::vec3(0.0f, 1.0f, 0.0f), &edgeWeightOutside);
        require(edgeWeightOutside == 0.0f, "outside bounds edgeWeight must be 0");

        float edgeWeightFade = 0.0f;
        grid.sampleDiffuseGI(glm::vec3(0.5f, 5.0f, 5.0f), glm::vec3(0.0f, 1.0f, 0.0f), &edgeWeightFade);
        require(approxEq(edgeWeightFade, 0.5f, 1e-3f), "0.5 inside 10% fade band (1.0) should give weight 0.5");

        const auto cell0 = grid.cellIndexForPosition(glm::vec3(1.0f, 1.0f, 1.0f));
        require(cell0 && *cell0 == glm::ivec3(0, 0, 0), "cellIndexForPosition(1,1,1) should be (0,0,0)");
        const auto cell1 = grid.cellIndexForPosition(glm::vec3(6.0f, 2.0f, 9.0f));
        require(cell1 && *cell1 == glm::ivec3(1, 0, 1), "cellIndexForPosition(6,2,9) should be (1,0,1)");
        require(!grid.cellIndexForPosition(glm::vec3(-1.0f, 5.0f, 5.0f)), "cellIndexForPosition outside bounds should return nullopt");

        // 4. BakeCache roundtrip (local -> .notpak read-only archive).
        TempDirGuard tmp("notengine_test_sh_probe_grid");
        const fs::path cacheDir = tmp.path / "cache";
        Vfs devVfs;
        require(static_cast<bool>(devVfs.mountLocalDir("/cache", cacheDir, VfsAccess::ReadWrite, 100)), "mount dev /cache");
        BakeCache devCache(devVfs, "/cache");

        const BakeKey key = ShProbeGrid::computeCacheKey(cfg);
        require(static_cast<bool>(grid.saveToCache(devCache, "bistro", key)), "saveToCache should succeed");

        const auto loaded = ShProbeGrid::loadFromCache(devCache, "bistro", key, cfg.algoVersion);
        require(loaded.has_value(), "loadFromCache should succeed");
        require((*loaded)->config().dim == cfg.dim, "loaded dim must match");
        require((*loaded)->probes().size() == grid.probes().size(), "loaded probe count must match");
        require(approxVec3(evaluateShIrradiance((*loaded)->probes()[0].sh, glm::vec3(0.0f, 1.0f, 0.0f)), validColor, 0.01f),
                "loaded SH coefficients must match");

        // Wrong algoVersion must invalidate with ParseFailed.
        const auto wrongVer = ShProbeGrid::loadFromCache(devCache, "bistro", key, cfg.algoVersion + 1);
        require(!wrongVer && wrongVer.error().code == ErrorCode::ParseFailed, "wrong algoVersion must fail with ParseFailed");

        // Pack into .notpak and verify read-only archive load.
        const fs::path bakesPak = tmp.path / "bakes.notpak";
        {
            const auto logical = devCache.resolveLogicalPath(BakeKind::SHProbeGrid, "bistro", key);
            require(logical.has_value(), "resolveLogicalPath");
            const std::string rel = logical->substr(std::string_view("/cache/").size());
            ArchiveWriter writer;
            require(static_cast<bool>(writer.addFile(rel, cacheDir / rel)), "add nbak to archive");
            require(static_cast<bool>(writer.writeToFile(bakesPak)), "write bakes.notpak");
        }
        Vfs relVfs;
        require(static_cast<bool>(relVfs.mountArchive("/cache", bakesPak, 100)), "mount release /cache");
        BakeCache relCache(relVfs, "/cache");
        const auto relLoaded = ShProbeGrid::loadFromCache(relCache, "bistro", key, cfg.algoVersion);
        require(relLoaded.has_value(), "loadFromCache from read-only .notpak must succeed");
    } catch (const std::exception& error) {
        std::cerr << "[FAIL] " << error.what() << '\n';
        return 1;
    }

    return 0;
}
