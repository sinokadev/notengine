// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 SinokaDev

#pragma once

#include <cstddef>
#include <cstdint>

#include <glm/glm.hpp>
#include <knot/camera.h>
#include <knot/particle.h>

namespace knot {

/** @brief Blending mode used when rendering a GpuParticleSystem. */
enum class ParticleBlendMode {
    /** @brief Standard alpha blending (GL_SRC_ALPHA / GL_ONE_MINUS_SRC_ALPHA). */
    Alpha = 0,
    /** @brief Additive blending (GL_SRC_ALPHA / GL_ONE) for glows and sparks. */
    Additive = 1,
};

/** @brief Tuning settings for GpuParticleSystem, compatible with ParticleSystemSettings. */
struct GpuParticleSystemSettings : ParticleSystemSettings {
    /** @brief Blending mode applied during draw(). */
    ParticleBlendMode blendMode = ParticleBlendMode::Alpha;
};

/**
 * @brief GPU-side particle record laid out for std430 (16-byte aligned, 64 bytes total).
 *
 * Mirrors the GpuParticle struct in particle_spawn.comp, particle_update.comp,
 * and particle_gpu.vert.
 */
struct alignas(16) GpuParticle {
    /** @brief World-space center in xyz, billboard size in w. */
    glm::vec4 positionSize{0.0f};
    /** @brief World-space velocity in xyz, elapsed age (seconds) in w. */
    glm::vec4 velocityAge{0.0f};
    /** @brief Base RGBA color and opacity. */
    glm::vec4 color{0.0f};
    /** @brief Lifetime (seconds) in x, alive flag (1.0 alive / 0.0 dead) in y, zw reserved. */
    glm::vec4 lifetimeAlive{0.0f};
};

static_assert(sizeof(GpuParticle) == 64, "GpuParticle must match the 64-byte std430 shader layout");
static_assert(alignof(GpuParticle) == 16, "GpuParticle must be 16-byte aligned for std430");

/**
 * @brief OpenGL 4.3+ compute-driven particle system backed by a single ring-buffer SSBO.
 *
 * All spawning, integration, and expiry run entirely on the GPU via compute shaders.
 * No per-frame CPU particle array uploads occur. Rendering pulls particle records
 * directly from the SSBO in the vertex shader via gl_InstanceID and expands live
 * particles into camera-facing billboards.
 */
class GpuParticleSystem {
public:
    /** @brief Constructs a GPU particle system using GPU-extended settings. */
    explicit GpuParticleSystem(const GpuParticleSystemSettings& settings = GpuParticleSystemSettings{});
    /** @brief Constructs a GPU particle system from existing CPU ParticleSystemSettings. */
    explicit GpuParticleSystem(const ParticleSystemSettings& settings);
    /** @brief Releases GPU resources via shutdown(). */
    ~GpuParticleSystem();

    GpuParticleSystem(const GpuParticleSystem&) = delete;
    GpuParticleSystem& operator=(const GpuParticleSystem&) = delete;

    GpuParticleSystem(GpuParticleSystem&& other) noexcept;
    GpuParticleSystem& operator=(GpuParticleSystem&& other) noexcept;

    /**
     * @brief Allocates the SSBO, empty VAO, and compiles the compute/render shaders.
     *
     * Idempotent. Returns false without crashing if no OpenGL context is active or
     * if shader compilation/linking fails.
     */
    bool init();

    /** @brief Releases owned OpenGL buffers, VAO, and shader programs. Safe to call repeatedly. */
    void shutdown();

    /** @brief Returns true when GPU resources and shaders are ready for dispatch/draw. */
    bool isReady() const {
        return ready_;
    }

    /**
     * @brief Dispatches GPU spawn and update compute passes for this frame.
     *
     * Attempts lazy initialization if not yet initialized and not previously failed.
     * Safely no-ops when the system is not ready or dt is non-positive/non-finite.
     */
    void update(float dt);

    /**
     * @brief Draws all live particles as camera-facing billboards using glDrawArraysInstanced.
     *
     * Keeps depth testing enabled with depth writes disabled, disables face culling,
     * enables Alpha or Additive blending, and restores all modified GL state afterward.
     * Safely no-ops when the system is not ready.
     */
    void draw(const Camera& camera, float aspectRatio) const;

    /** @brief Queues a burst of particles to be spawned on the next update(). */
    void emit(std::uint32_t count);

    /** @brief Clears the GPU particle buffer and resets the ring-buffer cursor. */
    void clear();

    /** @brief Sets the seed mixed into the GPU PCG hash generator on spawn. */
    void seed(std::uint32_t value);

    /** @brief Moves the spawn box center used for future spawned particles. */
    void setOrigin(const glm::vec3& origin);

    /** @brief Returns the current spawn box center. */
    const glm::vec3& origin() const {
        return origin_;
    }

    /** @brief Replaces tuning settings and reallocates/clears the SSBO if maxParticles changed. */
    void setSettings(const GpuParticleSystemSettings& settings);

    /** @brief Replaces tuning settings from ParticleSystemSettings, preserving blendMode. */
    void setSettings(const ParticleSystemSettings& settings);

    /** @brief Returns the sanitized settings currently in use. */
    const GpuParticleSystemSettings& settings() const {
        return settings_;
    }

    /** @brief Updates the blending mode used during draw(). */
    void setBlendMode(ParticleBlendMode mode);

    /** @brief Returns the current blending mode. */
    ParticleBlendMode blendMode() const {
        return settings_.blendMode;
    }

    /** @brief Pauses or resumes GPU simulation updates while keeping rendering active. */
    void setPaused(bool paused) {
        paused_ = paused;
    }

    /** @brief Returns true when GPU simulation updates are paused. */
    bool isPaused() const {
        return paused_;
    }

    /** @brief Returns the fixed SSBO capacity (maxParticles). */
    std::size_t capacity() const {
        return static_cast<std::size_t>(settings_.maxParticles);
    }

    /** @brief Returns the current ring-buffer write cursor. */
    std::uint32_t spawnCursor() const {
        return spawnCursor_;
    }

    /** @brief Returns the OpenGL SSBO handle, or 0 when uninitialized. */
    unsigned int ssbo() const {
        return ssbo_;
    }

    /** @brief Sets a non-owning 2D texture handle sampled on particle quads (0 uses procedural circle). */
    void setTexture(GLuint texture) {
        texture_ = texture;
    }

    /** @brief Returns the currently assigned 2D texture handle, or 0 if none is set. */
    GLuint texture() const {
        return texture_;
    }

private:
    struct SpawnUniforms {
        int maxParticles = -1;
        int spawnCursor = -1;
        int spawnCount = -1;
        int seed = -1;
        int frameIndex = -1;
        int origin = -1;
        int spawnHalfExtents = -1;
        int direction = -1;
        int directionJitter = -1;
        int speedRange = -1;
        int lifetimeRange = -1;
        int sizeRange = -1;
        int color = -1;
    };

    struct UpdateUniforms {
        int maxParticles = -1;
        int deltaTime = -1;
        int gravity = -1;
        int wind = -1;
        int drag = -1;
    };

    struct RenderUniforms {
        int view = -1;
        int projection = -1;
        GLint texture = -1;
        GLint hasTexture = -1;
    };

    void cacheUniformLocations();
    void resetMovedFrom() noexcept;
    void syncSsboState() const;

    GpuParticleSystemSettings settings_{};
    glm::vec3 origin_{0.0f};
    std::uint32_t seed_ = 0u;
    std::uint32_t frameIndex_ = 0u;
    std::uint32_t spawnCursor_ = 0u;
    std::uint32_t pendingBurst_ = 0u;
    float emissionAccumulator_ = 0.0f;

    unsigned int ssbo_ = 0;
    unsigned int vao_ = 0;
    unsigned int spawnProgram_ = 0;
    unsigned int updateProgram_ = 0;
    unsigned int renderProgram_ = 0;
    GLuint texture_ = 0;

    SpawnUniforms spawnUniforms_{};
    UpdateUniforms updateUniforms_{};
    RenderUniforms renderUniforms_{};

    bool ready_ = false;
    bool initFailed_ = false;
    bool paused_ = false;
    mutable bool ssboDirty_ = false;
    mutable bool ssboClearPending_ = false;
};

} // namespace knot
