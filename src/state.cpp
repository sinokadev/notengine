// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 SinokaDev

#include <knot/state.h>

#include <cmath>
#include <limits>

namespace knot {
namespace {

bool failValidation(std::string* errorMessage, const char* reason) {
    if (errorMessage) {
        *errorMessage = reason;
    }
    return false;
}

} // namespace

bool validateEngineConfig(const EngineConfig& config, std::string* errorMessage) {
    if (!std::isfinite(config.camera_near_plane) || config.camera_near_plane <= 0.0f) {
        return failValidation(errorMessage, "camera_near_plane must be finite and greater than 0");
    }

    if (!std::isfinite(config.camera_far_plane) || config.camera_far_plane <= config.camera_near_plane) {
        return failValidation(errorMessage, "camera_far_plane must be finite and greater than camera_near_plane");
    }

    if (!std::isfinite(config.particle_max_delta_time) || config.particle_max_delta_time <= 0.0f) {
        return failValidation(errorMessage, "particle_max_delta_time must be finite and greater than 0");
    }

    if (!std::isfinite(config.particle_max_substep) || config.particle_max_substep <= 0.0f) {
        return failValidation(errorMessage, "particle_max_substep must be finite and greater than 0");
    }

    if (config.particle_min_count == 0) {
        return failValidation(errorMessage, "particle_min_count must be at least 1");
    }

    if (config.particle_max_count < config.particle_min_count) {
        return failValidation(errorMessage, "particle_max_count must be greater than or equal to particle_min_count");
    }

    if (config.renderer_instance_threshold == 0) {
        return failValidation(errorMessage, "renderer_instance_threshold must be at least 1");
    }

    if (!std::isfinite(config.renderer_min_point_shadow_contribution) || config.renderer_min_point_shadow_contribution < 0.0f) {
        return failValidation(errorMessage, "renderer_min_point_shadow_contribution must be finite and non-negative");
    }

    if (!std::isfinite(config.renderer_particle_max_stretch) || config.renderer_particle_max_stretch < 1.0f) {
        return failValidation(errorMessage, "renderer_particle_max_stretch must be finite and at least 1.0");
    }

    constexpr unsigned int kMaxGlSize = static_cast<unsigned int>(std::numeric_limits<int>::max());

    if (config.dir_shadow_res == 0 || config.dir_shadow_res > kMaxGlSize) {
        return failValidation(errorMessage, "dir_shadow_res must be between 1 and INT_MAX");
    }

    if (config.dir_shadow_cascade_count == 0 || config.dir_shadow_cascade_count > EngineConfig::renderer_max_dir_shadow_cascades) {
        return failValidation(errorMessage, "dir_shadow_cascade_count must be between 1 and 4");
    }

    if (config.point_shadow_res == 0 || config.point_shadow_res > kMaxGlSize) {
        return failValidation(errorMessage, "point_shadow_res must be between 1 and INT_MAX");
    }

    if (!std::isfinite(config.render_scale) || config.render_scale < 0.5f || config.render_scale > 2.0f) {
        return failValidation(errorMessage, "render_scale must be finite and between 0.5 and 2.0");
    }

    if (errorMessage) {
        errorMessage->clear();
    }
    return true;
}

} // namespace knot
