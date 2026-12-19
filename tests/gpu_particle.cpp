// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 SinokaDev

#include <cmath>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>

#include <knot/camera.h>
#include <knot/gpu_particle.h>
#include <knot/scene.h>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void testLayoutAndCompatibility() {
    static_assert(sizeof(knot::GpuParticle) == 64, "GpuParticle must be 64 bytes");
    static_assert(alignof(knot::GpuParticle) == 16, "GpuParticle must be 16-byte aligned");

    knot::ParticleSystemSettings baseSettings;
    baseSettings.maxParticles = 256;
    baseSettings.emissionRate = 64.0f;
    baseSettings.spawnHalfExtents = glm::vec3(2.0f, 1.0f, 3.0f);
    baseSettings.lifetimeRange = glm::vec2(0.5f, 1.5f);
    baseSettings.speedRange = glm::vec2(1.0f, 4.0f);
    baseSettings.direction = glm::vec3(0.0f, 1.0f, 0.0f);
    baseSettings.directionJitter = 0.25f;
    baseSettings.gravity = glm::vec3(0.0f, -9.81f, 0.0f);
    baseSettings.wind = glm::vec3(1.0f, 0.0f, 0.0f);
    baseSettings.drag = 0.5f;
    baseSettings.sizeRange = glm::vec2(0.1f, 0.3f);
    baseSettings.color = glm::vec4(0.2f, 0.4f, 0.8f, 0.9f);

    knot::GpuParticleSystem system(baseSettings);
    require(system.capacity() == 256, "GpuParticleSystem should honor ParticleSystemSettings maxParticles");
    require(system.blendMode() == knot::ParticleBlendMode::Alpha, "Default blend mode should be Alpha");
    require(!system.isReady(), "System should not be ready without an OpenGL context");
    require(system.ssbo() == 0, "SSBO handle should be 0 without an OpenGL context");
    require(system.spawnCursor() == 0, "Initial spawn cursor should be 0");
}

void testSanitizationAndNoContextSafety() {
    knot::GpuParticleSystemSettings bad;
    bad.maxParticles = 0;
    bad.emissionRate = -10.0f;
    bad.spawnHalfExtents = glm::vec3(-1.0f, std::numeric_limits<float>::quiet_NaN(), 2.0f);
    bad.lifetimeRange = glm::vec2(0.0f, -1.0f);
    bad.speedRange = glm::vec2(5.0f, 1.0f);
    bad.directionJitter = 100.0f;
    bad.drag = -2.0f;
    bad.sizeRange = glm::vec2(0.5f, -0.2f);
    bad.blendMode = knot::ParticleBlendMode::Additive;

    knot::GpuParticleSystem system(bad);
    const auto& s = system.settings();

    require(s.maxParticles >= 1, "maxParticles should clamp to >= 1");
    require(s.emissionRate == 0.0f, "negative emissionRate should clamp to 0");
    require(s.spawnHalfExtents.x == 0.0f && s.spawnHalfExtents.y == 0.0f && s.spawnHalfExtents.z == 2.0f,
            "spawnHalfExtents should sanitize negatives and NaNs");
    require(s.lifetimeRange.x >= 1.0e-4f && s.lifetimeRange.y >= s.lifetimeRange.x, "lifetimeRange should be positive and ordered");
    require(s.speedRange.x == 1.0f && s.speedRange.y == 5.0f, "speedRange should be ordered");
    require(s.directionJitter <= 3.15f && s.directionJitter >= 0.0f, "directionJitter should clamp to [0, pi]");
    require(s.drag == 0.0f, "negative drag should clamp to 0");
    require(s.sizeRange.x == 0.0f && s.sizeRange.y == 0.5f, "sizeRange should be non-negative and ordered");
    require(s.blendMode == knot::ParticleBlendMode::Additive, "Additive blendMode should be preserved");

    knot::ParticleSystemSettings updatedBase;
    updatedBase.maxParticles = 128;
    system.setSettings(updatedBase);
    require(system.capacity() == 128, "setSettings(ParticleSystemSettings) should update capacity");
    require(system.blendMode() == knot::ParticleBlendMode::Additive, "setSettings(ParticleSystemSettings) should preserve blendMode");

    system.setBlendMode(knot::ParticleBlendMode::Alpha);
    require(system.blendMode() == knot::ParticleBlendMode::Alpha, "setBlendMode should switch blend mode");

    require(!system.isPaused(), "System should start unpaused");
    system.setPaused(true);
    require(system.isPaused(), "setPaused(true) should pause simulation");
    system.setPaused(false);
    require(!system.isPaused(), "setPaused(false) should resume simulation");

    require(system.texture() == 0, "Default particle texture should be 0");
    system.setTexture(7u);
    require(system.texture() == 7u, "setTexture should store texture handle");

    system.setOrigin(glm::vec3(1.0f, 2.0f, 3.0f));
    require(system.origin() == glm::vec3(1.0f, 2.0f, 3.0f), "setOrigin should store valid origin");
    system.setOrigin(glm::vec3(std::numeric_limits<float>::infinity(), 0.0f, 0.0f));
    require(system.origin() == glm::vec3(1.0f, 0.0f, 0.0f), "setOrigin should replace non-finite components with previous origin");

    system.seed(42u);
    system.emit(32u);

    knot::PerspectiveCamera camera(glm::vec3(0.0f, 0.0f, 5.0f));
    require(!system.init(), "init() should return false safely without a GL context");
    system.update(0.016f);
    system.draw(camera, 16.0f / 9.0f);
    system.clear();
    system.shutdown();

    require(!system.isReady(), "System should remain unready after no-context calls");
    require(system.spawnCursor() == 0u, "clear() should reset spawn cursor");
}

void testMoveSemanticsAndSceneRegistration() {
    knot::GpuParticleSystemSettings settings;
    settings.maxParticles = 64;
    settings.emissionRate = 10.0f;

    knot::GpuParticleSystem original(settings);
    original.setOrigin(glm::vec3(4.0f, 5.0f, 6.0f));
    original.setBlendMode(knot::ParticleBlendMode::Additive);
    original.setTexture(9u);

    knot::GpuParticleSystem moved(std::move(original));
    require(moved.capacity() == 64, "Move constructor should preserve capacity");
    require(moved.origin() == glm::vec3(4.0f, 5.0f, 6.0f), "Move constructor should preserve origin");
    require(moved.blendMode() == knot::ParticleBlendMode::Additive, "Move constructor should preserve blendMode");
    require(moved.texture() == 9u, "Move constructor should preserve texture handle");
    require(original.texture() == 0u, "Moved-from system should reset texture handle");

    knot::Scene scene;
    auto gpuSystem = std::make_shared<knot::GpuParticleSystem>(settings);
    scene.addGpuParticleSystem(nullptr);
    require(scene.getGpuParticleSystems().empty(), "Null GPU particle system should be ignored");

    scene.addGpuParticleSystem(gpuSystem);
    require(scene.getGpuParticleSystems().size() == 1, "addGpuParticleSystem should register system");
    require(scene.getGpuParticleSystems()[0] == gpuSystem.get(), "getGpuParticleSystems should expose registered pointer");

    scene.update(0.016f);
    scene.clearGpuParticleSystems();
    require(scene.getGpuParticleSystems().empty(), "clearGpuParticleSystems should clear registered systems");

    scene.addGpuParticleSystem(gpuSystem);
    scene.clear();
    require(scene.getGpuParticleSystems().empty(), "Scene::clear should clear registered GPU particle systems");
}

} // namespace

int main() {
    try {
        testLayoutAndCompatibility();
        testSanitizationAndNoContextSafety();
        testMoveSemanticsAndSceneRegistration();
    } catch (const std::exception& e) {
        std::cerr << "[FAIL] " << e.what() << '\n';
        return 1;
    }

    std::cout << "[PASS] gpu_particle CPU tests\n";
    return 0;
}
