// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 SinokaDev

#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>

#include <knot/state.h>
#include <knot/utility/scancode.h>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void requireInvalidConfig(const knot::EngineConfig& config, const char* label) {
    std::string error;
    const bool valid = knot::validateEngineConfig(config, &error);
    if (valid || error.empty()) {
        throw std::runtime_error(label);
    }
}

void testValidateEngineConfig() {
    std::string error = "stale error";
    require(knot::validateEngineConfig(knot::EngineConfig{}, &error), "default EngineConfig should be valid");
    require(error.empty(), "validateEngineConfig should clear errorMessage on success");
    require(knot::EngineConfig{}.render_scale == 1.0f, "default render_scale should be 1.0f");

    const knot::RuntimeSettings defaults;
    require(defaults.exposure == 1.0f, "default exposure should be 1.0f");
    require(defaults.auto_exposure, "default auto_exposure should be true");
    require(defaults.auto_exposure_min == 0.25f, "default auto_exposure_min should be 0.25f");
    require(defaults.auto_exposure_max == 4.0f, "default auto_exposure_max should be 4.0f");
    require(defaults.auto_exposure_speed == 2.0f, "default auto_exposure_speed should be 2.0f");
    require(defaults.exposure_compensation == 1.0f, "default exposure_compensation should be 1.0f");

    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const unsigned int overIntMax = static_cast<unsigned int>(std::numeric_limits<int>::max()) + 1u;

    {
        auto cfg = knot::EngineConfig{};
        cfg.camera_near_plane = 0.0f;
        requireInvalidConfig(cfg, "camera_near_plane == 0 should fail");
        cfg.camera_near_plane = -1.0f;
        requireInvalidConfig(cfg, "camera_near_plane < 0 should fail");
        cfg.camera_near_plane = nan;
        requireInvalidConfig(cfg, "camera_near_plane NaN should fail");
        cfg.camera_near_plane = inf;
        requireInvalidConfig(cfg, "camera_near_plane Inf should fail");
    }
    {
        auto cfg = knot::EngineConfig{};
        cfg.camera_far_plane = cfg.camera_near_plane;
        requireInvalidConfig(cfg, "camera_far_plane == near should fail");
        cfg.camera_far_plane = cfg.camera_near_plane - 0.01f;
        requireInvalidConfig(cfg, "camera_far_plane < near should fail");
        cfg.camera_far_plane = nan;
        requireInvalidConfig(cfg, "camera_far_plane NaN should fail");
    }
    {
        auto cfg = knot::EngineConfig{};
        cfg.particle_max_delta_time = 0.0f;
        requireInvalidConfig(cfg, "particle_max_delta_time == 0 should fail");
        cfg.particle_max_delta_time = -0.1f;
        requireInvalidConfig(cfg, "particle_max_delta_time < 0 should fail");
        cfg.particle_max_delta_time = nan;
        requireInvalidConfig(cfg, "particle_max_delta_time NaN should fail");
    }
    {
        auto cfg = knot::EngineConfig{};
        cfg.particle_max_substep = 0.0f;
        requireInvalidConfig(cfg, "particle_max_substep == 0 should fail");
        cfg.particle_max_substep = nan;
        requireInvalidConfig(cfg, "particle_max_substep NaN should fail");
    }
    {
        auto cfg = knot::EngineConfig{};
        cfg.particle_min_count = 0;
        requireInvalidConfig(cfg, "particle_min_count == 0 should fail");
    }
    {
        auto cfg = knot::EngineConfig{};
        cfg.particle_min_count = 10;
        cfg.particle_max_count = 9;
        requireInvalidConfig(cfg, "particle_max_count < particle_min_count should fail");
    }
    {
        auto cfg = knot::EngineConfig{};
        cfg.renderer_instance_threshold = 0;
        requireInvalidConfig(cfg, "renderer_instance_threshold == 0 should fail");
    }
    {
        auto cfg = knot::EngineConfig{};
        cfg.renderer_min_point_shadow_contribution = -0.01f;
        requireInvalidConfig(cfg, "renderer_min_point_shadow_contribution < 0 should fail");
        cfg.renderer_min_point_shadow_contribution = nan;
        requireInvalidConfig(cfg, "renderer_min_point_shadow_contribution NaN should fail");
    }
    {
        auto cfg = knot::EngineConfig{};
        cfg.renderer_particle_max_stretch = 0.5f;
        requireInvalidConfig(cfg, "renderer_particle_max_stretch < 1 should fail");
        cfg.renderer_particle_max_stretch = nan;
        requireInvalidConfig(cfg, "renderer_particle_max_stretch NaN should fail");
    }
    {
        auto cfg = knot::EngineConfig{};
        cfg.dir_shadow_res = 0;
        requireInvalidConfig(cfg, "dir_shadow_res == 0 should fail");
        cfg.dir_shadow_res = overIntMax;
        requireInvalidConfig(cfg, "dir_shadow_res > INT_MAX should fail");
    }
    {
        auto cfg = knot::EngineConfig{};
        cfg.dir_shadow_cascade_count = 0;
        requireInvalidConfig(cfg, "dir_shadow_cascade_count == 0 should fail");
        cfg.dir_shadow_cascade_count = 5;
        requireInvalidConfig(cfg, "dir_shadow_cascade_count == 5 should fail");
    }
    {
        auto cfg = knot::EngineConfig{};
        cfg.point_shadow_res = 0;
        requireInvalidConfig(cfg, "point_shadow_res == 0 should fail");
        cfg.point_shadow_res = overIntMax;
        requireInvalidConfig(cfg, "point_shadow_res > INT_MAX should fail");
    }
    {
        auto cfg = knot::EngineConfig{};
        cfg.render_scale = 0.5f;
        require(knot::validateEngineConfig(cfg), "render_scale == 0.5f should be valid");
        cfg.render_scale = 2.0f;
        require(knot::validateEngineConfig(cfg), "render_scale == 2.0f should be valid");
        cfg.render_scale = 0.49f;
        requireInvalidConfig(cfg, "render_scale < 0.5f should fail");
        cfg.render_scale = 2.01f;
        requireInvalidConfig(cfg, "render_scale > 2.0f should fail");
        cfg.render_scale = nan;
        requireInvalidConfig(cfg, "render_scale NaN should fail");
        cfg.render_scale = inf;
        requireInvalidConfig(cfg, "render_scale Inf should fail");
    }
}

void testScancodeAndColemak() {
    using knot::ScanCode;

    require(knot::convertGlfwToKnotScancode(-1) == ScanCode::UNKNOWN, "negative GLFW key should map to UNKNOWN");
    require(knot::convertGlfwToKnotScancode(351) == ScanCode::UNKNOWN, "GLFW key 351 should map to UNKNOWN");
    require(knot::convertGlfwToKnotScancode(99999) == ScanCode::UNKNOWN, "large GLFW key should map to UNKNOWN");

    require(knot::convertGlfwToKnotScancode(GLFW_KEY_A) == ScanCode::A, "GLFW_KEY_A mapping mismatch");
    require(knot::convertGlfwToKnotScancode(GLFW_KEY_Z) == ScanCode::Z, "GLFW_KEY_Z mapping mismatch");
    require(knot::convertGlfwToKnotScancode(GLFW_KEY_ESCAPE) == ScanCode::ESCAPE, "GLFW_KEY_ESCAPE mapping mismatch");
    require(knot::convertGlfwToKnotScancode(GLFW_KEY_SPACE) == ScanCode::SPACE, "GLFW_KEY_SPACE mapping mismatch");
    require(knot::convertGlfwToKnotScancode(GLFW_KEY_F1) == ScanCode::F1, "GLFW_KEY_F1 mapping mismatch");
    require(knot::convertGlfwToKnotScancode(GLFW_KEY_LEFT_SHIFT) == ScanCode::LSHIFT, "GLFW_KEY_LEFT_SHIFT mapping mismatch");

    require(knot::convertToColemak(ScanCode::E) == ScanCode::F, "Colemak E should map to F");
    require(knot::convertToColemak(ScanCode::R) == ScanCode::P, "Colemak R should map to P");
    require(knot::convertToColemak(ScanCode::S) == ScanCode::R, "Colemak S should map to R");
    require(knot::convertToColemak(ScanCode::SEMICOLON) == ScanCode::O, "Colemak SEMICOLON should map to O");
    require(knot::convertToColemak(ScanCode::A) == ScanCode::A, "Colemak A should stay A");
    require(knot::convertToColemak(ScanCode::W) == ScanCode::W, "Colemak W should stay W");

    const ScanCode samples[] = {
        ScanCode::A,     ScanCode::B,     ScanCode::C,         ScanCode::D,     ScanCode::E,     ScanCode::F,      ScanCode::G,     ScanCode::H,
        ScanCode::I,     ScanCode::J,     ScanCode::K,         ScanCode::L,     ScanCode::M,     ScanCode::N,      ScanCode::O,     ScanCode::P,
        ScanCode::Q,     ScanCode::R,     ScanCode::S,         ScanCode::T,     ScanCode::U,     ScanCode::V,      ScanCode::W,     ScanCode::X,
        ScanCode::Y,     ScanCode::Z,     ScanCode::SEMICOLON, ScanCode::NUM_0, ScanCode::NUM_1, ScanCode::NUM_2,  ScanCode::NUM_3, ScanCode::NUM_4,
        ScanCode::NUM_5, ScanCode::NUM_6, ScanCode::NUM_7,     ScanCode::NUM_8, ScanCode::NUM_9, ScanCode::ESCAPE, ScanCode::SPACE,
    };
    for (ScanCode sc : samples) {
        require(knot::convertFromColemak(knot::convertToColemak(sc)) == sc, "Colemak to->from round-trip failed");
        require(knot::convertToColemak(knot::convertFromColemak(sc)) == sc, "Colemak from->to round-trip failed");
    }
}

} // namespace

int main() {
    try {
        testValidateEngineConfig();
        testScancodeAndColemak();
        std::cout << "[PASS] EngineConfig validation and scancode/Colemak tests\n";
    } catch (const std::exception& error) {
        std::cerr << "[FAIL] " << error.what() << '\n';
        return 1;
    }
    return 0;
}
