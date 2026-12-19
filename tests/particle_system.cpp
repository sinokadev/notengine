// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 SinokaDev

#include <cmath>
#include <cstring>
#include <iostream>
#include <limits>
#include <stdexcept>

#include <glm/glm.hpp>
#include <knot/particle.h>
#include <knot/state.h>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

bool nearEqual(float a, float b, float eps = 1e-4f) {
    return std::fabs(a - b) <= eps;
}

bool isFiniteVec3(const glm::vec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool bitEqualFloat(float a, float b) {
    return std::memcmp(&a, &b, sizeof(float)) == 0;
}

bool bitEqualParticle(const knot::Particle& a, const knot::Particle& b) {
    return bitEqualFloat(a.position.x, b.position.x) && bitEqualFloat(a.position.y, b.position.y) && bitEqualFloat(a.position.z, b.position.z) &&
           bitEqualFloat(a.velocity.x, b.velocity.x) && bitEqualFloat(a.velocity.y, b.velocity.y) && bitEqualFloat(a.velocity.z, b.velocity.z) &&
           bitEqualFloat(a.age, b.age) && bitEqualFloat(a.lifetime, b.lifetime) && bitEqualFloat(a.size, b.size) &&
           bitEqualFloat(a.color.r, b.color.r) && bitEqualFloat(a.color.g, b.color.g) && bitEqualFloat(a.color.b, b.color.b) &&
           bitEqualFloat(a.color.a, b.color.a);
}

void testSanitization() {
    knot::ParticleSystemSettings bad;
    bad.maxParticles = 0;
    bad.emissionRate = -50.0f;
    bad.drag = -2.0f;
    bad.lifetimeRange = glm::vec2(5.0f, 1.0f);
    bad.speedRange = glm::vec2(8.0f, 2.0f);
    bad.sizeRange = glm::vec2(3.0f, 0.5f);
    bad.direction = glm::vec3(0.0f);

    knot::ParticleSystem sys(bad);
    require(sys.capacity() >= knot::getEngineConfig().particle_min_count, "maxParticles=0 should clamp to particle_min_count");
    require(sys.settings().emissionRate >= 0.0f, "negative emissionRate should be sanitized");
    require(sys.settings().drag >= 0.0f, "negative drag should be sanitized");
    require(sys.settings().lifetimeRange.x <= sys.settings().lifetimeRange.y, "inverted lifetimeRange should be sanitized");
    require(sys.settings().speedRange.x <= sys.settings().speedRange.y, "inverted speedRange should be sanitized");
    require(sys.settings().sizeRange.x <= sys.settings().sizeRange.y, "inverted sizeRange should be sanitized");

    sys.update(0.1f);
    require(sys.aliveCount() == 0, "sanitized zero emissionRate should not spawn particles");

    // Zero direction falls back to a valid finite unit velocity on spawn.
    bad.emissionRate = 100.0f;
    bad.maxParticles = 1;
    bad.directionJitter = 0.0f;
    bad.speedRange = glm::vec2(2.0f, 2.0f);
    bad.gravity = glm::vec3(0.0f);
    bad.wind = glm::vec3(0.0f);
    bad.drag = 0.0f;
    sys.setSettings(bad);
    sys.update(0.01f);
    require(sys.aliveCount() == 1, "expected 1 particle spawned with zero direction fallback");
    require(isFiniteVec3(sys.particles()[0].velocity) && nearEqual(glm::length(sys.particles()[0].velocity), 2.0f),
            "zero direction should fall back to a valid unit direction when spawning");
}

void testDeterminism() {
    knot::ParticleSystemSettings settings;
    settings.maxParticles = 128;
    settings.emissionRate = 200.0f;
    settings.spawnHalfExtents = glm::vec3(2.0f, 1.0f, 2.0f);
    settings.lifetimeRange = glm::vec2(0.5f, 1.5f);
    settings.speedRange = glm::vec2(1.0f, 5.0f);
    settings.directionJitter = 0.5f;
    settings.gravity = glm::vec3(0.0f, -9.81f, 0.0f);
    settings.wind = glm::vec3(1.5f, 0.0f, -0.5f);
    settings.drag = 0.3f;

    knot::ParticleSystem a(settings);
    knot::ParticleSystem b(settings);
    a.seed(42);
    b.seed(42);

    const float steps[] = {0.016f, 0.033f, 0.2f, 0.01f, 0.15f};
    for (float dt : steps) {
        a.update(dt);
        b.update(dt);
        require(a.aliveCount() == b.aliveCount(), "deterministic systems should have matching aliveCount");
        for (std::size_t i = 0; i < a.aliveCount(); ++i) {
            require(bitEqualParticle(a.particles()[i], b.particles()[i]), "deterministic particles should be bit-equal");
        }
    }
}

void testEmissionCapacityAndClear() {
    knot::ParticleSystemSettings settings;
    settings.maxParticles = 10;
    settings.emissionRate = 100.0f;
    settings.lifetimeRange = glm::vec2(5.0f, 5.0f);

    knot::ParticleSystem sys(settings);
    sys.update(0.05f);
    require(sys.aliveCount() == 5, "expected 5 particles after 0.05s at 100/s");

    sys.update(0.2f);
    require(sys.aliveCount() == 10 && sys.aliveCount() <= sys.capacity(), "aliveCount must never exceed capacity");

    sys.clear();
    require(sys.aliveCount() == 0, "clear should remove all live particles");
    sys.update(0.005f);
    require(sys.aliveCount() == 0, "clear should drop pending emission accumulator");
}

void testIntegrationAndOrigin() {
    knot::ParticleSystemSettings settings;
    settings.maxParticles = 4;
    settings.emissionRate = 100.0f;
    settings.spawnHalfExtents = glm::vec3(0.0f);
    settings.lifetimeRange = glm::vec2(10.0f, 10.0f);
    settings.speedRange = glm::vec2(2.0f, 2.0f);
    settings.direction = glm::vec3(0.0f, -1.0f, 0.0f);
    settings.directionJitter = 0.0f;
    settings.gravity = glm::vec3(0.0f, -10.0f, 0.0f);
    settings.wind = glm::vec3(4.0f, 0.0f, 0.0f);
    settings.drag = 1.0f;

    knot::ParticleSystem sys(settings);
    sys.setOrigin(glm::vec3(1.0f, 2.0f, 3.0f));
    sys.update(0.01f);
    require(sys.aliveCount() == 1, "expected exactly 1 particle spawned");

    const knot::Particle& p0 = sys.particles()[0];
    require(p0.velocity.x > 0.0f, "wind should accelerate particle along +X");
    require(p0.velocity.y < -2.0f, "gravity should accelerate particle along -Y");
    require(p0.position.x > 1.0f && p0.position.y < 2.0f, "particle should advance from spawn origin");

    const glm::vec3 oldPos = p0.position;
    sys.setOrigin(glm::vec3(100.0f, 200.0f, 300.0f));
    sys.update(0.01f);
    require(sys.aliveCount() == 2, "expected second particle spawned at new origin");
    require(glm::length(sys.particles()[0].position - oldPos) < 1.0f, "setOrigin must not teleport already-live particles");
    require(sys.particles()[1].position.x >= 100.0f && sys.particles()[1].position.y <= 200.0f,
            "newly spawned particle should start at the updated origin");

    // Drag attenuation with zero gravity/wind.
    knot::ParticleSystemSettings dragSettings;
    dragSettings.maxParticles = 1;
    dragSettings.emissionRate = 100.0f;
    dragSettings.spawnHalfExtents = glm::vec3(0.0f);
    dragSettings.lifetimeRange = glm::vec2(5.0f, 5.0f);
    dragSettings.speedRange = glm::vec2(10.0f, 10.0f);
    dragSettings.direction = glm::vec3(1.0f, 0.0f, 0.0f);
    dragSettings.drag = 2.0f;

    knot::ParticleSystem dragSys(dragSettings);
    dragSys.update(0.01f);
    const float initialSpeed = glm::length(dragSys.particles()[0].velocity);
    dragSys.update(0.01f);
    const float laterSpeed = glm::length(dragSys.particles()[0].velocity);
    require(laterSpeed < initialSpeed && initialSpeed < 10.0f, "drag should attenuate particle velocity");
}

void testLifetimeRecyclingAndNormalizedAge() {
    knot::Particle p;
    p.lifetime = 2.0f;
    p.age = -1.0f;
    require(nearEqual(p.normalizedAge(), 0.0f), "normalizedAge should clamp negative age to 0");
    p.age = 0.0f;
    require(nearEqual(p.normalizedAge(), 0.0f), "normalizedAge at spawn should be 0");
    p.age = 1.0f;
    require(nearEqual(p.normalizedAge(), 0.5f), "normalizedAge at midpoint should be 0.5");
    p.age = 3.0f;
    require(nearEqual(p.normalizedAge(), 1.0f), "normalizedAge past lifetime should clamp to 1");
    p.lifetime = 0.0f;
    p.age = 0.0f;
    require(nearEqual(p.normalizedAge(), 1.0f), "normalizedAge with zero lifetime should return 1");

    knot::ParticleSystemSettings settings;
    settings.maxParticles = 16;
    settings.emissionRate = 100.0f;
    settings.lifetimeRange = glm::vec2(0.05f, 0.05f);

    knot::ParticleSystem sys(settings);
    sys.update(0.01f);
    require(sys.aliveCount() == 1, "expected 1 live particle");
    settings.emissionRate = 0.0f;
    sys.setSettings(settings);
    sys.update(0.1f);
    require(sys.aliveCount() == 0, "particle should expire after age >= lifetime");

    // Verify shrinking maxParticles truncates aliveCount.
    settings.maxParticles = 20;
    settings.emissionRate = 1000.0f;
    settings.lifetimeRange = glm::vec2(5.0f, 5.0f);
    sys.setSettings(settings);
    sys.update(0.02f);
    require(sys.aliveCount() == 20, "expected full pool of 20 particles");
    settings.maxParticles = 5;
    sys.setSettings(settings);
    require(sys.capacity() == 5 && sys.aliveCount() == 5, "shrinking maxParticles should truncate aliveCount");
}

void testInvalidDeltaTime() {
    knot::ParticleSystemSettings settings;
    settings.maxParticles = 8;
    settings.emissionRate = 100.0f;

    knot::ParticleSystem sys(settings);
    sys.update(0.0f);
    sys.update(-0.5f);
    sys.update(std::numeric_limits<float>::quiet_NaN());
    sys.update(std::numeric_limits<float>::infinity());
    sys.update(-std::numeric_limits<float>::infinity());
    require(sys.aliveCount() == 0, "non-positive and non-finite dt must be ignored");
}

} // namespace

int main() {
    try {
        testSanitization();
        testDeterminism();
        testEmissionCapacityAndClear();
        testIntegrationAndOrigin();
        testLifetimeRecyclingAndNormalizedAge();
        testInvalidDeltaTime();
        std::cout << "[PASS] ParticleSystem unit tests\n";
    } catch (const std::exception& error) {
        std::cerr << "[FAIL] " << error.what() << '\n';
        return 1;
    }
    return 0;
}
