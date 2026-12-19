// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 SinokaDev

#include <cmath>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <vector>

#include <glad/gl.h>
#include <GLFW/glfw3.h>
#include <knot/gpu_particle.h>
#include <knot/renderer.h>
#include <knot/scene.h>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

std::vector<knot::GpuParticle> readParticles(const knot::GpuParticleSystem& system) {
    std::vector<knot::GpuParticle> out(system.capacity());
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, system.ssbo());
    glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, static_cast<GLsizeiptr>(out.size() * sizeof(knot::GpuParticle)), out.data());
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
    return out;
}

int countAlive(const std::vector<knot::GpuParticle>& particles) {
    int alive = 0;

    for (const auto& p : particles) {
        if (p.lifetimeAlive.y > 0.5f) {
            ++alive;
        }
    }

    return alive;
}

void runTests() {
    knot::GpuParticleSystemSettings settings;
    settings.maxParticles = 64;
    settings.emissionRate = 0.0f;
    settings.spawnHalfExtents = glm::vec3(0.5f);
    settings.lifetimeRange = glm::vec2(0.5f, 0.5f);
    settings.speedRange = glm::vec2(1.0f, 2.0f);
    settings.direction = glm::vec3(0.0f, 1.0f, 0.0f);
    settings.directionJitter = 0.3f;
    settings.gravity = glm::vec3(0.0f, -9.81f, 0.0f);
    settings.wind = glm::vec3(1.0f, 0.0f, 0.0f);
    settings.drag = 0.2f;
    settings.sizeRange = glm::vec2(0.1f, 0.2f);
    settings.color = glm::vec4(0.3f, 0.7f, 1.0f, 1.0f);
    settings.blendMode = knot::ParticleBlendMode::Alpha;

    auto system = std::make_shared<knot::GpuParticleSystem>(settings);
    system->seed(12345u);
    system->setOrigin(glm::vec3(0.0f, 1.0f, 0.0f));

    require(system->init(), "GpuParticleSystem::init() failed");
    require(system->isReady(), "GpuParticleSystem should be ready after init()");
    require(system->ssbo() != 0, "SSBO handle should be non-zero after init()");
    require(glGetError() == GL_NO_ERROR, "GL error after GpuParticleSystem::init()");

    // Emit 16 particles and step once.
    system->emit(16u);
    system->update(0.1f);
    require(glGetError() == GL_NO_ERROR, "GL error after spawn+update");
    require(system->spawnCursor() == 16u, "spawnCursor should advance by emitted count");

    auto particles = readParticles(*system);
    require(countAlive(particles) == 16, "Expected 16 alive particles after emitting 16");

    for (std::size_t i = 0; i < 16; ++i) {
        const auto& p = particles[i];
        require(std::fabs(p.velocityAge.w - 0.1f) < 1.0e-3f, "Particle age should advance by dt");
        require(std::isfinite(p.positionSize.x) && std::isfinite(p.positionSize.y) && std::isfinite(p.positionSize.z),
                "Particle position must be finite");
        require(p.positionSize.w >= 0.099f && p.positionSize.w <= 0.201f, "Particle size must be within sizeRange");
    }

    // Ring-buffer wraparound: emit 56 more (16 + 56 = 72 -> wraps to cursor 8).
    system->emit(56u);
    system->update(0.05f);
    require(system->spawnCursor() == 8u, "spawnCursor should wrap around maxParticles");

    particles = readParticles(*system);
    require(countAlive(particles) == 64, "All 64 ring-buffer slots should be alive after wraparound");

    // Advance past lifetime so every particle expires.
    for (int i = 0; i < 10; ++i) {
        system->update(0.1f);
    }

    particles = readParticles(*system);
    require(countAlive(particles) == 0, "All particles should expire after exceeding lifetime");

    // Verify draw() in Alpha and Additive modes restores borrowed GL state.
    system->emit(12u);
    system->update(0.05f);

    GLuint sentinelVao = 0;
    GLuint sentinelSsbo = 0;
    glGenVertexArrays(1, &sentinelVao);
    glGenBuffers(1, &sentinelSsbo);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, sentinelSsbo);
    glBufferData(GL_SHADER_STORAGE_BUFFER, 64, nullptr, GL_STATIC_COPY);

    glBindVertexArray(sentinelVao);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 3, sentinelSsbo);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glEnable(GL_CULL_FACE);
    glDisable(GL_BLEND);
    glBlendFuncSeparate(GL_ONE, GL_ZERO, GL_ONE, GL_ZERO);

    knot::PerspectiveCamera camera(glm::vec3(0.0f, 1.0f, 5.0f));
    system->draw(camera, 1.0f);
    system->setBlendMode(knot::ParticleBlendMode::Additive);
    system->draw(camera, 1.0f);

    require(glGetError() == GL_NO_ERROR, "GL error after GpuParticleSystem::draw()");

    GLint restoredVao = 0;
    GLint restoredSsbo3 = 0;
    GLint restoredSrcRgb = 0;
    GLint restoredDstRgb = 0;
    GLboolean restoredDepthMask = GL_FALSE;

    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &restoredVao);
    glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING, 3, &restoredSsbo3);
    glGetIntegerv(GL_BLEND_SRC_RGB, &restoredSrcRgb);
    glGetIntegerv(GL_BLEND_DST_RGB, &restoredDstRgb);
    glGetBooleanv(GL_DEPTH_WRITEMASK, &restoredDepthMask);

    require(static_cast<GLuint>(restoredVao) == sentinelVao, "draw() should restore VAO binding");
    require(static_cast<GLuint>(restoredSsbo3) == sentinelSsbo, "draw() should restore SSBO binding 3");
    require(glIsEnabled(GL_DEPTH_TEST) == GL_FALSE, "draw() should restore GL_DEPTH_TEST");
    require(restoredDepthMask == GL_TRUE, "draw() should restore depth write mask");
    require(glIsEnabled(GL_CULL_FACE) == GL_TRUE, "draw() should restore GL_CULL_FACE");
    require(glIsEnabled(GL_BLEND) == GL_FALSE, "draw() should restore GL_BLEND");
    require(restoredSrcRgb == GL_ONE && restoredDstRgb == GL_ZERO, "draw() should restore blend function");

    glBindVertexArray(0);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 3, 0);
    glDeleteBuffers(1, &sentinelSsbo);
    glDeleteVertexArrays(1, &sentinelVao);

    // Verify optional 2D texture binding and restoration of active texture unit and slot 0 binding.
    GLuint sentinelTex = 0;
    GLuint particleTex = 0;
    const unsigned char whitePixels[16] = {
        255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
    };

    glGenTextures(1, &sentinelTex);
    glGenTextures(1, &particleTex);

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, particleTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, whitePixels);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

    glBindTexture(GL_TEXTURE_2D, sentinelTex);
    glActiveTexture(GL_TEXTURE1);

    system->setTexture(particleTex);
    system->draw(camera, 1.0f);
    require(glGetError() == GL_NO_ERROR, "GL error after textured GpuParticleSystem::draw()");

    GLint restoredActiveTexture = 0;
    GLint restoredTex0 = 0;
    glGetIntegerv(GL_ACTIVE_TEXTURE, &restoredActiveTexture);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &restoredTex0);

    require(restoredActiveTexture == GL_TEXTURE1, "draw() should restore GL_ACTIVE_TEXTURE");
    require(static_cast<GLuint>(restoredTex0) == sentinelTex, "draw() should restore GL_TEXTURE0 2D texture binding");

    glBindTexture(GL_TEXTURE_2D, 0);
    glDeleteTextures(1, &sentinelTex);
    system->setTexture(0);
    glDeleteTextures(1, &particleTex);

    // End-to-end Scene + Renderer integration check.
    knot::runtime_settings.shadow = false;
    knot::runtime_settings.ssao = false;
    knot::runtime_settings.ssgi = false;
    knot::runtime_settings.ssr = false;
    knot::runtime_settings.skymap = false;

    knot::Scene scene;
    auto sceneCamera = std::make_shared<knot::PerspectiveCamera>(glm::vec3(0.0f, 1.0f, 5.0f));
    scene.setCamera(sceneCamera);
    scene.addGpuParticleSystem(system);
    scene.update(0.016f);

    auto& renderer = knot::Renderer::get();
    renderer.beginFrame(64, 64, 0.016f);
    require(static_cast<bool>(renderer.renderScene(scene, 1.0f)), "Renderer::renderScene with GpuParticleSystem failed");
    require(glGetError() == GL_NO_ERROR, "GL error after renderScene with GpuParticleSystem");

    system->clear();
    require(countAlive(readParticles(*system)) == 0, "clear() should zero all particles on GPU");
}

} // namespace

int main() {
    if (!glfwInit()) {
        std::cerr << "[FAIL] GLFW initialization failed\n";
        return 1;
    }

    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);

    auto* window = glfwCreateWindow(64, 64, "GPU particle GL test", nullptr, nullptr);

    if (!window) {
        std::cerr << "[FAIL] OpenGL 4.3 context creation failed\n";
        glfwTerminate();
        return 1;
    }

    glfwMakeContextCurrent(window);

    int result = 0;
    auto& renderer = knot::Renderer::get();

    try {
        require(static_cast<bool>(renderer.init(glfwGetProcAddress)), "Renderer initialization failed");
        runTests();
        std::cout << "[PASS] gpu_particle_gl tests\n";
    } catch (const std::exception& e) {
        std::cerr << "[FAIL] " << e.what() << '\n';
        result = 1;
    }

    renderer.shutdown();
    glfwDestroyWindow(window);
    glfwTerminate();
    return result;
}
