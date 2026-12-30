#pragma once

#include <memory>

#include <glm/glm.hpp>
#include <knot/error.h>
#include <knot/renderer.h>

namespace knot {
namespace post {

/** @brief Parameters for the built-in mip-chain bloom pass. */
struct BloomOptions {
    /** @brief Luminance threshold above which highlights begin contributing to bloom. */
    float threshold = 1.0f;
    /** @brief Soft-knee transition width around @ref threshold in [0, 1]. */
    float knee = 0.5f;
    /** @brief Blend factor used when mixing the bloom result into linear HDR scene color. */
    float intensity = 0.05f;
    /** @brief Tent-filter sample radius in UV space used during upsampling. */
    float filterRadius = 0.005f;
    /** @brief Number of mip levels to allocate, clamped to [1, 6]. */
    int mipCount = 6;
};

/** @brief Parameters for the built-in FXAA pass. */
struct FxaaOptions {
    /** @brief Scale applied to the neighbourhood luma sum when deriving the edge direction. */
    float lumaThreshold = 0.03125f;
    /** @brief Minimum direction-reduction term that prevents division by zero. */
    float relativeThreshold = 0.0078125f;
    /** @brief Maximum edge-search distance in texels. */
    float edgeThreshold = 8.0f;
};

/** @brief Parameters for the built-in single-pass morphological SMAA pass. */
struct SmaaOptions {
    /** @brief Minimum edge contrast threshold required to trigger smoothing. */
    float edgeThreshold = 0.08f;
    /** @brief Maximum number of texels walked along an edge in each direction, clamped to [1, 32]. */
    int maxSearchSteps = 16;
    /** @brief Divisor applied to local contrast to suppress weak edges in noisy textures. */
    float localContrastAdaptation = 2.0f;
};

/** @brief Parameters for the built-in screen-space god rays pass. */
struct GodRaysOptions {
    /** @brief Length of the radial sampling ray in screen space. */
    float density = 0.9f;
    /** @brief Per-sample attenuation factor. */
    float decay = 0.96f;
    /** @brief Contribution of each accumulated sample. */
    float weight = 0.35f;
    /** @brief Final multiplier applied to the accumulated rays. */
    float exposure = 0.6f;
    /** @brief Minimum luminance a sample must exceed to contribute. */
    float threshold = 0.8f;
};

/** @brief Parameters for the built-in vignette pass. */
struct VignetteOptions {
    /** @brief Mix factor between the source color and @ref color at the vignette edge. */
    float intensity = 1.0f;
    /** @brief Normalized distance from the screen center where the vignette begins. */
    float radius = 0.75f;
    /** @brief Width of the smooth transition after @ref radius. */
    float softness = 0.45f;
    /** @brief Color blended in toward the screen edges. */
    glm::vec3 color{0.0f, 0.0f, 0.0f};
};

/** @brief [Experimental] Parameters for the built-in Depth of Field pass. */
struct DepthOfFieldOptions {
    /** @brief Automatically tracks focus distance at the screen center. */
    bool autoFocus = true;
    /** @brief Exponential adaptation speed when @ref autoFocus is enabled. */
    float autoFocusSpeed = 6.0f;
    /** @brief Manual focus plane distance in world units (used when @ref autoFocus is false). */
    float focusDistance = 12.0f;
    /** @brief Full focus range width around the focus plane in world units. */
    float focusRange = 8.0f;
    /** @brief Maximum circle-of-confusion blur radius in pixels. */
    float maxBlur = 6.0f;
};

/** @brief [Experimental] Parameters for the built-in camera Motion Blur pass. */
struct MotionBlurOptions {
    /** @brief Velocity scale multiplier; clamped to >= 0.0f. */
    float strength = 0.6f;
    /** @brief Number of samples along the velocity vector; clamped to [4, 24]. */
    int samples = 8;
};

/** @brief [Experimental] Parameters for the built-in screen-space Lens Flare pass. */
struct LensFlareOptions {
    /** @brief Additive intensity multiplier; clamped to >= 0.0f. */
    float intensity = 0.25f;
    /** @brief HDR luminance threshold before bright pixels generate flare ghosts. */
    float threshold = 1.4f;
    /** @brief Number of ghost images mirrored across screen center; clamped to [1, 8]. */
    int ghosts = 4;
    /** @brief Spacing between consecutive ghosts along the center axis. */
    float ghostDispersal = 0.35f;
    /** @brief Normalized radius of the circular halo ring. */
    float haloWidth = 0.45f;
};

/** @brief Mip-chain bloom implemented as an owning multi-pass IPostProcessPass.
 *
 * The pass extracts bright highlights, builds and upsamples a mip chain, then
 * composites the result into the linear HDR scene color. Register it with
 * Renderer::addPostProcessPass() at PostProcessStage::PreTonemap, or use
 * enableBloom() for the same behaviour through the high-level API.
 */
class BloomPass final : public IPostProcessPass {
public:
    /** @brief Creates a bloom pass with @p options. */
    explicit BloomPass(const BloomOptions& options = {});
    /** @brief Releases the pass wrapper; call onShutdown() with an active context for GPU cleanup. */
    ~BloomPass() override;

    BloomPass(const BloomPass&) = delete;
    BloomPass& operator=(const BloomPass&) = delete;
    BloomPass(BloomPass&&) = delete;
    BloomPass& operator=(BloomPass&&) = delete;

    /** @brief Rebuilds the pass-owned mip-chain render targets for @p width by @p height. */
    void onResize(int width, int height) override;
    /** @brief Releases the pass-owned render targets. Safe to call repeatedly. */
    void onShutdown() override;
    /** @brief Runs extract, downsample, upsample, and composite into @ref PostProcessContext::targetFBO. */
    VoidResult execute(const PostProcessContext& ctx) override;

    /** @brief Updates the bloom parameters. A changed mip count rebuilds the targets on the next execute(). */
    void setOptions(const BloomOptions& options);
    /** @brief Returns the current bloom parameters. */
    const BloomOptions& getOptions() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

/** @brief Enables the built-in mip-chain bloom pass at the PreTonemap stage.
 *
 * Repeated calls update the existing pass instead of adding another one.
 * @return Success or a registration error.
 */
VoidResult enableBloom(const BloomOptions& options = {});
/** @brief Removes the built-in bloom pass if present.
 *  @return Success or NotFound when no bloom pass was registered.
 */
VoidResult disableBloom();

/** @brief Enables the built-in FXAA pass at the PostTonemap stage.
 *
 * Repeated calls update the existing pass instead of adding another one.
 * @return Success or a registration error.
 */
VoidResult enableFxaa(const FxaaOptions& options = {});
/** @brief Removes the built-in FXAA pass if present.
 *  @return Success or NotFound when no FXAA pass was registered.
 */
VoidResult disableFxaa();

/** @brief Enables the built-in single-pass morphological SMAA pass at the PostTonemap stage.
 *
 * Repeated calls update the existing pass instead of adding another one.
 * @return Success or a registration error.
 */
VoidResult enableSmaa(const SmaaOptions& options = {});
/** @brief Removes the built-in SMAA pass if present.
 *  @return Success or NotFound when no SMAA pass was registered.
 */
VoidResult disableSmaa();

/** @brief Enables the built-in screen-space god rays pass at the PreTonemap stage.
 *
 * The pass automatically derives its sun position, color, and visibility from
 * the active scene camera and its primary directional light.
 * Repeated calls update the existing pass instead of adding another one.
 * @return Success or a registration error.
 */
VoidResult enableGodRays(const GodRaysOptions& options = {});
/** @brief Removes the built-in god rays pass if present.
 *  @return Success or NotFound when no god rays pass was registered.
 */
VoidResult disableGodRays();

/** @brief Enables the built-in vignette pass at the PostTonemap stage.
 *
 * Repeated calls update the existing pass instead of adding another one.
 * @return Success or a registration error.
 */
VoidResult enableVignette(const VignetteOptions& options = {});
/** @brief Removes the built-in vignette pass if present.
 *  @return Success or NotFound when no vignette pass was registered.
 */
VoidResult disableVignette();

/** @brief [Experimental] Enables the built-in Depth of Field pass at the PreTonemap stage. */
VoidResult enableDepthOfField(const DepthOfFieldOptions& options = {});
/** @brief [Experimental] Removes the built-in Depth of Field pass if present. */
VoidResult disableDepthOfField();

/** @brief [Experimental] Enables the built-in camera Motion Blur pass at the PreTonemap stage. */
VoidResult enableMotionBlur(const MotionBlurOptions& options = {});
/** @brief [Experimental] Removes the built-in camera Motion Blur pass if present. */
VoidResult disableMotionBlur();

/** @brief [Experimental] Enables the built-in screen-space Lens Flare pass at the PreTonemap stage. */
VoidResult enableLensFlare(const LensFlareOptions& options = {});
/** @brief [Experimental] Removes the built-in screen-space Lens Flare pass if present. */
VoidResult disableLensFlare();

} // namespace post
} // namespace knot
