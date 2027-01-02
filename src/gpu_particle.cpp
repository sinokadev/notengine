// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 SinokaDev

#include <knot/gpu_particle.h>
#include <knot/logger.h>

#include <algorithm>
#include <cmath>
#include <string>

#include <glad/gl.h>
#include <GLFW/glfw3.h>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/type_ptr.hpp>

#include "GeneratedShaders.h"

namespace knot {
namespace {

constexpr GLuint kParticleSsboBinding = 3u;
constexpr std::uint32_t kWorkgroupSize = 256u;

float sanitizeFinite(float value, float fallback = 0.0f) {
    return std::isfinite(value) ? value : fallback;
}

glm::vec3 sanitizeFiniteVec3(const glm::vec3& value, const glm::vec3& fallback = glm::vec3(0.0f)) {
    return glm::vec3(sanitizeFinite(value.x, fallback.x), sanitizeFinite(value.y, fallback.y), sanitizeFinite(value.z, fallback.z));
}

glm::vec4 sanitizeFiniteVec4(const glm::vec4& value, const glm::vec4& fallback = glm::vec4(1.0f)) {
    return glm::vec4(sanitizeFinite(value.x, fallback.x), sanitizeFinite(value.y, fallback.y), sanitizeFinite(value.z, fallback.z),
                     sanitizeFinite(value.w, fallback.w));
}

glm::vec2 orderedNonNegativeRange(const glm::vec2& rawRange, float fallbackMin, float fallbackMax) {
    const float a = sanitizeFinite(rawRange.x, fallbackMin);
    const float b = sanitizeFinite(rawRange.y, fallbackMax);
    const float lo = std::max(0.0f, std::min(a, b));
    const float hi = std::max(0.0f, std::max(a, b));
    return glm::vec2(lo, hi);
}

GpuParticleSystemSettings sanitizeSettings(GpuParticleSystemSettings settings) {
    const EngineConfig& config = getEngineConfig();
    const unsigned int minCount = std::max(1u, config.particle_min_count);
    const unsigned int maxCount = std::max(minCount, config.particle_max_count);

    settings.maxParticles = std::clamp(settings.maxParticles, minCount, maxCount);
    settings.emissionRate = std::max(0.0f, sanitizeFinite(settings.emissionRate, 0.0f));
    settings.spawnHalfExtents = glm::max(sanitizeFiniteVec3(settings.spawnHalfExtents), glm::vec3(0.0f));
    settings.lifetimeRange = glm::max(orderedNonNegativeRange(settings.lifetimeRange, 1.0f, 2.0f), glm::vec2(1.0e-4f));
    settings.speedRange = orderedNonNegativeRange(settings.speedRange, 1.0f, 2.0f);
    settings.direction = sanitizeFiniteVec3(settings.direction, glm::vec3(0.0f, -1.0f, 0.0f));
    settings.directionJitter = std::clamp(sanitizeFinite(settings.directionJitter, 0.0f), 0.0f, glm::pi<float>());
    settings.gravity = sanitizeFiniteVec3(settings.gravity);
    settings.wind = sanitizeFiniteVec3(settings.wind);
    settings.drag = std::max(0.0f, sanitizeFinite(settings.drag, 0.0f));
    settings.sizeRange = orderedNonNegativeRange(settings.sizeRange, 0.1f, 0.1f);
    settings.color = sanitizeFiniteVec4(settings.color, glm::vec4(1.0f));

    if (settings.blendMode != ParticleBlendMode::Additive) {
        settings.blendMode = ParticleBlendMode::Alpha;
    }

    return settings;
}

GLuint compileShaderStage(GLenum stage, const char* source, const char* label) {
    if (!source) {
        log::shader("GPUParticle").error(std::string("Missing GPU particle shader source (") + label + ")");
        return 0;
    }

    GLuint shader = glCreateShader(stage);

    if (shader == 0) {
        log::shader("GPUParticle").error(std::string("Failed to create shader object (") + label + ")");
        return 0;
    }

    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);

    GLint compiled = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);

    if (!compiled) {
        GLint logLen = 0;
        glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &logLen);
        std::string infoLog(static_cast<std::size_t>(std::max(logLen, 1)), '\0');
        glGetShaderInfoLog(shader, logLen, nullptr, infoLog.data());

        log::shader("GPUParticle").error(std::string("GPU particle shader compile failed (") + label + "): " + infoLog);
        glDeleteShader(shader);
        return 0;
    }

    return shader;
}

GLuint linkComputeProgram(const char* source, const char* label) {
    GLuint shader = compileShaderStage(GL_COMPUTE_SHADER, source, label);

    if (shader == 0) {
        return 0;
    }

    GLuint program = glCreateProgram();

    if (program == 0) {
        glDeleteShader(shader);
        return 0;
    }

    glAttachShader(program, shader);
    glLinkProgram(program);
    glDeleteShader(shader);

    GLint linked = GL_FALSE;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);

    if (!linked) {
        GLint logLen = 0;
        glGetProgramiv(program, GL_INFO_LOG_LENGTH, &logLen);
        std::string infoLog(static_cast<std::size_t>(std::max(logLen, 1)), '\0');
        glGetProgramInfoLog(program, logLen, nullptr, infoLog.data());

        log::shader("GPUParticle").error(std::string("GPU particle compute program link failed (") + label + "): " + infoLog);
        glDeleteProgram(program);
        return 0;
    }

    return program;
}

GLuint linkGraphicsProgram(const char* vertSource, const char* fragSource, const char* label) {
    GLuint vertShader = compileShaderStage(GL_VERTEX_SHADER, vertSource, label);

    if (vertShader == 0) {
        return 0;
    }

    GLuint fragShader = compileShaderStage(GL_FRAGMENT_SHADER, fragSource, label);

    if (fragShader == 0) {
        glDeleteShader(vertShader);
        return 0;
    }

    GLuint program = glCreateProgram();

    if (program == 0) {
        glDeleteShader(vertShader);
        glDeleteShader(fragShader);
        return 0;
    }

    glAttachShader(program, vertShader);
    glAttachShader(program, fragShader);
    glLinkProgram(program);

    glDeleteShader(vertShader);
    glDeleteShader(fragShader);

    GLint linked = GL_FALSE;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);

    if (!linked) {
        GLint logLen = 0;
        glGetProgramiv(program, GL_INFO_LOG_LENGTH, &logLen);
        std::string infoLog(static_cast<std::size_t>(std::max(logLen, 1)), '\0');
        glGetProgramInfoLog(program, logLen, nullptr, infoLog.data());

        log::shader("GPUParticle").error(std::string("GPU particle render program link failed (") + label + "): " + infoLog);
        glDeleteProgram(program);
        return 0;
    }

    return program;
}

void clearSsbo(GLuint ssbo) {
    if (ssbo == 0) {
        return;
    }

    GLint previousSsbo = 0;
    glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING, &previousSsbo);

    const GLuint zero = 0u;
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, ssbo);
    glClearBufferData(GL_SHADER_STORAGE_BUFFER, GL_R32UI, GL_RED_INTEGER, GL_UNSIGNED_INT, &zero);
    glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT | GL_BUFFER_UPDATE_BARRIER_BIT);

    glBindBuffer(GL_SHADER_STORAGE_BUFFER, static_cast<GLuint>(previousSsbo));
}

void allocateAndClearSsbo(GLuint ssbo, std::uint32_t maxParticles) {
    if (ssbo == 0 || maxParticles == 0) {
        return;
    }

    GLint previousSsbo = 0;
    glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING, &previousSsbo);

    const GLsizeiptr bufferBytes = static_cast<GLsizeiptr>(static_cast<std::size_t>(maxParticles) * sizeof(GpuParticle));
    const GLuint zero = 0u;

    glBindBuffer(GL_SHADER_STORAGE_BUFFER, ssbo);
    glBufferData(GL_SHADER_STORAGE_BUFFER, bufferBytes, nullptr, GL_DYNAMIC_COPY);
    glClearBufferData(GL_SHADER_STORAGE_BUFFER, GL_R32UI, GL_RED_INTEGER, GL_UNSIGNED_INT, &zero);
    glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT | GL_BUFFER_UPDATE_BARRIER_BIT);

    glBindBuffer(GL_SHADER_STORAGE_BUFFER, static_cast<GLuint>(previousSsbo));
}

} // namespace

GpuParticleSystem::GpuParticleSystem(const GpuParticleSystemSettings& settings) : settings_(sanitizeSettings(settings)) {
}

GpuParticleSystem::GpuParticleSystem(const ParticleSystemSettings& settings) {
    GpuParticleSystemSettings gpuSettings{};
    static_cast<ParticleSystemSettings&>(gpuSettings) = settings;
    settings_ = sanitizeSettings(gpuSettings);
}

GpuParticleSystem::~GpuParticleSystem() {
    shutdown();
}

GpuParticleSystem::GpuParticleSystem(GpuParticleSystem&& other) noexcept
    : settings_(other.settings_), origin_(other.origin_), seed_(other.seed_), frameIndex_(other.frameIndex_), spawnCursor_(other.spawnCursor_),
      pendingBurst_(other.pendingBurst_), emissionAccumulator_(other.emissionAccumulator_), ssbo_(other.ssbo_), vao_(other.vao_),
      spawnProgram_(other.spawnProgram_), updateProgram_(other.updateProgram_), renderProgram_(other.renderProgram_), texture_(other.texture_),
      spawnUniforms_(other.spawnUniforms_), updateUniforms_(other.updateUniforms_), renderUniforms_(other.renderUniforms_), ready_(other.ready_),
      initFailed_(other.initFailed_), paused_(other.paused_), ssboDirty_(other.ssboDirty_), ssboClearPending_(other.ssboClearPending_) {
    other.resetMovedFrom();
}

GpuParticleSystem& GpuParticleSystem::operator=(GpuParticleSystem&& other) noexcept {
    if (this == &other) {
        return *this;
    }

    shutdown();

    settings_ = other.settings_;
    origin_ = other.origin_;
    seed_ = other.seed_;
    frameIndex_ = other.frameIndex_;
    spawnCursor_ = other.spawnCursor_;
    pendingBurst_ = other.pendingBurst_;
    emissionAccumulator_ = other.emissionAccumulator_;
    ssbo_ = other.ssbo_;
    vao_ = other.vao_;
    spawnProgram_ = other.spawnProgram_;
    updateProgram_ = other.updateProgram_;
    renderProgram_ = other.renderProgram_;
    texture_ = other.texture_;
    spawnUniforms_ = other.spawnUniforms_;
    updateUniforms_ = other.updateUniforms_;
    renderUniforms_ = other.renderUniforms_;
    ready_ = other.ready_;
    initFailed_ = other.initFailed_;
    paused_ = other.paused_;
    ssboDirty_ = other.ssboDirty_;
    ssboClearPending_ = other.ssboClearPending_;

    other.resetMovedFrom();
    return *this;
}

void GpuParticleSystem::resetMovedFrom() noexcept {
    ssbo_ = 0;
    vao_ = 0;
    spawnProgram_ = 0;
    updateProgram_ = 0;
    renderProgram_ = 0;
    texture_ = 0;
    spawnUniforms_ = SpawnUniforms{};
    updateUniforms_ = UpdateUniforms{};
    renderUniforms_ = RenderUniforms{};
    spawnCursor_ = 0u;
    pendingBurst_ = 0u;
    emissionAccumulator_ = 0.0f;
    ready_ = false;
    initFailed_ = false;
    paused_ = false;
    ssboDirty_ = false;
    ssboClearPending_ = false;
}

void GpuParticleSystem::syncSsboState() const {
    if (!ready_ || ssbo_ == 0 || glfwGetCurrentContext() == nullptr) {
        return;
    }
    if (ssboDirty_) {
        allocateAndClearSsbo(ssbo_, settings_.maxParticles);
        ssboDirty_ = false;
        ssboClearPending_ = false;
    } else if (ssboClearPending_) {
        clearSsbo(ssbo_);
        ssboClearPending_ = false;
    }
}

bool GpuParticleSystem::init() {
    if (ready_) {
        return true;
    }

    if (glfwGetCurrentContext() == nullptr || glDispatchCompute == nullptr || glBindBufferBase == nullptr || glClearBufferData == nullptr) {
        return false;
    }

    spawnProgram_ = linkComputeProgram(Shaders::particle_spawn_comp, "particle_spawn.comp");
    updateProgram_ = linkComputeProgram(Shaders::particle_update_comp, "particle_update.comp");
    renderProgram_ = linkGraphicsProgram(Shaders::particle_gpu_vert, Shaders::particle_gpu_frag, "particle_gpu");

    if (spawnProgram_ == 0 || updateProgram_ == 0 || renderProgram_ == 0) {
        shutdown();
        initFailed_ = true;
        return false;
    }

    cacheUniformLocations();

    GLint previousVao = 0;
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &previousVao);

    glGenVertexArrays(1, &vao_);
    glGenBuffers(1, &ssbo_);

    if (vao_ == 0 || ssbo_ == 0) {
        glBindVertexArray(static_cast<GLuint>(previousVao));
        shutdown();
        initFailed_ = true;
        return false;
    }

    allocateAndClearSsbo(ssbo_, settings_.maxParticles);
    glBindVertexArray(static_cast<GLuint>(previousVao));

    spawnCursor_ = 0u;
    frameIndex_ = 0u;
    ready_ = true;
    initFailed_ = false;
    return true;
}

void GpuParticleSystem::shutdown() {
    const bool hasContext = (glfwGetCurrentContext() != nullptr);

    if (spawnProgram_ != 0) {
        if (hasContext) {
            glDeleteProgram(spawnProgram_);
        }

        spawnProgram_ = 0;
    }

    if (updateProgram_ != 0) {
        if (hasContext) {
            glDeleteProgram(updateProgram_);
        }

        updateProgram_ = 0;
    }

    if (renderProgram_ != 0) {
        if (hasContext) {
            glDeleteProgram(renderProgram_);
        }

        renderProgram_ = 0;
    }

    if (ssbo_ != 0) {
        if (hasContext) {
            glDeleteBuffers(1, &ssbo_);
        }

        ssbo_ = 0;
    }

    if (vao_ != 0) {
        if (hasContext) {
            glDeleteVertexArrays(1, &vao_);
        }

        vao_ = 0;
    }

    spawnUniforms_ = SpawnUniforms{};
    updateUniforms_ = UpdateUniforms{};
    renderUniforms_ = RenderUniforms{};
    ready_ = false;
    initFailed_ = false;
    paused_ = false;
}

void GpuParticleSystem::cacheUniformLocations() {
    spawnUniforms_.maxParticles = glGetUniformLocation(spawnProgram_, "u_MaxParticles");
    spawnUniforms_.spawnCursor = glGetUniformLocation(spawnProgram_, "u_SpawnCursor");
    spawnUniforms_.spawnCount = glGetUniformLocation(spawnProgram_, "u_SpawnCount");
    spawnUniforms_.seed = glGetUniformLocation(spawnProgram_, "u_Seed");
    spawnUniforms_.frameIndex = glGetUniformLocation(spawnProgram_, "u_FrameIndex");
    spawnUniforms_.origin = glGetUniformLocation(spawnProgram_, "u_Origin");
    spawnUniforms_.spawnHalfExtents = glGetUniformLocation(spawnProgram_, "u_SpawnHalfExtents");
    spawnUniforms_.direction = glGetUniformLocation(spawnProgram_, "u_Direction");
    spawnUniforms_.directionJitter = glGetUniformLocation(spawnProgram_, "u_DirectionJitter");
    spawnUniforms_.speedRange = glGetUniformLocation(spawnProgram_, "u_SpeedRange");
    spawnUniforms_.lifetimeRange = glGetUniformLocation(spawnProgram_, "u_LifetimeRange");
    spawnUniforms_.sizeRange = glGetUniformLocation(spawnProgram_, "u_SizeRange");
    spawnUniforms_.color = glGetUniformLocation(spawnProgram_, "u_Color");

    updateUniforms_.maxParticles = glGetUniformLocation(updateProgram_, "u_MaxParticles");
    updateUniforms_.deltaTime = glGetUniformLocation(updateProgram_, "u_DeltaTime");
    updateUniforms_.gravity = glGetUniformLocation(updateProgram_, "u_Gravity");
    updateUniforms_.wind = glGetUniformLocation(updateProgram_, "u_Wind");
    updateUniforms_.drag = glGetUniformLocation(updateProgram_, "u_Drag");

    renderUniforms_.view = glGetUniformLocation(renderProgram_, "u_View");
    renderUniforms_.projection = glGetUniformLocation(renderProgram_, "u_Projection");
    renderUniforms_.texture = glGetUniformLocation(renderProgram_, "u_ParticleTex");
    renderUniforms_.hasTexture = glGetUniformLocation(renderProgram_, "u_HasTexture");
}

void GpuParticleSystem::update(float dt) {
    if (paused_ || !std::isfinite(dt) || dt <= 0.0f) {
        return;
    }

    if (!ready_) {
        if (initFailed_ || !init()) {
            return;
        }
    }

    if (glfwGetCurrentContext() == nullptr || settings_.maxParticles == 0) {
        return;
    }

    syncSsboState();

    const EngineConfig& config = getEngineConfig();
    const float maxDeltaTime =
        std::isfinite(config.particle_max_delta_time) && config.particle_max_delta_time > 0.0f ? config.particle_max_delta_time : 0.25f;
    const float clampedDt = std::min(dt, maxDeltaTime);

    const double accumulated = static_cast<double>(std::isfinite(emissionAccumulator_) ? emissionAccumulator_ : 0.0f) +
                               static_cast<double>(settings_.emissionRate) * static_cast<double>(clampedDt);
    std::uint64_t rateSpawn = 0u;
    if (accumulated >= 1.0) {
        const double maxSpawn = static_cast<double>(settings_.maxParticles);
        if (accumulated >= maxSpawn) {
            rateSpawn = settings_.maxParticles;
            emissionAccumulator_ = 0.0f;
        } else {
            const double whole = std::floor(accumulated);
            rateSpawn = static_cast<std::uint64_t>(whole);
            emissionAccumulator_ = static_cast<float>(accumulated - whole);
        }
    } else {
        emissionAccumulator_ = static_cast<float>(std::max(0.0, accumulated));
    }

    const std::uint64_t requestedSpawn = rateSpawn + static_cast<std::uint64_t>(pendingBurst_);
    pendingBurst_ = 0u;

    const std::uint32_t spawnCount = static_cast<std::uint32_t>(std::min<std::uint64_t>(requestedSpawn, settings_.maxParticles));

    GLint previousProgram = 0;
    GLint previousGenericSsbo = 0;
    GLint previousIndexedSsbo = 0;

    glGetIntegerv(GL_CURRENT_PROGRAM, &previousProgram);
    glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING, &previousGenericSsbo);
    glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING, kParticleSsboBinding, &previousIndexedSsbo);

    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, kParticleSsboBinding, ssbo_);

    if (spawnCount > 0u) {
        glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT | GL_VERTEX_ATTRIB_ARRAY_BARRIER_BIT);

        glUseProgram(spawnProgram_);

        glUniform1ui(spawnUniforms_.maxParticles, settings_.maxParticles);
        glUniform1ui(spawnUniforms_.spawnCursor, spawnCursor_);
        glUniform1ui(spawnUniforms_.spawnCount, spawnCount);
        glUniform1ui(spawnUniforms_.seed, seed_);
        glUniform1ui(spawnUniforms_.frameIndex, frameIndex_);

        glUniform3fv(spawnUniforms_.origin, 1, glm::value_ptr(origin_));
        glUniform3fv(spawnUniforms_.spawnHalfExtents, 1, glm::value_ptr(settings_.spawnHalfExtents));
        glUniform3fv(spawnUniforms_.direction, 1, glm::value_ptr(settings_.direction));
        glUniform1f(spawnUniforms_.directionJitter, settings_.directionJitter);
        glUniform2fv(spawnUniforms_.speedRange, 1, glm::value_ptr(settings_.speedRange));
        glUniform2fv(spawnUniforms_.lifetimeRange, 1, glm::value_ptr(settings_.lifetimeRange));
        glUniform2fv(spawnUniforms_.sizeRange, 1, glm::value_ptr(settings_.sizeRange));
        glUniform4fv(spawnUniforms_.color, 1, glm::value_ptr(settings_.color));

        const GLuint spawnGroups = (spawnCount + kWorkgroupSize - 1u) / kWorkgroupSize;
        glDispatchCompute(spawnGroups, 1u, 1u);
        glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT | GL_VERTEX_ATTRIB_ARRAY_BARRIER_BIT);

        spawnCursor_ = (spawnCursor_ + spawnCount) % settings_.maxParticles;
    }

    glUseProgram(updateProgram_);

    glUniform1ui(updateUniforms_.maxParticles, settings_.maxParticles);
    glUniform1f(updateUniforms_.deltaTime, clampedDt);
    glUniform3fv(updateUniforms_.gravity, 1, glm::value_ptr(settings_.gravity));
    glUniform3fv(updateUniforms_.wind, 1, glm::value_ptr(settings_.wind));
    glUniform1f(updateUniforms_.drag, settings_.drag);

    const GLuint updateGroups = (settings_.maxParticles + kWorkgroupSize - 1u) / kWorkgroupSize;
    glDispatchCompute(updateGroups, 1u, 1u);
    glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT | GL_VERTEX_ATTRIB_ARRAY_BARRIER_BIT);

    ++frameIndex_;

    glUseProgram(static_cast<GLuint>(previousProgram));
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, kParticleSsboBinding, static_cast<GLuint>(previousIndexedSsbo));
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, static_cast<GLuint>(previousGenericSsbo));
}

void GpuParticleSystem::draw(const Camera& camera, float aspectRatio) const {
    if (!ready_ || settings_.maxParticles == 0 || glfwGetCurrentContext() == nullptr) {
        return;
    }

    syncSsboState();

    // Save GL state borrowed by the GPU billboard draw pass.
    GLint previousProgram = 0;
    GLint previousVao = 0;
    GLint previousGenericSsbo = 0;
    GLint previousIndexedSsbo = 0;
    GLint previousActiveTexture = GL_TEXTURE0;
    GLint previousTexture0 = 0;

    GLint previousSrcRgb = GL_SRC_ALPHA;
    GLint previousDstRgb = GL_ONE_MINUS_SRC_ALPHA;
    GLint previousSrcAlpha = GL_SRC_ALPHA;
    GLint previousDstAlpha = GL_ONE_MINUS_SRC_ALPHA;
    GLint previousEqRgb = GL_FUNC_ADD;
    GLint previousEqAlpha = GL_FUNC_ADD;

    GLboolean depthWriteWasEnabled = GL_TRUE;
    const GLboolean depthTestWasEnabled = glIsEnabled(GL_DEPTH_TEST);
    const GLboolean cullFaceWasEnabled = glIsEnabled(GL_CULL_FACE);
    const GLboolean blendWasEnabled = glIsEnabled(GL_BLEND);

    glGetIntegerv(GL_CURRENT_PROGRAM, &previousProgram);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &previousVao);
    glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING, &previousGenericSsbo);
    glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING, kParticleSsboBinding, &previousIndexedSsbo);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &previousActiveTexture);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &previousTexture0);

    glGetIntegerv(GL_BLEND_SRC_RGB, &previousSrcRgb);
    glGetIntegerv(GL_BLEND_DST_RGB, &previousDstRgb);
    glGetIntegerv(GL_BLEND_SRC_ALPHA, &previousSrcAlpha);
    glGetIntegerv(GL_BLEND_DST_ALPHA, &previousDstAlpha);
    glGetIntegerv(GL_BLEND_EQUATION_RGB, &previousEqRgb);
    glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &previousEqAlpha);
    glGetBooleanv(GL_DEPTH_WRITEMASK, &depthWriteWasEnabled);

    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);

    if (settings_.blendMode == ParticleBlendMode::Additive) {
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE, GL_ZERO, GL_ONE);
    } else {
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    }

    glUseProgram(renderProgram_);

    const glm::mat4 view = camera.getViewMatrix();
    const glm::mat4 projection = camera.getProjectionMatrix(aspectRatio);

    glUniformMatrix4fv(renderUniforms_.view, 1, GL_FALSE, glm::value_ptr(view));
    glUniformMatrix4fv(renderUniforms_.projection, 1, GL_FALSE, glm::value_ptr(projection));

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, texture_);
    glUniform1i(renderUniforms_.texture, 0);
    glUniform1i(renderUniforms_.hasTexture, texture_ != 0 ? 1 : 0);

    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, kParticleSsboBinding, ssbo_);
    glBindVertexArray(vao_);

    glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, static_cast<GLsizei>(settings_.maxParticles));

    // Restore borrowed GL state.
    glBindVertexArray(static_cast<GLuint>(previousVao));
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, kParticleSsboBinding, static_cast<GLuint>(previousIndexedSsbo));
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, static_cast<GLuint>(previousGenericSsbo));
    glUseProgram(static_cast<GLuint>(previousProgram));

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(previousTexture0));
    glActiveTexture(static_cast<GLenum>(previousActiveTexture));

    glBlendEquationSeparate(static_cast<GLenum>(previousEqRgb), static_cast<GLenum>(previousEqAlpha));
    glBlendFuncSeparate(static_cast<GLenum>(previousSrcRgb), static_cast<GLenum>(previousDstRgb), static_cast<GLenum>(previousSrcAlpha),
                        static_cast<GLenum>(previousDstAlpha));

    if (!blendWasEnabled) {
        glDisable(GL_BLEND);
    }

    glDepthMask(depthWriteWasEnabled);

    if (cullFaceWasEnabled) {
        glEnable(GL_CULL_FACE);
    } else {
        glDisable(GL_CULL_FACE);
    }

    if (!depthTestWasEnabled) {
        glDisable(GL_DEPTH_TEST);
    }
}

void GpuParticleSystem::emit(std::uint32_t count) {
    if (count == 0u) {
        return;
    }

    const std::uint64_t total = static_cast<std::uint64_t>(pendingBurst_) + static_cast<std::uint64_t>(count);
    pendingBurst_ = static_cast<std::uint32_t>(std::min<std::uint64_t>(total, settings_.maxParticles));
}

void GpuParticleSystem::clear() {
    spawnCursor_ = 0u;
    pendingBurst_ = 0u;
    emissionAccumulator_ = 0.0f;

    if (ready_ && ssbo_ != 0) {
        if (glfwGetCurrentContext() != nullptr) {
            clearSsbo(ssbo_);
            ssboClearPending_ = false;
        } else {
            ssboClearPending_ = true;
        }
    }
}

void GpuParticleSystem::seed(std::uint32_t value) {
    seed_ = value;
}

void GpuParticleSystem::setOrigin(const glm::vec3& origin) {
    origin_ = sanitizeFiniteVec3(origin, origin_);
}

void GpuParticleSystem::setSettings(const GpuParticleSystemSettings& settings) {
    const GpuParticleSystemSettings sanitized = sanitizeSettings(settings);
    const bool capacityChanged = (sanitized.maxParticles != settings_.maxParticles);

    settings_ = sanitized;

    if (capacityChanged) {
        spawnCursor_ = 0u;
        pendingBurst_ = 0u;
        emissionAccumulator_ = 0.0f;

        if (ready_ && ssbo_ != 0) {
            if (glfwGetCurrentContext() != nullptr) {
                allocateAndClearSsbo(ssbo_, settings_.maxParticles);
                ssboDirty_ = false;
                ssboClearPending_ = false;
            } else {
                ssboDirty_ = true;
            }
        }
    }
}

void GpuParticleSystem::setSettings(const ParticleSystemSettings& settings) {
    GpuParticleSystemSettings gpuSettings{};
    static_cast<ParticleSystemSettings&>(gpuSettings) = settings;
    gpuSettings.blendMode = settings_.blendMode;
    setSettings(gpuSettings);
}

void GpuParticleSystem::setBlendMode(ParticleBlendMode mode) {
    settings_.blendMode = (mode == ParticleBlendMode::Additive) ? ParticleBlendMode::Additive : ParticleBlendMode::Alpha;
}

} // namespace knot
