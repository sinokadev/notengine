#pragma once

#include <cstddef>
#include <string>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

namespace knot {

class Engine;

enum class ToneMapMode : int { ACES = 0, AgX = 1, Neutral = 2, Reinhard = 3, HableFilmic = 4, Lottes = 5, Uchimura = 6, Linear = 7, SoftLegacy = 8 };

/**
 * @brief Startup and initialization configuration for the engine.
 *
 * Populate an EngineConfig instance and pass it to Engine::init() before
 * entering the main loop. Engine::init() validates these values and initializes
 * the process-wide read-only EngineConfig singleton (knot::engine_config /
 * knot::getEngineConfig()). Modifying the caller's original struct after
 * Engine::init() does not affect the running engine.
 *
 * @note All settings in knot::state are process-wide singletons; per-Engine
 *       instance configuration isolation within a single process is not supported.
 */
struct EngineConfig {
    /** @brief Default near clipping plane distance for newly created cameras and point-shadow projection floor.
     *  @details Applied at camera/scene creation and point-shadow projection; requires finite value > 0.0f. */
    float camera_near_plane = 0.1f;

    /** @brief Default far clipping plane distance for newly created cameras and scene loading.
     *  @details Applied at camera/scene creation; requires finite value > camera_near_plane. */
    float camera_far_plane = 100.0f;

    /** @brief Maximum elapsed time accepted by one particle-system update, in seconds.
     *  @details Read on ParticleSystem::update(); requires finite value > 0.0f. */
    float particle_max_delta_time = 0.25f;

    /** @brief Maximum simulation step size used when substepping particle updates, in seconds.
     *  @details Read on ParticleSystem::update(); requires finite value > 0.0f. */
    float particle_max_substep = 1.0f / 60.0f;

    /** @brief Minimum particle pool capacity allowed when creating or configuring a ParticleSystem.
     *  @details Enforced at ParticleSystem construction/setSettings(); requires >= 1. */
    unsigned int particle_min_count = 1;

    /** @brief Maximum particle pool capacity allowed when creating or configuring a ParticleSystem.
     *  @details Enforced at ParticleSystem construction/setSettings(); requires >= particle_min_count. */
    unsigned int particle_max_count = 1u << 20u;

    /** @brief Minimum number of visible instances sharing a Model before Renderer batches them into an instanced draw.
     *  @details Read during render passes as a startup batching policy; requires >= 1. */
    std::size_t renderer_instance_threshold = 4;

    /** @brief Compile-time cap on point lights that can cast shadows in one scene.
     *  @details Fixed shader/renderer constant. */
    static constexpr int renderer_max_point_shadows = 4;

    /** @brief Minimum point-light contribution threshold for shadow culling (currently reserved).
     *  @details Startup renderer configuration; requires finite value >= 0.0f. */
    float renderer_min_point_shadow_contribution = 0.01f;

    /** @brief Maximum particle billboard length multiplier relative to its size.
     *  @details Uploaded to the particle shader during particle rendering; requires finite value >= 1.0f. */
    float renderer_particle_max_stretch = 24.0f;

    /** @brief Texture unit reserved for the current pass input in post-processing shaders. */
    static constexpr int post_process_input_texture_unit = 0;

    /** @brief Texture unit reserved for the original scene color texture in post-processing shaders. */
    static constexpr int post_process_scene_color_texture_unit = 1;

    /** @brief Texture unit reserved for the original scene depth texture in post-processing shaders. */
    static constexpr int post_process_scene_depth_texture_unit = 2;

    /** @brief Resolution of the directional shadow map texture in pixels (width and height).
     *  @details Allocates immutable GPU storage (`glTexStorage2D`) during Renderer::init(); cannot be changed at
     *           runtime without recreating renderer shadow resources. Requires >= 1 and <= GL_MAX_TEXTURE_SIZE. */
    unsigned int dir_shadow_res = 2048;

    /** @brief Number of camera-fitted directional shadow cascades.
     *  @details Allocates a 2D texture array and one framebuffer layer per cascade during Renderer::init().
     *           Requires between 1 and 4. */
    unsigned int dir_shadow_cascade_count = 4;

    /** @brief Maximum supported directional-shadow cascade count. */
    static constexpr unsigned int renderer_max_dir_shadow_cascades = 4;

    /** @brief Resolution of each point-light shadow cubemap face in pixels.
     *  @details Allocates cubemap-array GPU storage (`glTexImage3D`) when point shadows are allocated; cannot be
     *           changed at runtime without recreating shadow resources. Requires >= 1 and <= GL_MAX_CUBE_MAP_TEXTURE_SIZE. */
    unsigned int point_shadow_res = 512;

    /** @brief Internal scene render resolution multiplier for resolution-scale SSAA/upscaling.
     *  @details Values > 1.0 render offscreen targets at higher resolution and downsample to the default framebuffer
     *           with linear filtering. Requires finite value in [0.5, 2.0]; internal dimensions are clamped to GL_MAX_TEXTURE_SIZE. */
    float render_scale = 1.0f;

    /** @brief Requests an OpenGL 4.3 debug context and enables synchronous debug message logging.
     *  @details Useful with RenderDoc and GPU debuggers. Defaults to false for zero runtime overhead. */
    bool gl_debug_context = false;
};

/** @brief Mutually exclusive frame pacing mode. */
enum class FrameRateMode {
    /** @brief Uncapped frame rate (VSync off, software FPS limit off). */
    Unlimited = 0,
    /** @brief Synchronized to display refresh rate (VSync on, software FPS limit off). */
    VSync = 1,
    /** @brief Software FPS cap using RuntimeSettings::fps_limit (VSync off). */
    FpsLimit = 2,
};

/**
 * @brief Dynamic runtime settings applied on the next frame or input event.
 *
 * Unlike EngineConfig, fields in RuntimeSettings do not require GPU resource
 * reallocation and may be modified freely at runtime through the global
 * knot::runtime_settings singleton.
 *
 * @note All settings in knot::state are process-wide singletons; per-Engine
 *       instance isolation within a single process is not supported.
 */
struct RuntimeSettings {
    /** @brief Active frame pacing mode: Unlimited (off), VSync, or FpsLimit.
     *  @details Only one mode can be active at a time; applied automatically each frame by Engine::run(). */
    FrameRateMode frame_rate_mode = FrameRateMode::VSync;

    /** @brief Target frames per second when frame_rate_mode == FrameRateMode::FpsLimit; clamped to >= 1. */
    int fps_limit = 60;

    /** @brief Simulation time multiplier (1.0 = real time, 0.5 = half speed, 2.0 = double speed); clamped to >= 0.0f. */
    float time_scale = 1.0f;

    /** @brief Pauses simulation time without altering time_scale (deltaTime becomes 0 and fixedUpdate/timers freeze). */
    bool paused = false;

    /** @brief Fixed simulation timestep used by Scene::fixedUpdate() in seconds; clamped to >= 0.0001f. */
    float fixed_time_step = 1.0f / 60.0f;

    /** @brief Maximum fixedUpdate() substeps allowed per frame (spiral-of-death guard); clamped to >= 1. */
    int max_fixed_steps_per_frame = 8;

    /** @brief Pins the unscaled frame delta in seconds when > 0 (0 = real wall-clock time). */
    float fixed_delta_time = 0.0f;

    /** @brief Background RGBA clear color applied at the start of each frame. */
    glm::vec4 clear_color = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);

    /** @brief Velocity-to-length stretch factor applied by the CPU particle billboard pass; clamped to >= 0.0f. */
    float particle_stretch = 0.25f;

    /** @brief Enables automatic periodic stdout logging when profiling is enabled. */
    bool profiling_auto_log = true;

    /** @brief Enables camera-fitted cascaded directional shadows.
     *  @details When false, the directional shadow pass uses only cascade 0; applied next frame. @warning Experimental feature. */
    bool csm = false;

    /** @brief Enables rendering of the environment skybox.
     *  @details Applied next frame in Renderer::renderSkybox(); zero reallocation cost. */
    bool skymap = true;

    /** @brief Reverses host-side Colemak keyboard remapping for key input.
     *  @details Applied on the next key event in Window; zero reallocation cost.
     *  @warning Experimental temporary feature. */
    bool is_colemak = false;

    /** @brief Enables directional and point-light shadow rendering.
     *  @details Applied next frame in Renderer::renderShadow(); disabling clears shadow maps and skips shadow passes. */
    bool shadow = true;

    /** @brief Enables screen-space ambient occlusion (SSAO).
     *  @details Applied next frame in Renderer::renderSSAO() and lighting shaders; uses preallocated SSAO targets. */
    bool ssao = true;

    /** @brief Enables screen-space indirect diffuse lighting (SSGI).
     *  @details Applied next frame in Renderer::renderSSGI() and lighting shaders; uses preallocated SSGI targets.
     *  @warning Experimental feature. */
    bool ssgi = false;

    /** @brief Enables screen-space reflections (SSR).
     *  @details Toggle at runtime; uses the shared normal/depth pre-pass and previous frame's scene color.
     * @warning Experimental feature */
    bool ssr = false;

    /** @brief Enables exponential height fog after the forward scene pass. */
    bool height_fog = false;

    /** @brief Exponential height fog density. */
    float fog_density = 0.035f;

    /** @brief World-space height where fog density is strongest. */
    float fog_height = 2.0f;

    /** @brief Exponential fog density falloff per world-space unit above fog_height. */
    float fog_height_falloff = 0.25f;

    /** @brief Maximum world-space distance used for fog on background pixels without scene depth. */
    float fog_max_distance = 300.0f;

    /** @brief Linear fog scattering color. */
    glm::vec3 fog_color = glm::vec3(0.55f, 0.65f, 0.78f);

    /** @brief Linear in-scattering color when looking toward the directional light. */
    glm::vec3 fog_sun_color = glm::vec3(1.0f, 0.85f, 0.65f);

    /** @brief Screen-space reflection intensity multiplier. */
    float ssr_intensity = 1.0f;

    /** @brief Maximum view-space ray length for screen-space reflections. */
    float ssr_max_distance = 30.0f;

    /** @brief Renders SSR targets at full framebuffer resolution instead of half resolution. */
    bool ssr_full_resolution = false;

    /** @brief Displays only the blurred SSR result when SSR is enabled. */
    bool ssr_debug_view = false;

    /** @brief Displays only the computed SSGI buffer for debugging when SSGI is enabled.
     *  @details Applied next frame in Renderer::renderScene(); zero reallocation cost. */
    bool ssgi_debug_view = false;

    /** @brief Screen-space indirect diffuse lighting intensity multiplier.
     *  @details Applied next frame via shader uniform; clamped to >= 0.0f (>= 0.01f in debug view). */
    float ssgi_intensity = 0.75f;

    /** @brief Screen-space indirect diffuse lighting ray length in world units.
     *  @details Applied next frame via shader uniform in Renderer::renderSSGI(); clamped to >= 0.01f. */
    float ssgi_radius = 4.0f;

    /** @brief Enables local reflection-probe contributions to image-based lighting.
     *  @details Applied next frame via shader uniform; zero reallocation cost (uses already baked probe maps). */
    bool reflection_probe = false;

    /** @brief Scales local reflection-probe IBL contribution independently of global ambient lighting. */
    float reflection_probe_intensity = 1.0f;

    /** @brief Enables 3D L2 SH probe grid diffuse GI contribution.
     *  @details Applied next frame via shader uniform; zero reallocation cost (uses already baked probe SSBO).
     *  When enabled alongside a reflection probe, the reflection probe is restricted to specular IBL only. */
    bool sh_probe_grid = false;

    /** @brief Scales 3D L2 SH probe grid diffuse GI contribution.
     *  @details Applied next frame via shader uniform; clamped to >= 0.0f. */
    float sh_probe_grid_intensity = 1.0f;

    /** @brief Draws 3D wireframe lines for the active SH probe grid and highlights the camera's current cell. */
    bool sh_probe_grid_debug_view = false;

    /** @brief Scales global skybox IBL contribution independently of local reflection probes.
     *  @details Applied next frame via shader uniform; clamped to >= 0.0f. */
    float sky_ibl_intensity = 1.0f;

    /** @brief Ambient IBL intensity and skybox radiance scale.
     *  @details Applied next frame via shader uniform; clamped to >= 0.0f. */
    float ambient = 1.0f;

    /** @brief Legacy bloom toggle. The renderer no longer reads this; use knot::post::enableBloom(). */
    bool bloom = true;

    /** @brief Legacy bloom threshold. Use knot::post::BloomOptions::threshold instead. */
    float bloom_threshold = 1.0f;

    /** @brief Legacy bloom soft-knee value. Use knot::post::BloomOptions::knee instead. */
    float bloom_soft_knee = 0.5f;

    /** @brief Legacy bloom intensity. Use knot::post::BloomOptions::intensity instead. */
    float bloom_intensity = 0.05f;

    /** @brief Legacy bloom filter radius. Use knot::post::BloomOptions::filterRadius instead. */
    float bloom_filter_radius = 0.005f;

    /** @brief Exposure multiplier applied once during final tone mapping. */
    float exposure = 1.0f;

    /** @brief Enables histogram-based automatic exposure (eye adaptation). */
    bool auto_exposure = true;

    /** @brief Minimum allowed exposure multiplier (prevents over-brightening dark areas). */
    float auto_exposure_min = 0.25f;

    /** @brief Maximum allowed exposure multiplier (prevents crushing bright scenes). */
    float auto_exposure_max = 4.0f;

    /** @brief Adaptation speed when moving from bright to dark or vice versa. */
    float auto_exposure_speed = 2.0f;

    /** @brief Key value / exposure bias applied on top of auto exposure. */
    float exposure_compensation = 1.0f;

    /** @brief Tone mapping operator applied in the final tone-map pass. */
    ToneMapMode tonemap_mode = ToneMapMode::Neutral;

    /** @brief Minimum directional-shadow depth bias in normalized depth units.
     *  @details Applied next frame via shader uniform; clamped to >= 0.0f.
     *  @see https://docs.unity.com/en-us/engine/6000.6/manual/lighting-overview/shadows/shadow-performance */
    float dir_shadow_bias = 0.0005f;

    /** @brief Additional directional-shadow depth bias at grazing angles.
     *  @details Applied next frame via shader uniform; clamped to >= 0.0f. */
    float dir_shadow_slope_bias = 0.0025f;

    /** @brief Reference world width used to turn pcss_light_size into an emitter diameter.
     *  @details Directional shadow coverage is the camera-fitted cascade, not this width.
     *           Applied next frame via the PCSS light-size uniform; clamped to >= 0.1f. */
    float dir_shadow_frustum_width = 80.0f;

    /** @brief Blend between practical and logarithmic directional-shadow cascade splits.
     *  @details Applied next frame when cascade distances are recalculated; clamped to [0, 1]. */
    float dir_shadow_cascade_split_lambda = 0.85f;

    /** @brief Maximum view distance covered by CSM cascades in world units.
     *  @details Caps shadow coverage independently of camera.farPlane so near cascades retain high texel density; clamped to >= 1.0f. */
    float dir_shadow_max_distance = 120.0f;

    /** @brief Minimum point-shadow depth bias in world units.
     *  @details Applied next frame via shader uniform; clamped to >= 0.0f. */
    float point_shadow_bias = 0.008f;

    /** @brief Additional point-shadow depth bias at grazing angles in world units.
     *  @details Applied next frame via shader uniform; clamped to >= 0.0f. */
    float point_shadow_slope_bias = 0.03f;

    /** @brief Enables lightweight per-pass CPU/GPU frame profiling logs.
     *  @details When enabled, renderer logs averaged pass timings about once per second. Default off. */
    bool profiling = false;

    /** @brief PCF kernel radius: 0 = 1x1, 1 = 3x3; clamped to [0, 4].
     *  @details Applied next frame via shader uniform; fragment cost scales with (2 * steps + 1)^2 taps. */
    int shadow_pcf_steps = 1;

    /** @brief Enables Percentage-Closer Soft Shadows (PCSS) for directional light. (Experimental feature)
     *  @details Applied next frame via shader uniform; switches directional shadow filtering between PCF and PCSS. */
    bool pcss = false;

    /** @brief Virtual directional emitter width as a fraction of the shadow frustum width; converted to world units for PCSS.
     *  @details Applied next frame via shader uniform; clamped to >= 0.0f. */
    float pcss_light_size = 0.005f;

    /** @brief Number of samples used during PCSS blocker search; clamped to [4, 64].
     *  @details Applied next frame via shader uniform; fragment cost scales linearly with sample count. */
    int pcss_blocker_samples = 16;

    /** @brief Number of samples used during PCSS PCF filtering; clamped to [4, 64].
     *  @details Applied next frame via shader uniform; fragment cost scales linearly with sample count. */
    int pcss_pcf_samples = 32;

    /** @brief Enables the screen-space refraction pass for translucent PBR materials (e.g., glass).
     *  @details Applied next frame; when disabled, translucent materials fall back to standard alpha blending. */
    bool refraction = true;

    /** @brief Screen-space UV distortion strength for the refraction pass; clamped to >= 0.0f. */
    float refraction_strength = 0.04f;

    /** @brief Index of refraction used by the refraction pass (e.g., 1.52 for glass, 1.33 for water); clamped to >= 1.0f. */
    float refraction_ior = 1.52f;

    // -------------------------------------------------------------------------
    // [Experimental] Visual Upgrade Test Options
    // -------------------------------------------------------------------------

    /** @brief [Experimental] Enables physically based Rayleigh/Mie procedural sky synced to the active directional light.
     *  @warning Experimental feature. */
    bool atmospheric_scattering = false;

    /** @brief [Experimental] Sun radiance multiplier for procedural atmospheric scattering.
     *  @warning Experimental feature. */
    float atmospheric_sun_intensity = 20.0f;

    /** @brief [Experimental] Rayleigh scattering strength multiplier (sky hue and sunset reddening).
     *  @warning Experimental feature. */
    float atmospheric_rayleigh_scale = 1.0f;

    /** @brief [Experimental] Mie scattering strength multiplier (sun halo and aerial haze).
     *  @warning Experimental feature. */
    float atmospheric_mie_scale = 1.0f;

    /** @brief [Experimental] Enables half-resolution raymarched volumetric fog sampling the directional shadow map.
     *  Suppresses Screen Space God Rays while active to prevent double-scattering overlap.
     *  @warning Experimental feature. */
    bool volumetric_fog = false;

    /** @brief [Experimental] Volumetric fog extinction/scattering density; clamped to >= 0.0f.
     *  @warning Experimental feature. */
    float volumetric_fog_density = 0.0035f;

    /** @brief [Experimental] Henyey-Greenstein phase anisotropy parameter g in [-0.95, 0.95].
     *  @warning Experimental feature. */
    float volumetric_fog_anisotropy = 0.5f;

    /** @brief [Experimental] Maximum raymarch distance in world units for volumetric fog; clamped to >= 1.0f.
     *  @warning Experimental feature. */
    float volumetric_fog_max_distance = 80.0f;

    /** @brief [Experimental] Number of volumetric raymarch steps per pixel; clamped to [8, 128].
     *  @warning Experimental feature. */
    int volumetric_fog_steps = 32;

    /** @brief [Experimental] Volumetric fog scattering tint color in linear RGB.
     *  @warning Experimental feature. */
    glm::vec3 volumetric_fog_color = glm::vec3(0.95f, 0.92f, 0.88f);

    /** @brief [Experimental] Enables cinematic color grading in the tonemap stage.
     *  @warning Experimental feature. */
    bool color_grading = false;

    /** @brief [Experimental] Color grading exposure offset in stops (EV).
     *  @warning Experimental feature. */
    float color_grading_exposure = 0.05f;

    /** @brief [Experimental] Color grading contrast multiplier around mid-gray (1.0 = neutral).
     *  @warning Experimental feature. */
    float color_grading_contrast = 1.08f;

    /** @brief [Experimental] Color grading saturation multiplier (1.0 = neutral).
     *  @warning Experimental feature. */
    float color_grading_saturation = 1.06f;

    /** @brief [Experimental] Color temperature shift (-1.0 = cool/blue, +1.0 = warm/amber).
     *  @warning Experimental feature. */
    float color_grading_temperature = 0.06f;

    /** @brief [Experimental] Color tint shift (-1.0 = green, +1.0 = magenta).
     *  @warning Experimental feature. */
    float color_grading_tint = 0.0f;

    /** @brief [Experimental] Shadow lift RGB offset (default preset: subtle cool shadows).
     *  @warning Experimental feature. */
    glm::vec3 color_grading_lift = glm::vec3(-0.015f, -0.005f, 0.02f);

    /** @brief [Experimental] Midtone gamma RGB offset (0.0 = neutral).
     *  @warning Experimental feature. */
    glm::vec3 color_grading_gamma = glm::vec3(0.0f, 0.0f, 0.0f);

    /** @brief [Experimental] Highlight gain RGB multiplier (default preset: subtle warm highlights).
     *  @warning Experimental feature. */
    glm::vec3 color_grading_gain = glm::vec3(1.05f, 1.01f, 0.96f);
};

/**
 * @brief Validates an EngineConfig before initializing the engine or renderer.
 *
 * @param config Configuration to validate.
 * @param errorMessage Optional output string receiving a human-readable reason when validation fails.
 * @return true if all configuration fields are valid, false otherwise.
 */
bool validateEngineConfig(const EngineConfig& config, std::string* errorMessage = nullptr);

/** @brief Internal write gate for the process-wide EngineConfig singleton.
 *  @note Only knot::Engine may initialize or reset the active EngineConfig. */
class EngineConfigStore {
private:
    friend class Engine;
    friend const EngineConfig& getEngineConfig();
    static inline EngineConfig instance{};
};

/**
 * @brief Returns read-only access to the active process-wide EngineConfig singleton.
 *
 * Before Engine::init() succeeds (or after Engine::shutdown()), this returns
 * the default EngineConfig values.
 */
inline const EngineConfig& getEngineConfig() {
    return EngineConfigStore::instance;
}

/** @brief Read-only reference to the active process-wide EngineConfig singleton. */
inline const EngineConfig& engine_config = getEngineConfig();

/** @brief Mutable process-wide runtime settings applied on the next frame or input event. */
inline RuntimeSettings runtime_settings;

/** @brief Backward-compatible type alias for RuntimeSettings.
 *  @deprecated Use knot::EngineConfig for startup options and knot::RuntimeSettings for runtime options.
 *              Scheduled for removal in 0.3.0. */
[[deprecated("Use knot::EngineConfig for startup options and knot::RuntimeSettings for runtime options; scheduled for removal in 0.3.0.")]]
typedef RuntimeSettings EngineSettings;

/** @brief Backward-compatible global alias for runtime_settings.
 *  @deprecated Use knot::runtime_settings for runtime options and pass knot::EngineConfig to Engine::init()
 *              for startup options. Scheduled for removal in 0.3.0. */
[[deprecated("Use knot::runtime_settings for runtime options and pass knot::EngineConfig to Engine::init() for startup options; "
             "scheduled for removal in 0.3.0.")]]
inline RuntimeSettings& engine_settings = runtime_settings;

/** @brief Backward-compatible short alias for runtime_settings.
 *  @deprecated Use knot::runtime_settings instead. Scheduled for removal in 0.3.0. */
[[deprecated("Use knot::runtime_settings instead; scheduled for removal in 0.3.0.")]]
inline RuntimeSettings& s = runtime_settings;

} // namespace knot
