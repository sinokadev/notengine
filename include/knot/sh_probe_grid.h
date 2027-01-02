#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include <glm/glm.hpp>

#include <knot/error.h>
#include <knot/utility/bake_cache.h>

namespace knot {

/** @brief Configuration for a uniform 3D L2 Spherical Harmonics probe grid. */
struct ShProbeGridConfig {
    glm::vec3 boundsMin{-1.0f};
    glm::vec3 boundsMax{1.0f};
    glm::ivec3 dim{4, 4, 4};          ///< Probe counts along X, Y, Z (each >= 1).
    int captureResolution = 16;       ///< Per-face HDR cubemap resolution used during baking.
    float deadProbeThreshold = 0.25f; ///< Back-face/invalid hit fraction above which a probe is marked dead.
    std::uint32_t algoVersion = 1;    ///< Payload/algorithm version mixed into BakeCache entries.

    /** @brief Constructs a grid config from world bounds and target spacing. */
    static ShProbeGridConfig fromSpacing(const glm::vec3& boundsMin, const glm::vec3& boundsMax, float spacing, int captureResolution = 16);

    /** @brief Validates bounds, dimensions, and capture parameters. */
    VoidResult validate() const;

    /** @brief Returns total probe count (dim.x * dim.y * dim.z). */
    std::size_t probeCount() const noexcept;

    /** @brief Returns the world-space spacing between adjacent probes along each axis. */
    glm::vec3 spacing() const noexcept;
};

/** @brief Single L2 SH probe storing 9 RGB coefficients (Lambertian pre-convolved) and validity mask. */
struct ShProbe {
    std::array<glm::vec3, 9> sh{}; ///< L0 (1) + L1 (3) + L2 (5) RGB coefficients.
    float validity = 1.0f;         ///< 0.0 = dead probe, 1.0 = valid probe.
};

/** @brief Evaluates the 9 orthonormal real L2 Spherical Harmonics basis functions for a unit direction. */
std::array<float, 9> evaluateShBasisL2(const glm::vec3& dir) noexcept;

/**
 * @brief Projects 6 HDR cubemap faces (+X, -X, +Y, -Y, +Z, -Z) into L2 SH coefficients.
 * Lambertian cosine-lobe convolution is pre-multiplied so evaluateShIrradiance(sh, N) yields diffuse irradiance
 * directly (a constant radiance cubemap L produces irradiance L).
 */
std::array<glm::vec3, 9> projectCubemapToShL2(const std::array<std::span<const glm::vec3>, 6>& faces, int faceSize,
                                              float* outBackFaceRatio = nullptr);

/** @brief Evaluates Lambertian diffuse irradiance from pre-convolved L2 SH coefficients (clamped non-negative). */
glm::vec3 evaluateShIrradiance(const std::array<glm::vec3, 9>& sh, const glm::vec3& normal) noexcept;

/** @brief Uniform 3D SH probe grid supporting CPU evaluation, dead-probe repair, BakeCache I/O, and GL SSBO upload. */
class ShProbeGrid {
public:
    /** @brief SSBO binding slot used by pbr.frag (avoids texture units 0..31 and existing SSBOs 0..3, 10..11). */
    static constexpr std::uint32_t kGpuSsboBinding = 4u;

    ShProbeGrid() = default;
    ~ShProbeGrid();

    ShProbeGrid(const ShProbeGrid&) = delete;
    ShProbeGrid& operator=(const ShProbeGrid&) = delete;
    ShProbeGrid(ShProbeGrid&& other) noexcept;
    ShProbeGrid& operator=(ShProbeGrid&& other) noexcept;

    /** @brief Allocates and initializes a grid from config. Fails with InvalidArgument if config is invalid. */
    VoidResult init(const ShProbeGridConfig& config);

    const ShProbeGridConfig& config() const noexcept {
        return m_config;
    }

    /** @brief Returns flat probe array indexed by (z * dim.y + y) * dim.x + x. */
    std::vector<ShProbe>& probes() noexcept {
        return m_probes;
    }
    const std::vector<ShProbe>& probes() const noexcept {
        return m_probes;
    }

    /** @brief Returns the linear array index for grid coordinates (x, y, z). */
    std::size_t probeIndex(int x, int y, int z) const noexcept;

    /** @brief Returns the world-space position of probe (x, y, z). */
    glm::vec3 probePosition(int x, int y, int z) const noexcept;

    /** @brief Returns the grid cell index (cx, cy, cz) containing worldPos, or std::nullopt if outside bounds. */
    std::optional<glm::ivec3> cellIndexForPosition(const glm::vec3& worldPos) const noexcept;

    /** @brief Draws 3D wireframe lines for the grid and highlights the cell containing cameraPos (requires GL 4.3). */
    void drawDebugGridLines(const glm::mat4& viewProjection, const glm::vec3& cameraPos) const;

    /**
     * @brief Repairs dead probes (validity <= 0) using the average of valid 26-neighbors.
     * Dead probes keep validity = 0 so trilinear weighting ignores them while avoiding black bleeding.
     * @return Number of dead probes repaired.
     */
    std::size_t repairDeadProbes();

    /**
     * @brief Samples diffuse GI at worldPos with surface normal using 8-corner validity-weighted trilinear
     * interpolation. Returns outEdgeWeight in [0, 1] (0 outside bounds, ramping across the outer 10%).
     */
    glm::vec3 sampleDiffuseGI(const glm::vec3& worldPos, const glm::vec3& normal, float* outEdgeWeight = nullptr) const noexcept;

    /** @brief Serializes grid metadata and probe data to explicit Little-Endian bytes for BakeCache storage. */
    std::vector<std::byte> serialize() const;

    /** @brief Deserializes a grid payload produced by serialize(). Returns ParseFailed on corruption/mismatch. */
    static Result<std::shared_ptr<ShProbeGrid>> deserialize(std::span<const std::byte> bytes);

    /** @brief Builds a deterministic BakeKey from config and optional caller inputs (e.g. file fingerprints). */
    static BakeKey computeCacheKey(const ShProbeGridConfig& config, const std::function<void(BakeKeyBuilder&)>& extraInputs = {});

    /** @brief Saves this grid to BakeCache under BakeKind::SHProbeGrid. */
    VoidResult saveToCache(BakeCache& cache, std::string_view label, const BakeKey& key) const;

    /** @brief Loads a grid from BakeCache under BakeKind::SHProbeGrid. */
    static Result<std::shared_ptr<ShProbeGrid>> loadFromCache(const BakeCache& cache, std::string_view label, const BakeKey& key,
                                                              std::uint32_t algoVersion);

    /** @brief Uploads packed SH probe data to an OpenGL 4.3 SSBO. Requires an active GL context. */
    VoidResult uploadToGpu();

    /** @brief Releases the OpenGL SSBO if allocated. */
    void releaseGpu() noexcept;

    bool isGpuReady() const noexcept {
        return m_gpuBuffer != 0u;
    }

    unsigned int getGpuBuffer() const noexcept {
        return m_gpuBuffer;
    }

    float intensity = 1.0f;

private:
    ShProbeGridConfig m_config{};
    std::vector<ShProbe> m_probes;
    unsigned int m_gpuBuffer = 0u;
    bool m_gpuBufferUsesGlfw = false;
};

} // namespace knot
