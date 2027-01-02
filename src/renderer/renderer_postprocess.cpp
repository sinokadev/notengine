#include <knot/renderer.h>
#include <glad/gl.h>
#include <GLFW/glfw3.h>
#include <glm/gtc/matrix_inverse.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>

#include <knot/logger.h>
#include <knot/state.h>

#include "GeneratedShaders.h"
#include "renderer_internal.h"

namespace knot {
using renderer_detail::sanitizeAtLeast;
using renderer_detail::sanitizeNonNegative;

void Renderer::notifyPostProcessResize(int width, int height) {
    if (width <= 0 || height <= 0) {
        return;
    }

    for (PostProcessPass& pass : postProcessPasses) {
        if (pass.customPass) {
            pass.customPass->onResize(width, height);
        }
    }

    for (PostProcessPass& pass : postTonemapPasses) {
        if (pass.customPass) {
            pass.customPass->onResize(width, height);
        }
    }
}

void Renderer::shutdownPostProcessPasses() {
    for (PostProcessPass& pass : postProcessPasses) {
        if (pass.customPass) {
            pass.customPass->onShutdown();
        }
    }

    for (PostProcessPass& pass : postTonemapPasses) {
        if (pass.customPass) {
            pass.customPass->onShutdown();
        }
    }

    postProcessPasses.clear();
    postTonemapPasses.clear();
}

Renderer::AutoExposureDebugInfo Renderer::getAutoExposureDebugInfo() const {
    return autoExposureDebug;
}

float Renderer::getAdaptedExposure() const {
    return autoExposureDebug.adaptedExposure;
}

float Renderer::getTargetExposure() const {
    return autoExposureDebug.targetExposure;
}

namespace {
GLuint compileComputeProgram(const char* source, const char* label) {
    GLuint shader = glCreateShader(GL_COMPUTE_SHADER);
    if (shader == 0) {
        return 0;
    }

    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);

    GLint success = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &success);

    if (!success) {
        GLint logLen = 0;
        glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &logLen);
        std::string infoLog(static_cast<std::size_t>(std::max(logLen, 1)), '\0');
        glGetShaderInfoLog(shader, logLen, nullptr, infoLog.data());

        log::shader("Compute").error(std::string("Compute shader compile failed (") + label + "): " + infoLog);
        glDeleteShader(shader);
        return 0;
    }

    GLuint program = glCreateProgram();
    glAttachShader(program, shader);
    glLinkProgram(program);
    glDeleteShader(shader);

    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);

    if (!linked) {
        GLint logLen = 0;
        glGetProgramiv(program, GL_INFO_LOG_LENGTH, &logLen);
        std::string infoLog(static_cast<std::size_t>(std::max(logLen, 1)), '\0');
        glGetProgramInfoLog(program, logLen, nullptr, infoLog.data());

        log::shader("Compute").error(std::string("Compute program link failed (") + label + "): " + infoLog);
        glDeleteProgram(program);
        return 0;
    }

    return program;
}

constexpr float kAutoExposureMinLogLum = -10.0f;
constexpr float kAutoExposureLogLumRange = 16.0f; // [-10, +6] EV
constexpr float kAutoExposureLowPercent = 0.08f;  // Trim bottom 8%
constexpr float kAutoExposureHighPercent = 0.92f; // Trim top 8%
} // namespace

bool Renderer::initAutoExposure() {
    shutdownAutoExposure();

    autoExposureHistogramProgram = compileComputeProgram(Shaders::auto_exposure_histogram_comp, "auto_exposure_histogram.comp");
    autoExposureAdaptProgram = compileComputeProgram(Shaders::auto_exposure_adapt_comp, "auto_exposure_adapt.comp");

    if (autoExposureHistogramProgram == 0 || autoExposureAdaptProgram == 0) {
        shutdownAutoExposure();
        return false;
    }

    autoExposureHistogramInputTexLoc = glGetUniformLocation(autoExposureHistogramProgram, "u_InputTex");
    autoExposureHistogramResolutionLoc = glGetUniformLocation(autoExposureHistogramProgram, "u_Resolution");
    autoExposureHistogramMinLogLumLoc = glGetUniformLocation(autoExposureHistogramProgram, "u_MinLogLum");
    autoExposureHistogramInvLogLumRangeLoc = glGetUniformLocation(autoExposureHistogramProgram, "u_InvLogLumRange");

    autoExposureAdaptMinLogLumLoc = glGetUniformLocation(autoExposureAdaptProgram, "u_MinLogLum");
    autoExposureAdaptLogLumRangeLoc = glGetUniformLocation(autoExposureAdaptProgram, "u_LogLumRange");
    autoExposureAdaptDeltaTimeLoc = glGetUniformLocation(autoExposureAdaptProgram, "u_DeltaTime");
    autoExposureAdaptMinExposureLoc = glGetUniformLocation(autoExposureAdaptProgram, "u_MinExposure");
    autoExposureAdaptMaxExposureLoc = glGetUniformLocation(autoExposureAdaptProgram, "u_MaxExposure");
    autoExposureAdaptAdaptSpeedLoc = glGetUniformLocation(autoExposureAdaptProgram, "u_AdaptSpeed");
    autoExposureAdaptCompensationLoc = glGetUniformLocation(autoExposureAdaptProgram, "u_Compensation");
    autoExposureAdaptLowPercentLoc = glGetUniformLocation(autoExposureAdaptProgram, "u_LowPercent");
    autoExposureAdaptHighPercentLoc = glGetUniformLocation(autoExposureAdaptProgram, "u_HighPercent");
    autoExposureAdaptResetAdaptationLoc = glGetUniformLocation(autoExposureAdaptProgram, "u_ResetAdaptation");

    std::array<uint32_t, 256> zeros{};

    glGenBuffers(1, &autoExposureHistogramSSBO);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, autoExposureHistogramSSBO);
    glBufferData(GL_SHADER_STORAGE_BUFFER, static_cast<GLsizeiptr>(zeros.size() * sizeof(uint32_t)), zeros.data(), GL_DYNAMIC_COPY);

    autoExposureDebug = AutoExposureDebugInfo{};

    glGenBuffers(1, &autoExposureStateSSBO);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, autoExposureStateSSBO);
    glBufferData(GL_SHADER_STORAGE_BUFFER, static_cast<GLsizeiptr>(sizeof(AutoExposureDebugInfo)), &autoExposureDebug, GL_DYNAMIC_COPY);

    for (AutoExposureReadbackSlot& slot : autoExposureReadbackSlots) {
        glGenBuffers(1, &slot.buffer);
        glBindBuffer(GL_COPY_WRITE_BUFFER, slot.buffer);
        glBufferData(GL_COPY_WRITE_BUFFER, static_cast<GLsizeiptr>(sizeof(AutoExposureDebugInfo)), &autoExposureDebug, GL_STREAM_READ);
        slot.fence = nullptr;
        slot.pending = false;
    }

    glBindBuffer(GL_COPY_WRITE_BUFFER, 0);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);

    autoExposureReady = true;
    autoExposureHasHistory = false;
    autoExposureWasEnabled = false;
    autoExposureReadbackWriteIndex = 0;

    return true;
}

void Renderer::shutdownAutoExposure() {
    const bool hasContext = renderer_detail::hasActiveGLContext();

    if (autoExposureHistogramProgram != 0) {
        if (hasContext) {
            glDeleteProgram(autoExposureHistogramProgram);
        }

        autoExposureHistogramProgram = 0;
    }

    if (autoExposureAdaptProgram != 0) {
        if (hasContext) {
            glDeleteProgram(autoExposureAdaptProgram);
        }

        autoExposureAdaptProgram = 0;
    }

    if (autoExposureHistogramSSBO != 0) {
        if (hasContext) {
            glDeleteBuffers(1, &autoExposureHistogramSSBO);
        }

        autoExposureHistogramSSBO = 0;
    }

    if (autoExposureStateSSBO != 0) {
        if (hasContext) {
            glDeleteBuffers(1, &autoExposureStateSSBO);
        }

        autoExposureStateSSBO = 0;
    }

    for (AutoExposureReadbackSlot& slot : autoExposureReadbackSlots) {
        if (slot.fence != nullptr) {
            if (hasContext) {
                glDeleteSync(slot.fence);
            }
            slot.fence = nullptr;
        }
        if (slot.buffer != 0) {
            if (hasContext) {
                glDeleteBuffers(1, &slot.buffer);
            }
            slot.buffer = 0;
        }
        slot.pending = false;
    }

    autoExposureHistogramInputTexLoc = -1;
    autoExposureHistogramResolutionLoc = -1;
    autoExposureHistogramMinLogLumLoc = -1;
    autoExposureHistogramInvLogLumRangeLoc = -1;
    autoExposureAdaptMinLogLumLoc = -1;
    autoExposureAdaptLogLumRangeLoc = -1;
    autoExposureAdaptDeltaTimeLoc = -1;
    autoExposureAdaptMinExposureLoc = -1;
    autoExposureAdaptMaxExposureLoc = -1;
    autoExposureAdaptAdaptSpeedLoc = -1;
    autoExposureAdaptCompensationLoc = -1;
    autoExposureAdaptLowPercentLoc = -1;
    autoExposureAdaptHighPercentLoc = -1;
    autoExposureAdaptResetAdaptationLoc = -1;

    autoExposureReady = false;
    autoExposureHasHistory = false;
    autoExposureWasEnabled = false;
    autoExposureReadbackWriteIndex = 0;
    hasFrameTimestamp = false;
    autoExposureDebug = AutoExposureDebugInfo{};
}

void Renderer::pollAutoExposureReadback() {
    if (!autoExposureReady) {
        return;
    }

    GLuint latestSignaledBuffer = 0;

    for (std::size_t i = 0; i < autoExposureReadbackSlots.size(); ++i) {
        AutoExposureReadbackSlot& slot = autoExposureReadbackSlots[(autoExposureReadbackWriteIndex + i) % autoExposureReadbackSlots.size()];
        if (!slot.pending || slot.fence == nullptr || slot.buffer == 0) {
            continue;
        }

        const GLenum waitResult = glClientWaitSync(slot.fence, 0, 0);
        if (waitResult == GL_ALREADY_SIGNALED || waitResult == GL_CONDITION_SATISFIED) {
            latestSignaledBuffer = slot.buffer;
            glDeleteSync(slot.fence);
            slot.fence = nullptr;
            slot.pending = false;
        } else if (waitResult == GL_WAIT_FAILED) {
            glDeleteSync(slot.fence);
            slot.fence = nullptr;
            slot.pending = false;
        }
        // GL_TIMEOUT_EXPIRED: not ready yet, skip without stalling.
    }

    if (latestSignaledBuffer != 0) {
        glBindBuffer(GL_COPY_READ_BUFFER, latestSignaledBuffer);
        glGetBufferSubData(GL_COPY_READ_BUFFER, 0, static_cast<GLsizeiptr>(sizeof(AutoExposureDebugInfo)), &autoExposureDebug);
        glBindBuffer(GL_COPY_READ_BUFFER, 0);
    }
}

void Renderer::runAutoExposure(GLuint inputHdrTexture) {
    if (!autoExposureReady || inputHdrTexture == 0 || renderWidth <= 0 || renderHeight <= 0) {
        return;
    }

    // Poll a previously completed staging copy without blocking the render thread.
    if (autoExposureHasHistory) {
        pollAutoExposureReadback();
    }

    const float manualExp = sanitizeNonNegative(runtime_settings.exposure, 1.0f);
    const float minExp = sanitizeNonNegative(runtime_settings.auto_exposure_min, 0.25f);
    const float maxExp = std::max(minExp, sanitizeNonNegative(runtime_settings.auto_exposure_max, 4.0f));
    const float adaptSpeed = sanitizeNonNegative(runtime_settings.auto_exposure_speed, 2.0f);
    const float compensation = sanitizeNonNegative(runtime_settings.exposure_compensation, 1.0f);

    // When transitioning from manual back to auto, seed adapted exposure from manual exposure.
    const bool resetAdaptation = !autoExposureHasHistory;

    if (!autoExposureWasEnabled && autoExposureHasHistory) {
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, autoExposureStateSSBO);
        glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, static_cast<GLsizeiptr>(sizeof(float)), &manualExp);
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
    }

    // Clear the 256-bin histogram buffer on the GPU.
    const GLuint zero = 0u;

    glBindBuffer(GL_SHADER_STORAGE_BUFFER, autoExposureHistogramSSBO);
    glClearBufferData(GL_SHADER_STORAGE_BUFFER, GL_R32UI, GL_RED_INTEGER, GL_UNSIGNED_INT, &zero);
    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);

    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, autoExposureHistogramSSBO);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, autoExposureStateSSBO);

    // Pass 1: Build log2-luminance 256-bin histogram from linear HDR input.
    glUseProgram(autoExposureHistogramProgram);

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, inputHdrTexture);

    glUniform1i(autoExposureHistogramInputTexLoc, 0);
    glUniform2i(autoExposureHistogramResolutionLoc, renderWidth, renderHeight);
    glUniform1f(autoExposureHistogramMinLogLumLoc, kAutoExposureMinLogLum);
    glUniform1f(autoExposureHistogramInvLogLumRangeLoc, 1.0f / kAutoExposureLogLumRange);

    const int sampleWidth = (renderWidth + 1) / 2;
    const int sampleHeight = (renderHeight + 1) / 2;
    const GLuint groupsX = static_cast<GLuint>((sampleWidth + 15) / 16);
    const GLuint groupsY = static_cast<GLuint>((sampleHeight + 15) / 16);

    glDispatchCompute(groupsX, groupsY, 1u);
    glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);

    // Pass 2: Trimmed weighted log-luminance average & exponential temporal adaptation.
    glUseProgram(autoExposureAdaptProgram);

    glUniform1f(autoExposureAdaptMinLogLumLoc, kAutoExposureMinLogLum);
    glUniform1f(autoExposureAdaptLogLumRangeLoc, kAutoExposureLogLumRange);
    glUniform1f(autoExposureAdaptDeltaTimeLoc, frameDeltaTime);
    glUniform1f(autoExposureAdaptMinExposureLoc, minExp);
    glUniform1f(autoExposureAdaptMaxExposureLoc, maxExp);
    glUniform1f(autoExposureAdaptAdaptSpeedLoc, adaptSpeed);
    glUniform1f(autoExposureAdaptCompensationLoc, compensation);
    glUniform1f(autoExposureAdaptLowPercentLoc, kAutoExposureLowPercent);
    glUniform1f(autoExposureAdaptHighPercentLoc, kAutoExposureHighPercent);
    glUniform1i(autoExposureAdaptResetAdaptationLoc, resetAdaptation ? 1 : 0);

    glDispatchCompute(1u, 1u, 1u);
    glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT | GL_BUFFER_UPDATE_BARRIER_BIT);

    // Copy the updated exposure state to a staging ring buffer and fence it.
    // CPU readback happens later via pollAutoExposureReadback() (non-blocking).
    AutoExposureReadbackSlot& slot = autoExposureReadbackSlots[autoExposureReadbackWriteIndex % autoExposureReadbackSlots.size()];
    if (slot.buffer != 0) {
        if (slot.fence != nullptr) {
            glDeleteSync(slot.fence);
            slot.fence = nullptr;
            slot.pending = false;
        }

        glBindBuffer(GL_COPY_READ_BUFFER, autoExposureStateSSBO);
        glBindBuffer(GL_COPY_WRITE_BUFFER, slot.buffer);
        glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, 0, 0, static_cast<GLsizeiptr>(sizeof(AutoExposureDebugInfo)));
        glBindBuffer(GL_COPY_READ_BUFFER, 0);
        glBindBuffer(GL_COPY_WRITE_BUFFER, 0);

        slot.fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
        slot.pending = (slot.fence != nullptr);
        autoExposureReadbackWriteIndex = (autoExposureReadbackWriteIndex + 1) % autoExposureReadbackSlots.size();
    }

    autoExposureHasHistory = true;
    autoExposureWasEnabled = true;
}

bool Renderer::resizePostProcessTargets(int width, int height) {
    if (width <= 0 || height <= 0) {
        return false;
    }

    if (width == postProcessWidth && height == postProcessHeight && postProcessTargetsReady) {
        return true;
    }

    sceneColorHistoryValid = false;

    GLint previousDrawFramebuffer = 0;
    GLint previousReadFramebuffer = 0;
    GLint previousTexture = 0;

    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &previousDrawFramebuffer);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &previousReadFramebuffer);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &previousTexture);

    // Resize the scene color and depth attachments.
    glBindTexture(GL_TEXTURE_2D, sceneColorTexture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, width, height, 0, GL_RGBA, GL_FLOAT, nullptr);

    glBindTexture(GL_TEXTURE_2D, sceneDepthTexture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, width, height, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);

    glBindTexture(GL_TEXTURE_2D, heightFogTexture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, width, height, 0, GL_RGBA, GL_FLOAT, nullptr);

    volumetricWidth = std::max(1, width / 4);
    volumetricHeight = std::max(1, height / 4);
    glBindTexture(GL_TEXTURE_2D, volumetricFogTexture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, volumetricWidth, volumetricHeight, 0, GL_RGBA, GL_FLOAT, nullptr);

    glBindTexture(GL_TEXTURE_2D, volumetricCompositeTexture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, width, height, 0, GL_RGBA, GL_FLOAT, nullptr);

    glBindTexture(GL_TEXTURE_2D, refractionColorTexture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, width, height, 0, GL_RGBA, GL_FLOAT, nullptr);
    glGenerateMipmap(GL_TEXTURE_2D);

    glBindTexture(GL_TEXTURE_2D, refractionDepthTexture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, width, height, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);

    // Resize each intermediate color target.
    for (GLuint texture : postProcessTextures) {
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, width, height, 0, GL_RGBA, GL_FLOAT, nullptr);
    }

    // Validate all framebuffers before restoring the caller's bindings.
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, sceneColorFBO);
    bool complete = glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;

    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, heightFogFBO);
    heightFogTargetsReady = glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    complete = heightFogTargetsReady && complete;

    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, volumetricFogFBO);
    const bool volumetricHalfReady = glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, volumetricCompositeFBO);
    const bool volumetricCompReady = glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    volumetricFogTargetsReady = volumetricHalfReady && volumetricCompReady;
    complete = volumetricFogTargetsReady && complete;

    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, refractionFBO);
    refractionTargetsReady = glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    complete = refractionTargetsReady && complete;

    for (GLuint framebuffer : postProcessFBOs) {
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, framebuffer);
        complete = (glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE) && complete;
    }

    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(previousDrawFramebuffer));
    glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(previousReadFramebuffer));
    glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(previousTexture));

    // Publish the new dimensions only after validation.
    postProcessWidth = width;
    postProcessHeight = height;
    postProcessTargetsReady = complete;

    // Rebuild any registered custom pass targets for the new resolution.
    notifyPostProcessResize(width, height);

    if (!complete) {
        log::renderer("PostProcess")
            .error("Post-processing framebuffer targets are incomplete at " + std::to_string(width) + "x" + std::to_string(height) + ".");
    }

    return complete;
}

VoidResult Renderer::addPostProcessShader(std::shared_ptr<Shader> shader, PostProcessSetup setup) {
    if (!shader || !shader->isValid()) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Post-process shader is null or invalid"));
    }

    postProcessPasses.push_back(PostProcessPass{std::move(shader), std::move(setup), nullptr, {}});
    return {};
}

VoidResult Renderer::addPostTonemapShader(std::shared_ptr<Shader> shader, PostProcessSetup setup) {
    if (!shader || !shader->isValid()) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Post-tonemap shader is null or invalid"));
    }

    postTonemapPasses.push_back(PostProcessPass{std::move(shader), std::move(setup), nullptr, {}});
    return {};
}

VoidResult Renderer::addPostProcessPass(std::unique_ptr<IPostProcessPass> pass, PostProcessStage stage, const std::string& key) {
    if (!pass) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Post-process pass is null"));
    }

    // Initialise the pass immediately when the current frame size is known so
    // passes registered after the first frame allocate their targets correctly.
    const int resizeWidth = postProcessTargetsReady ? postProcessWidth : renderWidth;
    const int resizeHeight = postProcessTargetsReady ? postProcessHeight : renderHeight;

    if (initialized && resizeWidth > 0 && resizeHeight > 0) {
        pass->onResize(resizeWidth, resizeHeight);
    }

    PostProcessPass entry;
    entry.customPass = std::move(pass);
    entry.key = key;

    if (stage == PostProcessStage::PostTonemap) {
        postTonemapPasses.push_back(std::move(entry));
    } else {
        postProcessPasses.push_back(std::move(entry));
    }

    return {};
}

IPostProcessPass* Renderer::findPostProcessPass(const std::string& key) {
    if (key.empty()) {
        return nullptr;
    }

    const auto findKeyedPass = [&key](std::vector<PostProcessPass>& passes) -> IPostProcessPass* {
        for (PostProcessPass& pass : passes) {
            if (pass.customPass && pass.key == key) {
                return pass.customPass.get();
            }
        }

        return nullptr;
    };

    if (IPostProcessPass* pass = findKeyedPass(postProcessPasses)) {
        return pass;
    }

    return findKeyedPass(postTonemapPasses);
}

VoidResult Renderer::removePostProcessPass(const IPostProcessPass* pass) {
    if (!pass) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Post-process pass is null"));
    }

    const auto removePass = [pass](std::vector<PostProcessPass>& passes) {
        const auto entry =
            std::find_if(passes.begin(), passes.end(), [pass](const PostProcessPass& registered) { return registered.customPass.get() == pass; });

        if (entry == passes.end()) {
            return false;
        }

        entry->customPass->onShutdown();
        passes.erase(entry);
        return true;
    };

    if (removePass(postProcessPasses) || removePass(postTonemapPasses)) {
        return {};
    }

    return std::unexpected(make_error(ErrorCode::NotFound, "Post-process pass is not registered"));
}

VoidResult Renderer::removePostProcessShader(const std::shared_ptr<Shader>& shader) {
    if (!shader) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Post-process shader is null"));
    }

    const auto removePass = [&shader](std::vector<PostProcessPass>& passes) {
        const auto pass = std::find_if(passes.begin(), passes.end(), [&shader](const PostProcessPass& registered) {
            return !registered.customPass && registered.shader == shader;
        });

        if (pass == passes.end()) {
            return false;
        }

        passes.erase(pass);
        return true;
    };

    if (removePass(postProcessPasses) || removePass(postTonemapPasses)) {
        return {};
    }

    return std::unexpected(make_error(ErrorCode::NotFound, "Post-process shader is not registered"));
}

void Renderer::clearPostProcessShaders() {
    const auto removeShaders = [](std::vector<PostProcessPass>& passes) {
        passes.erase(std::remove_if(passes.begin(), passes.end(), [](const PostProcessPass& registered) { return !registered.customPass; }),
                     passes.end());
    };

    removeShaders(postProcessPasses);
    removeShaders(postTonemapPasses);
}

void Renderer::renderHeightFog(Scene& scene, float aspectRatio) {
    if (!heightFogTargetsReady || !heightFogShader || !heightFogShader->isValid()) {
        return;
    }

    GLint previousDrawFramebuffer = 0;
    GLint previousReadFramebuffer = 0;
    GLint previousViewport[4] = {};
    GLint previousActiveTexture = GL_TEXTURE0;
    std::array<GLint, 2> previousTextureBindings{};

    const GLboolean depthTestEnabled = glIsEnabled(GL_DEPTH_TEST);
    const GLboolean blendEnabled = glIsEnabled(GL_BLEND);
    const GLboolean cullFaceEnabled = glIsEnabled(GL_CULL_FACE);
    GLboolean depthMask = GL_TRUE;

    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &previousDrawFramebuffer);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &previousReadFramebuffer);
    glGetIntegerv(GL_VIEWPORT, previousViewport);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &previousActiveTexture);
    glGetBooleanv(GL_DEPTH_WRITEMASK, &depthMask);

    for (std::size_t i = 0; i < previousTextureBindings.size(); ++i) {
        glActiveTexture(GL_TEXTURE0 + static_cast<GLenum>(i));
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &previousTextureBindings[i]);
    }

    glBindFramebuffer(GL_FRAMEBUFFER, heightFogFBO);
    glViewport(0, 0, renderWidth, renderHeight);

    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, sceneColorTexture);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, prePassTexture);

    const Camera& camera = scene.getCamera();
    const glm::mat4 projection = camera.getProjectionMatrix(aspectRatio);
    const glm::mat4 inverseView = glm::inverse(camera.getViewMatrix());
    glm::vec3 sunDirection(0.0f, 1.0f, 0.0f);

    if (const DirLight* activeDirLight = renderer_detail::selectActiveDirLight(scene.getLightManager().getDirLights())) {
        sunDirection = glm::normalize(-activeDirLight->getDirection());
    }

    heightFogShader->use();
    heightFogShader->set("u_SceneColorTex", 0);
    heightFogShader->set("gNormalDepth", 1);
    heightFogShader->set("inverseProjection", glm::inverse(projection));
    heightFogShader->set("inverseView", inverseView);
    heightFogShader->set("orthographicProjection", std::abs(projection[3][3]) > 0.5f);
    heightFogShader->set("cameraPosition", camera.position);
    heightFogShader->set("sunDirection", sunDirection);
    heightFogShader->set("fogColor", runtime_settings.fog_color);
    heightFogShader->set("fogSunColor", runtime_settings.fog_sun_color);
    heightFogShader->set("fogDensity", sanitizeNonNegative(runtime_settings.fog_density, 0.035f));
    heightFogShader->set("fogHeight", std::isfinite(runtime_settings.fog_height) ? runtime_settings.fog_height : 2.0f);
    heightFogShader->set("fogHeightFalloff", sanitizeNonNegative(runtime_settings.fog_height_falloff, 0.25f));
    heightFogShader->set("maxFogDistance", sanitizeAtLeast(runtime_settings.fog_max_distance, 0.01f, 300.0f));

    renderQuad();

    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(previousDrawFramebuffer));
    glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(previousReadFramebuffer));
    glViewport(previousViewport[0], previousViewport[1], previousViewport[2], previousViewport[3]);
    glDepthMask(depthMask);

    if (depthTestEnabled) {
        glEnable(GL_DEPTH_TEST);
    } else {
        glDisable(GL_DEPTH_TEST);
    }

    if (blendEnabled) {
        glEnable(GL_BLEND);
    } else {
        glDisable(GL_BLEND);
    }

    if (cullFaceEnabled) {
        glEnable(GL_CULL_FACE);
    } else {
        glDisable(GL_CULL_FACE);
    }

    for (std::size_t i = 0; i < previousTextureBindings.size(); ++i) {
        glActiveTexture(GL_TEXTURE0 + static_cast<GLenum>(i));
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(previousTextureBindings[i]));
    }

    glActiveTexture(static_cast<GLenum>(previousActiveTexture));
}

void Renderer::renderVolumetricFog(Scene& scene, float aspectRatio, GLuint inputColorTexture) {
    if (!volumetricFogTargetsReady || !volumetricFogShader || !volumetricFogShader->isValid() || !volumetricCompositeShader ||
        !volumetricCompositeShader->isValid() || !inputColorTexture) {
        return;
    }

    GLint previousDrawFramebuffer = 0;
    GLint previousReadFramebuffer = 0;
    GLint previousViewport[4] = {};
    GLint previousActiveTexture = GL_TEXTURE0;
    std::array<GLint, 3> previousTexture2DBindings{};

    const GLboolean depthTestEnabled = glIsEnabled(GL_DEPTH_TEST);
    const GLboolean blendEnabled = glIsEnabled(GL_BLEND);
    const GLboolean cullFaceEnabled = glIsEnabled(GL_CULL_FACE);
    GLboolean depthMask = GL_TRUE;

    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &previousDrawFramebuffer);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &previousReadFramebuffer);
    glGetIntegerv(GL_VIEWPORT, previousViewport);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &previousActiveTexture);
    glGetBooleanv(GL_DEPTH_WRITEMASK, &depthMask);

    for (std::size_t i = 0; i < previousTexture2DBindings.size(); ++i) {
        glActiveTexture(GL_TEXTURE0 + static_cast<GLenum>(i));
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &previousTexture2DBindings[i]);
    }

    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);

    const Camera& camera = scene.getCamera();
    const glm::mat4 view = camera.getViewMatrix();
    const glm::mat4 projection = camera.getProjectionMatrix(aspectRatio);
    const glm::mat4 inverseView = glm::inverse(view);
    const glm::mat4 inverseProjection = glm::inverse(projection);

    glm::vec3 sunDirection(0.0f, 1.0f, 0.0f);
    glm::vec3 sunColor(1.0f, 0.95f, 0.85f);
    if (const DirLight* activeDirLight = renderer_detail::selectActiveDirLight(scene.getLightManager().getDirLights())) {
        glm::vec3 d = -activeDirLight->getDirection();
        if (glm::length(d) > 0.0001f) {
            sunDirection = glm::normalize(d);
        }
        sunColor = glm::max(activeDirLight->color * sanitizeNonNegative(activeDirLight->intensity, 1.0f), glm::vec3(0.0f));
    }

    // Pass 1: Half-resolution raymarched volumetric scattering + shadow map sampling
    glBindFramebuffer(GL_FRAMEBUFFER, volumetricFogFBO);
    glViewport(0, 0, volumetricWidth, volumetricHeight);

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, prePassTexture);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D_ARRAY, depthMapRaw);

    volumetricFogShader->use();
    volumetricFogShader->set("gNormalDepth", 0);
    volumetricFogShader->set("csmShadowMapRaw", 1);
    volumetricFogShader->set("inverseProjection", inverseProjection);
    volumetricFogShader->set("inverseView", inverseView);
    volumetricFogShader->set("csmViewMatrix", view);
    volumetricFogShader->set("csmCascadeCount", static_cast<int>(runtime_settings.csm ? dirShadowCascadeCount : 1u));
    volumetricFogShader->set("csmEnabled", runtime_settings.csm);
    volumetricFogShader->set("shadowEnabled", runtime_settings.shadow && depthMapRaw != 0);
    volumetricFogShader->set("orthographicProjection", std::abs(projection[3][3]) > 0.5f);

    for (unsigned int cascade = 0; cascade < EngineConfig::renderer_max_dir_shadow_cascades; ++cascade) {
        volumetricFogShader->set("dirLightSpaceMatrix[" + std::to_string(cascade) + "]", dirLightSpaceMatrices[cascade]);
        volumetricFogShader->set("dirShadowCascadeSplits[" + std::to_string(cascade) + "]", dirShadowCascadeSplits[cascade]);
    }

    volumetricFogShader->set("cameraPosition", camera.position);
    volumetricFogShader->set("sunDirection", sunDirection);
    volumetricFogShader->set("sunColor", sunColor);
    volumetricFogShader->set("fogColor", glm::max(runtime_settings.volumetric_fog_color, glm::vec3(0.0f)));
    volumetricFogShader->set("fogDensity", sanitizeNonNegative(runtime_settings.volumetric_fog_density, 0.0035f));
    volumetricFogShader->set("anisotropy", std::clamp(runtime_settings.volumetric_fog_anisotropy, -0.95f, 0.95f));
    volumetricFogShader->set("maxDistance", sanitizeAtLeast(runtime_settings.volumetric_fog_max_distance, 1.0f, 80.0f));
    volumetricFogShader->set("stepCount", std::clamp(runtime_settings.volumetric_fog_steps, 8, 128));
    volumetricFogShader->set("frameIndex", static_cast<int>(frameCount));

    renderQuad();

    // Pass 2: Full-resolution depth-aware bilateral upsample & composite into linear HDR target
    glBindFramebuffer(GL_FRAMEBUFFER, volumetricCompositeFBO);
    glViewport(0, 0, renderWidth, renderHeight);

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, inputColorTexture);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, volumetricFogTexture);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, prePassTexture);

    volumetricCompositeShader->use();
    volumetricCompositeShader->set("u_SceneColorTex", 0);
    volumetricCompositeShader->set("u_VolumetricTex", 1);
    volumetricCompositeShader->set("gNormalDepth", 2);
    volumetricCompositeShader->set("u_VolumetricTexelSize", glm::vec2(1.0f / static_cast<float>(std::max(1, volumetricWidth)),
                                                                      1.0f / static_cast<float>(std::max(1, volumetricHeight))));

    renderQuad();

    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(previousDrawFramebuffer));
    glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(previousReadFramebuffer));
    glViewport(previousViewport[0], previousViewport[1], previousViewport[2], previousViewport[3]);
    glDepthMask(depthMask);

    if (depthTestEnabled) {
        glEnable(GL_DEPTH_TEST);
    } else {
        glDisable(GL_DEPTH_TEST);
    }
    if (blendEnabled) {
        glEnable(GL_BLEND);
    } else {
        glDisable(GL_BLEND);
    }
    if (cullFaceEnabled) {
        glEnable(GL_CULL_FACE);
    } else {
        glDisable(GL_CULL_FACE);
    }

    for (std::size_t i = 0; i < previousTexture2DBindings.size(); ++i) {
        glActiveTexture(GL_TEXTURE0 + static_cast<GLenum>(i));
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(previousTexture2DBindings[i]));
    }
    glActiveTexture(static_cast<GLenum>(previousActiveTexture));
}

VoidResult Renderer::renderPostProcessing(GLuint outputFramebuffer, GLuint inputTexture) {
    if (!postProcessTargetsReady || !inputTexture || !sceneColorTexture || !sceneDepthTexture || !toneMapShader || !toneMapShader->isValid()) {
        return std::unexpected(make_error(ErrorCode::NotInitialized, "Post-processing targets are unavailable"));
    }

    // Snapshot the GL state this full-screen pass chain temporarily changes.
    const GLboolean depthTestEnabled = glIsEnabled(GL_DEPTH_TEST);
    const GLboolean blendEnabled = glIsEnabled(GL_BLEND);
    const GLboolean cullFaceEnabled = glIsEnabled(GL_CULL_FACE);
    const GLboolean framebufferSrgbEnabled = glIsEnabled(GL_FRAMEBUFFER_SRGB);

    GLboolean depthMask = GL_TRUE;
    GLint previousActiveTexture = GL_TEXTURE0;
    std::array<GLint, 3> previousTextureBindings{};

    glGetBooleanv(GL_DEPTH_WRITEMASK, &depthMask);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &previousActiveTexture);

    for (std::size_t i = 0; i < previousTextureBindings.size(); ++i) {
        glActiveTexture(GL_TEXTURE0 + static_cast<GLenum>(i));
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &previousTextureBindings[i]);
    }

    GLint previousReadFramebuffer = 0;
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &previousReadFramebuffer);

    GLuint currentInputTexture = inputTexture;
    std::size_t nextTarget = 0;

    const glm::ivec2 internalResolution(renderWidth, renderHeight);
    const glm::vec2 sourceTexelSize(1.0f / static_cast<float>(std::max(1, renderWidth)), 1.0f / static_cast<float>(std::max(1, renderHeight)));

    // Snapshot active camera and primary directional-light data for passes that
    // need scene-space information, such as screen-space god rays.
    glm::mat4 passViewMatrix(1.0f);
    glm::mat4 passProjectionMatrix(1.0f);
    glm::mat4 passInvViewMatrix(1.0f);
    glm::mat4 passInvProjectionMatrix(1.0f);
    glm::mat4 passInvViewProjectionMatrix(1.0f);
    glm::vec3 passCameraPosition(0.0f);
    glm::vec3 passCameraFront(0.0f, 0.0f, -1.0f);
    glm::vec3 passSunDirection(0.0f, 1.0f, 0.0f);
    glm::vec3 passSunColor(1.0f, 0.9f, 0.7f);
    float passNearPlane = 0.1f;
    float passFarPlane = 100.0f;
    float passAspectRatio = framebufferHeight > 0 ? static_cast<float>(framebufferWidth) / static_cast<float>(framebufferHeight) : 1.0f;
    bool passOrthographic = false;

    if (activeScene) {
        const Camera& camera = activeScene->getCamera();

        passViewMatrix = camera.getViewMatrix();
        passProjectionMatrix = camera.getProjectionMatrix(passAspectRatio);
        passInvViewMatrix = glm::inverse(passViewMatrix);
        passInvProjectionMatrix = glm::inverse(passProjectionMatrix);
        passInvViewProjectionMatrix = glm::inverse(passProjectionMatrix * passViewMatrix);
        passCameraPosition = camera.position;
        passCameraFront = camera.getFront();
        passNearPlane = camera.nearPlane;
        passFarPlane = camera.farPlane;
        passOrthographic = std::abs(passProjectionMatrix[3][3]) > 0.5f;

        if (const DirLight* activeDirLight = renderer_detail::selectActiveDirLight(activeScene->getLightManager().getDirLights())) {
            passSunDirection = glm::normalize(-activeDirLight->getDirection());
            passSunColor = glm::clamp(activeDirLight->diffuse, glm::vec3(0.0f), glm::vec3(1.0f));
        }
    }

    const float passExposure =
        runtime_settings.auto_exposure ? autoExposureDebug.adaptedExposure : sanitizeNonNegative(runtime_settings.exposure, 1.0f);

    // Every full-screen pass starts and ends from this known baseline so passes
    // cannot leak their viewport, blend, depth, cull, or sRGB state.
    const auto prepareFullscreenPass = [&](GLuint targetFramebuffer, int viewportWidth, int viewportHeight) {
        glBindFramebuffer(GL_FRAMEBUFFER, targetFramebuffer);
        glViewport(0, 0, viewportWidth, viewportHeight);

        glDisable(GL_DEPTH_TEST);
        glDepthMask(GL_FALSE);
        glDisable(GL_BLEND);
        glDisable(GL_CULL_FACE);
        glDisable(GL_FRAMEBUFFER_SRGB);

        glBindVertexArray(0);
        glActiveTexture(GL_TEXTURE0);
    };

    const auto drawShaderPass = [&](const PostProcessPass& pass, GLuint targetFramebuffer, GLuint sourceTexture, int viewportWidth,
                                    int viewportHeight) {
        prepareFullscreenPass(targetFramebuffer, viewportWidth, viewportHeight);

        const glm::ivec2 passResolution(viewportWidth, viewportHeight);
        const std::shared_ptr<Shader>& shader = pass.shader;
        shader->use();

        // Supply timing, camera, and environment uniforms before pass.setup so
        // custom callbacks (e.g., godrays) may override values such as u_SunColor
        // or u_Exposure when needed.
        shader->set("u_Time", static_cast<float>(elapsedTime));
        shader->set("u_DeltaTime", frameDeltaTime);
        shader->set("u_FrameCount", static_cast<int>(frameCount));
        shader->set("u_AspectRatio", passAspectRatio);
        shader->set("u_NearPlane", passNearPlane);
        shader->set("u_FarPlane", passFarPlane);
        shader->set("u_CameraPos", passCameraPosition);
        shader->set("u_CameraFront", passCameraFront);
        shader->set("u_ViewMatrix", passViewMatrix);
        shader->set("u_ProjectionMatrix", passProjectionMatrix);
        shader->set("u_InvViewMatrix", passInvViewMatrix);
        shader->set("u_InvProjectionMatrix", passInvProjectionMatrix);
        shader->set("u_InvViewProjectionMatrix", passInvViewProjectionMatrix);
        shader->set("u_SunDirection", passSunDirection);
        shader->set("u_SunColor", passSunColor);
        shader->set("u_Exposure", passExposure);
        shader->set("u_OrthographicProjection", passOrthographic);

        if (prePassTexture != 0 && shader->hasUniform("u_NormalDepthTex")) {
            glActiveTexture(GL_TEXTURE3);
            glBindTexture(GL_TEXTURE_2D, prePassTexture);
            shader->set("u_NormalDepthTex", 3);
        }

        // Allow custom setup to populate pass-specific uniforms and textures.
        if (pass.setup) {
            pass.setup(*shader, sceneColorTexture, sceneDepthTexture, passResolution);
        }

        // Supply the common input, scene, and source texel uniforms.
        shader->set("u_InputTex", EngineConfig::post_process_input_texture_unit);
        shader->set("u_SceneColorTex", EngineConfig::post_process_scene_color_texture_unit);
        shader->set("u_SceneDepthTex", EngineConfig::post_process_scene_depth_texture_unit);
        shader->set("u_Resolution", glm::vec2(static_cast<float>(viewportWidth), static_cast<float>(viewportHeight)));
        shader->set("u_TexelSize", sourceTexelSize);

        // Bind the source color, scene buffers, and draw the pass.
        glActiveTexture(GL_TEXTURE0 + EngineConfig::post_process_input_texture_unit);
        glBindTexture(GL_TEXTURE_2D, sourceTexture);

        glActiveTexture(GL_TEXTURE0 + EngineConfig::post_process_scene_color_texture_unit);
        glBindTexture(GL_TEXTURE_2D, sceneColorTexture);

        glActiveTexture(GL_TEXTURE0 + EngineConfig::post_process_scene_depth_texture_unit);
        glBindTexture(GL_TEXTURE_2D, sceneDepthTexture);

        glActiveTexture(GL_TEXTURE0);
        renderQuad();

        prepareFullscreenPass(targetFramebuffer, viewportWidth, viewportHeight);
    };

    const auto restoreState = [&]() {
        // Restore the framebuffer, viewport, and GL state saved above.
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, outputFramebuffer);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(previousReadFramebuffer));
        glViewport(0, 0, framebufferWidth, framebufferHeight);

        glDepthMask(depthMask);

        if (depthTestEnabled) {
            glEnable(GL_DEPTH_TEST);
        } else {
            glDisable(GL_DEPTH_TEST);
        }

        if (blendEnabled) {
            glEnable(GL_BLEND);
        } else {
            glDisable(GL_BLEND);
        }

        if (cullFaceEnabled) {
            glEnable(GL_CULL_FACE);
        } else {
            glDisable(GL_CULL_FACE);
        }

        if (framebufferSrgbEnabled) {
            glEnable(GL_FRAMEBUFFER_SRGB);
        } else {
            glDisable(GL_FRAMEBUFFER_SRGB);
        }

        for (std::size_t i = 0; i < previousTextureBindings.size(); ++i) {
            glActiveTexture(GL_TEXTURE0 + static_cast<GLenum>(i));
            glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(previousTextureBindings[i]));
        }

        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, 0);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, 0);
        glActiveTexture(static_cast<GLenum>(previousActiveTexture));
    };

    const auto executeCustomPass = [&](const PostProcessPass& pass, GLuint targetFramebuffer, GLuint sourceTexture, int viewportWidth,
                                       int viewportHeight) -> VoidResult {
        prepareFullscreenPass(targetFramebuffer, viewportWidth, viewportHeight);
        ensureQuad();

        PostProcessContext ctx;

        ctx.inputColorTex = sourceTexture;
        ctx.sceneColorTex = sceneColorTexture;
        ctx.sceneDepthTex = sceneDepthTexture;
        ctx.gNormalDepthTex = prePassTexture;
        ctx.gAlbedoTex = 0;

        ctx.resolution = glm::ivec2(viewportWidth, viewportHeight);
        ctx.texelSize = sourceTexelSize;

        ctx.viewMatrix = passViewMatrix;
        ctx.projectionMatrix = passProjectionMatrix;
        ctx.cameraPosition = passCameraPosition;
        ctx.sunDirection = passSunDirection;
        ctx.sunColor = passSunColor;
        ctx.farPlane = passFarPlane;
        ctx.elapsedTime = static_cast<float>(elapsedTime);
        ctx.deltaTime = frameDeltaTime;
        ctx.frameCount = static_cast<int>(frameCount);

        ctx.targetFBO = targetFramebuffer;
        ctx.quadVAO = quadVAO;
        ctx.drawFullscreenQuad = [this]() { renderQuad(); };

        auto result = pass.customPass->execute(ctx);

        // Isolate the next pass from whatever state the custom pass left behind.
        prepareFullscreenPass(targetFramebuffer, viewportWidth, viewportHeight);
        return result;
    };

    const auto runPass = [&](const PostProcessPass& pass, GLuint targetFramebuffer, GLuint sourceTexture, int viewportWidth,
                             int viewportHeight) -> VoidResult {
        if (pass.customPass) {
            return executeCustomPass(pass, targetFramebuffer, sourceTexture, viewportWidth, viewportHeight);
        }

        drawShaderPass(pass, targetFramebuffer, sourceTexture, viewportWidth, viewportHeight);
        return {};
    };

    for (const PostProcessPass& pass : postProcessPasses) {
        const GLuint targetFramebuffer = postProcessFBOs[nextTarget];

        if (auto passResult = runPass(pass, targetFramebuffer, currentInputTexture, internalResolution.x, internalResolution.y); !passResult) {
            restoreState();
            return passResult;
        }

        currentInputTexture = postProcessTextures[nextTarget];
        nextTarget = 1 - nextTarget;
    }

    const bool useAutoExposure = runtime_settings.auto_exposure && autoExposureReady;

    if (useAutoExposure) {
        if (!capturingScreenshot) {
            renderer_detail::ScopedDebugGroup debugGroup("AutoExposure");
            runAutoExposure(currentInputTexture);
        }
    } else {
        autoExposureWasEnabled = false;

        const float manualExp = sanitizeNonNegative(runtime_settings.exposure, 1.0f);
        autoExposureDebug.adaptedExposure = manualExp;
        autoExposureDebug.targetExposure = manualExp;
    }

    const auto drawToneMap = [&](GLuint targetFramebuffer, int viewportWidth, int viewportHeight) {
        renderer_detail::ScopedDebugGroup debugGroup("ToneMap");
        prepareFullscreenPass(targetFramebuffer, viewportWidth, viewportHeight);

        if (autoExposureReady) {
            glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, autoExposureStateSSBO);
        }

        toneMapShader->use();
        toneMapShader->set("u_InputTex", EngineConfig::post_process_input_texture_unit);
        toneMapShader->set("u_Exposure", sanitizeNonNegative(runtime_settings.exposure, 1.0f));
        toneMapShader->set("u_AutoExposure", useAutoExposure ? 1 : 0);
        toneMapShader->set("u_TonemapMode", static_cast<int>(runtime_settings.tonemap_mode));

        // [Experimental] Color Grading parameters
        toneMapShader->set("u_ColorGradingEnabled", runtime_settings.color_grading);
        if (runtime_settings.color_grading) {
            toneMapShader->set("u_CgExposure",
                               std::isfinite(runtime_settings.color_grading_exposure) ? runtime_settings.color_grading_exposure : 0.0f);
            toneMapShader->set("u_CgContrast", sanitizeNonNegative(runtime_settings.color_grading_contrast, 1.0f));
            toneMapShader->set("u_CgSaturation", sanitizeNonNegative(runtime_settings.color_grading_saturation, 1.0f));
            toneMapShader->set("u_CgTemperature",
                               std::isfinite(runtime_settings.color_grading_temperature) ? runtime_settings.color_grading_temperature : 0.0f);
            toneMapShader->set("u_CgTint", std::isfinite(runtime_settings.color_grading_tint) ? runtime_settings.color_grading_tint : 0.0f);
            toneMapShader->set("u_CgLift", runtime_settings.color_grading_lift);
            toneMapShader->set("u_CgGamma", runtime_settings.color_grading_gamma);
            toneMapShader->set("u_CgGain", runtime_settings.color_grading_gain);
        }

        glActiveTexture(GL_TEXTURE0 + EngineConfig::post_process_input_texture_unit);
        glBindTexture(GL_TEXTURE_2D, currentInputTexture);

        glActiveTexture(GL_TEXTURE0);
        renderQuad();
    };

    if (postTonemapPasses.empty()) {
        // When render_scale != 1.0, the hardware GL_LINEAR sampler downsamples/upsamples to the output viewport.
        drawToneMap(outputFramebuffer, framebufferWidth, framebufferHeight);
    } else {
        drawToneMap(postProcessFBOs[nextTarget], internalResolution.x, internalResolution.y);

        currentInputTexture = postProcessTextures[nextTarget];
        nextTarget = 1 - nextTarget;

        const bool scaledOutput = internalResolution.x != framebufferWidth || internalResolution.y != framebufferHeight;
        GLuint finalTargetFramebuffer = outputFramebuffer;

        for (std::size_t i = 0; i < postTonemapPasses.size(); ++i) {
            const bool isLastPass = i + 1 == postTonemapPasses.size();
            const bool writeDirectlyToOutput = isLastPass && !scaledOutput;
            const GLuint targetFramebuffer = writeDirectlyToOutput ? outputFramebuffer : postProcessFBOs[nextTarget];
            const int targetWidth = writeDirectlyToOutput ? framebufferWidth : internalResolution.x;
            const int targetHeight = writeDirectlyToOutput ? framebufferHeight : internalResolution.y;

            if (auto passResult = runPass(postTonemapPasses[i], targetFramebuffer, currentInputTexture, targetWidth, targetHeight); !passResult) {
                restoreState();
                return passResult;
            }

            finalTargetFramebuffer = targetFramebuffer;
            if (!writeDirectlyToOutput) {
                currentInputTexture = postProcessTextures[nextTarget];
                nextTarget = 1 - nextTarget;
            }
        }

        if (scaledOutput) {
            glBindFramebuffer(GL_READ_FRAMEBUFFER, finalTargetFramebuffer);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, outputFramebuffer);
            glBlitFramebuffer(0, 0, internalResolution.x, internalResolution.y, 0, 0, framebufferWidth, framebufferHeight, GL_COLOR_BUFFER_BIT,
                              GL_LINEAR);
        }
    }

    restoreState();
    return {};
}

} // namespace knot
