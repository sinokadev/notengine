#pragma once

#include <cstddef>

namespace knot {

/** @brief World-space width of the orthographic directional shadow frustum. */
inline constexpr float directional_shadow_frustum_width = 30.0f;

/** @brief Runtime feature switches and shadow quality settings for the renderer. */
struct EngineSettings {
    /** @brief Default near clipping plane distance for cameras. */
    float camera_near_plane = 0.1f;
    /** @brief Default far clipping plane distance for cameras. */
    float camera_far_plane = 100.0f;

    /** @brief Maximum elapsed time accepted by one particle-system update, in seconds. */
    float particle_max_delta_time = 0.25f;
    /** @brief Maximum time step used for particle simulation, in seconds. */
    float particle_max_substep = 1.0f / 60.0f;
    /** @brief Minimum capacity allowed when creating a particle system. */
    unsigned int particle_min_count = 1;
    /** @brief Maximum capacity allowed when creating a particle system. */
    unsigned int particle_max_count = 1u << 20u;

    /** @brief Minimum number of objects sharing a model before using instanced rendering. */
    std::size_t renderer_instance_threshold = 4;
    /** @brief Maximum number of point lights that can cast shadows in one scene. */
    static constexpr int renderer_max_point_shadows = 4;
    /** @brief Minimum point-light contribution for shadow rendering (currently unused). */
    float renderer_min_point_shadow_contribution = 0.01f;
    /** @brief Maximum particle billboard stretch relative to its size. */
    float renderer_particle_max_stretch = 24.0f;
    /** @brief Texture unit used for the current input in post-processing shaders. */
    static constexpr int post_process_input_texture_unit = 0;
    /** @brief Texture unit used for the original scene color in post-processing shaders. */
    static constexpr int post_process_scene_color_texture_unit = 1;
    /** @brief Texture unit used for the original scene depth in post-processing shaders. */
    static constexpr int post_process_scene_depth_texture_unit = 2;

    /** @brief Enables the environment sky map. */
    bool skymap = true;
    /** @brief Reverses host-side Colemak keyboard remapping for key input.
     *  @details Maps each incoming Colemak key to the QWERTY physical key position before invoking the input callback.
     *  @warning Experimental temporary feature. */
    bool is_colemak = false;
    /** @brief Enables shadow rendering. */
    bool shadow = true;
    /** @brief Enables screen-space ambient occlusion. */
    bool ssao = true;
    /** @brief Enables screen-space indirect diffuse lighting. (Experimental feature) */
    bool ssgi = false;
    /** @brief Displays only the computed SSGI buffer for debugging. */
    bool ssgi_debug_view = false;
    /** @brief Screen-space indirect diffuse lighting intensity. */
    float ssgi_intensity = 0.35f;
    /** @brief Screen-space indirect diffuse lighting ray length in world units. */
    float ssgi_radius = 2.0f;
    /** @brief Enables local reflection-probe contributions to image-based lighting. (Experimental features) */
    bool reflection_probe = false;

    /** @brief Ambient light strength. */
    float ambient = 1.0f;
    /** @brief Resolution of the directional shadow map in pixels. */
    unsigned int dir_shadow_res = 2048;
    /** @brief Resolution of each point-light shadow face in pixels. */
    unsigned int point_shadow_res = 512;

    /** @brief Minimum directional-shadow depth bias in normalized depth units.
     *  @see https://docs.unity.com/en-us/engine/6000.6/manual/lighting-overview/shadows/shadow-performance */
    float dir_shadow_bias = 0.0005f;
    /** @brief Additional directional-shadow bias at grazing angles. */
    float dir_shadow_slope_bias = 0.0025f;
    /** @brief Minimum point-shadow bias in world units. */
    float point_shadow_bias = 0.008f;
    /** @brief Additional point-shadow bias at grazing angles in world units. */
    float point_shadow_slope_bias = 0.03f;
    /** @brief PCF kernel radius: 0 = 1x1, 1 = 3x3; values are clamped to [0, 4]. */
    int shadow_pcf_steps = 1;
    /** @brief Enables Percentage-Closer Soft Shadows (PCSS) for directional light. (Experimental feature) */
    bool pcss = false;
    /** @brief Virtual directional emitter width as a fraction of the shadow frustum width; converted to world units for PCSS. */
    float pcss_light_size = 0.005f;
    /** @brief Number of samples used during PCSS blocker search (clamped to [4, 64]). */
    int pcss_blocker_samples = 32;
    /** @brief Number of samples used during PCSS PCF filtering (clamped to [4, 64]). */
    int pcss_pcf_samples = 64;
};

/** @brief Global renderer settings used by the engine. */
inline EngineSettings engine_settings;
/** @brief Backward-compatible short alias for engine_settings.
 *  @deprecated Use knot::engine_settings instead. */
inline auto& s = engine_settings;

} // namespace knot
