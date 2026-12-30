#include <knot/renderer.h>
#include <glad/gl.h>

#include <algorithm>
#include <chrono>
#include <cmath>

#include <knot/manager.h>
#include <knot/state.h>
#include <knot/utility.h>

#include "renderer_internal.h"

#include <cstdio>
#include <iostream>

namespace knot {
using renderer_detail::sanitizeAtLeast;

const char* Renderer::profilePassName(ProfilePass pass) {
    switch (pass) {
    case ProfilePass::CullingAndGrouping:
        return "Cull+Group";
    case ProfilePass::Shadow:
        return "Shadow";
    case ProfilePass::PrePass:
        return "PrePass";
    case ProfilePass::SSAO:
        return "SSAO";
    case ProfilePass::SSGI:
        return "SSGI";
    case ProfilePass::SSR:
        return "SSR";
    case ProfilePass::ForwardOpaque:
        return "Forward";
    case ProfilePass::Particles:
        return "Particles";
    case ProfilePass::HeightFog:
        return "HeightFog";
    case ProfilePass::PostProcessing:
        return "Post";
    case ProfilePass::Count:
        break;
    }
    return "Unknown";
}

Renderer& Renderer::get() {
    ShaderManager::get();
    TextureManager::get();
    static Renderer instance;
    return instance;
}

Renderer::~Renderer() {
    shutdown();
}

unsigned int Renderer::bakeHDRMapToCubemap(unsigned int hdrTexture2D, int size) {
    return knot::bakeHDRMapToCubemap(hdrTexture2D, size);
}

void Renderer::clearInstanceGroups(std::unordered_map<const Model*, std::vector<VisibleInstance>>& groups) {
    for (auto& [model, instances] : groups) {
        (void)model;
        instances.clear();
    }
}

bool Renderer::profilerEnabled() const {
    return runtime_settings.profiling && initialized;
}

void Renderer::profilerBeginGpu(ProfilePass pass) {
    if (!profilerEnabled()) {
        return;
    }

    const std::size_t slotIndex = profileWriteSlot % kProfileQueryLatencyFrames;
    GpuQuerySlot& slot = gpuQuerySlots[slotIndex];
    const std::size_t passIndex = static_cast<std::size_t>(pass);

    if (slot.queries[passIndex] == 0) {
        glGenQueries(1, &slot.queries[passIndex]);
        if (slot.queries[passIndex] == 0) {
            return;
        }
    }

    glBeginQuery(GL_TIME_ELAPSED, slot.queries[passIndex]);
    slot.active[passIndex] = true;
    slot.inUse = true;
}

void Renderer::profilerEndGpu(ProfilePass pass) {
    if (!profilerEnabled()) {
        return;
    }

    const std::size_t slotIndex = profileWriteSlot % kProfileQueryLatencyFrames;
    GpuQuerySlot& slot = gpuQuerySlots[slotIndex];
    const std::size_t passIndex = static_cast<std::size_t>(pass);

    if (slot.queries[passIndex] == 0 || !slot.active[passIndex]) {
        return;
    }

    glEndQuery(GL_TIME_ELAPSED);
}

void Renderer::profilerAddCpu(ProfilePass pass, float ms) {
    if (!profilerEnabled() || !std::isfinite(ms) || ms < 0.0f) {
        return;
    }

    ProfilePassStats& stats = profileAccum[static_cast<std::size_t>(pass)];
    stats.cpuMs += static_cast<double>(ms);
    stats.samples += 1;
}

void Renderer::profilerCollectGpuResults() {
    if (!profilerEnabled()) {
        return;
    }

    // Read the oldest completed slot (latency of kProfileQueryLatencyFrames-1 frames) to avoid stalls.
    if (profileFrameIndex + 1 < kProfileQueryLatencyFrames) {
        profileFrameIndex += 1;
        profileWriteSlot = (profileWriteSlot + 1) % kProfileQueryLatencyFrames;
        return;
    }

    const std::size_t readSlotIndex = (profileWriteSlot + 1) % kProfileQueryLatencyFrames;
    GpuQuerySlot& slot = gpuQuerySlots[readSlotIndex];

    if (slot.inUse) {
        for (std::size_t i = 0; i < kProfilePassCount; ++i) {
            if (!slot.active[i] || slot.queries[i] == 0) {
                continue;
            }

            GLuint available = 0;
            glGetQueryObjectuiv(slot.queries[i], GL_QUERY_RESULT_AVAILABLE, &available);
            if (available == GL_FALSE) {
                // Keep slot for a later try; don't advance read pointer aggressively.
                break;
            }

            GLuint64 ns = 0;
            glGetQueryObjectui64v(slot.queries[i], GL_QUERY_RESULT, &ns);
            profileAccum[i].gpuMs += static_cast<double>(ns) / 1000000.0;
            // samples are counted by CPU pass invocations; GPU may be missing if pass skipped.
            slot.active[i] = false;
        }

        bool anyActive = false;
        for (bool active : slot.active) {
            anyActive = anyActive || active;
        }
        if (!anyActive) {
            slot.inUse = false;
            profileAccumulatedFrames += 1;
        }
    } else {
        profileAccumulatedFrames += 1;
    }

    profileFrameIndex += 1;
    profileWriteSlot = (profileWriteSlot + 1) % kProfileQueryLatencyFrames;
}

void Renderer::profilerMaybeLog() {
    if (!profilerEnabled()) {
        return;
    }

    const auto now = std::chrono::steady_clock::now();
    if (!profileLastLogTimeValid) {
        profileLastLogTime = now;
        profileLastLogTimeValid = true;
        return;
    }

    const float elapsedSec = std::chrono::duration<float>(now - profileLastLogTime).count();
    if (elapsedSec < 1.0f && profileAccumulatedFrames < 60) {
        return;
    }

    const std::uint32_t frames = profileAccumulatedFrames > 0 ? profileAccumulatedFrames : 1;
    std::string line;
    line.reserve(256);
    line += "[Profile avg ";
    line += std::to_string(frames);
    line += "f]";

    for (std::size_t i = 0; i < kProfilePassCount; ++i) {
        const ProfilePassStats& stats = profileAccum[i];
        if (stats.samples == 0 && stats.gpuMs <= 0.0) {
            continue;
        }

        const double cpuAvg = stats.samples > 0 ? (stats.cpuMs / static_cast<double>(stats.samples)) : 0.0;
        const double gpuAvg = stats.gpuMs > 0.0 ? (stats.gpuMs / static_cast<double>(frames)) : 0.0;

        char buf[96];
        if (gpuAvg > 0.0) {
            std::snprintf(buf, sizeof(buf), " %s cpu=%.2fms gpu=%.2fms |", profilePassName(static_cast<ProfilePass>(i)), cpuAvg, gpuAvg);
        } else {
            std::snprintf(buf, sizeof(buf), " %s cpu=%.2fms |", profilePassName(static_cast<ProfilePass>(i)), cpuAvg);
        }
        line += buf;
    }

    if (!line.empty() && line.back() == '|') {
        line.pop_back();
    }

    std::cout << line << '\n';

    for (auto& stats : profileAccum) {
        stats = {};
    }
    profileAccumulatedFrames = 0;
    profileLastLogTime = now;
    profileLastLogTimeValid = true;
}

void Renderer::updateRenderResolution() {
    const int baseWidth = std::max(1, framebufferWidth);
    const int baseHeight = std::max(1, framebufferHeight);

    int targetWidth = baseWidth;
    int targetHeight = baseHeight;

    if (renderScale != 1.0f) {
        targetWidth = std::max(1, static_cast<int>(std::lround(static_cast<double>(baseWidth) * static_cast<double>(renderScale))));
        targetHeight = std::max(1, static_cast<int>(std::lround(static_cast<double>(baseHeight) * static_cast<double>(renderScale))));
    }

    if (maxTextureSizeLimit > 0 && (targetWidth > maxTextureSizeLimit || targetHeight > maxTextureSizeLimit)) {
        const double maxDim = static_cast<double>(maxTextureSizeLimit);
        const double fitScale = std::min(maxDim / static_cast<double>(targetWidth), maxDim / static_cast<double>(targetHeight));
        targetWidth = std::clamp(static_cast<int>(std::floor(static_cast<double>(targetWidth) * fitScale)), 1, maxTextureSizeLimit);
        targetHeight = std::clamp(static_cast<int>(std::floor(static_cast<double>(targetHeight) * fitScale)), 1, maxTextureSizeLimit);
    }

    renderWidth = targetWidth;
    renderHeight = targetHeight;
}

VoidResult Renderer::setRenderScale(float scale) {
    if (!std::isfinite(scale) || scale < 0.5f || scale > 2.0f) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "render_scale must be finite and between 0.5 and 2.0"));
    }

    renderScale = scale;
    updateRenderResolution();

    if (initialized && framebufferWidth > 0 && framebufferHeight > 0) {
        resizeSSAOTargets(renderWidth, renderHeight);

        if (!resizePostProcessTargets(renderWidth, renderHeight)) {
            return std::unexpected(make_error(ErrorCode::OpenGLError, "Failed to resize post-process targets for render_scale"));
        }
    }

    return {};
}

void Renderer::beginFrame(int fbWidth, int fbHeight, float deltaTime) {
    if (fbWidth <= 0 || fbHeight <= 0)
        return;

    const auto now = std::chrono::steady_clock::now();

    if (deltaTime >= 0.0f && std::isfinite(deltaTime)) {
        frameDeltaTime = std::clamp(deltaTime, 0.0f, 0.25f);
    } else if (hasFrameTimestamp) {
        const float elapsed = std::chrono::duration<float>(now - lastFrameTimestamp).count();
        frameDeltaTime = std::isfinite(elapsed) ? std::clamp(elapsed, 0.0f, 0.25f) : 0.016f;
    } else {
        frameDeltaTime = 0.016f;
    }

    lastFrameTimestamp = now;
    hasFrameTimestamp = true;
    elapsedTime += static_cast<double>(frameDeltaTime);
    ++frameCount;

    framebufferWidth = fbWidth;
    framebufferHeight = fbHeight;
    updateRenderResolution();

    glViewport(0, 0, framebufferWidth, framebufferHeight);
}

VoidResult Renderer::renderScene(Scene& scene, float aspectRatio) {
    if (!initialized) {
        return std::unexpected(make_error(ErrorCode::NotInitialized, "Renderer is not initialized"));
    }

    updateRenderResolution();
    if (renderWidth != ssaoWidth || renderHeight != ssaoHeight || runtime_settings.ssr_full_resolution != ssrFullResolutionTargets) {
        resizeSSAOTargets(renderWidth, renderHeight);
    }
    activeScene = &scene;

    GLint outputFramebuffer = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &outputFramebuffer);

    // var
    const auto& camera = scene.getCamera();
    auto& objectManager = scene.getObjectManager();
    auto& lightManager = scene.getLightManager();

    // Cache the scene lights for both shadowing and the main pass.
    const auto& dirLights = lightManager.getDirLights();
    const auto& pointLights = lightManager.getPointLights();

    const bool profilingEnabled = runtime_settings.profiling && profilerEnabled();
    const auto profileCpuBegin = std::chrono::steady_clock::now;
    using Clock = std::chrono::steady_clock;

    auto cpuBegin = Clock::now();
    // Group visible instances for the forward and shadow passes.
    clearInstanceGroups(instanceGroups);
    clearInstanceGroups(shadowGroups);

    const Frustum& frustum = camera.getFrustum(aspectRatio);

    // Build the shadow list and cull the main-pass list against the camera.
    for (const auto& object : objectManager.getObjects()) {
        if (!object->model || object->model->subMeshes.empty())
            continue;

        const glm::mat4 worldMatrix = object->getWorldMatrix();

        shadowGroups[object->model.get()].push_back(VisibleInstance{object.get(), worldMatrix});

        // Only camera-visible objects contribute to the forward and shared pre-passes.
        if (!object->isVisible(frustum, worldMatrix))
            continue;

        instanceGroups[object->model.get()].push_back(VisibleInstance{object.get(), worldMatrix});
    }
    if (profilingEnabled) {
        profilerAddCpu(ProfilePass::CullingAndGrouping, std::chrono::duration<float, std::milli>(Clock::now() - cpuBegin).count());
    }

    // Run shadow and shared normal/depth pre-passes before the forward pass.
    if (profilingEnabled) {
        profilerBeginGpu(ProfilePass::Shadow);
        cpuBegin = Clock::now();
    }
    {
        renderer_detail::ScopedDebugGroup debugGroup("Shadow");
        renderShadow(scene, shadowGroups);
    }
    if (profilingEnabled) {
        profilerEndGpu(ProfilePass::Shadow);
        profilerAddCpu(ProfilePass::Shadow, std::chrono::duration<float, std::milli>(Clock::now() - cpuBegin).count());
    }

    // Upload the layer mapping selected for this frame, including unshadowed lights.
    processPointLights(pointLights);

    if (!resizePostProcessTargets(renderWidth, renderHeight)) {
        return std::unexpected(make_error(ErrorCode::OpenGLError, "Failed to resize post-process targets"));
    }

    const bool runSSAO = runtime_settings.ssao && ssaoShader && ssaoShader->isValid() && ssaoBlurShader && ssaoBlurShader->isValid();
    const bool runSSGI =
        runtime_settings.ssgi && ssgiTargetsReady && ssgiShader && ssgiShader->isValid() && ssgiBlurShader && ssgiBlurShader->isValid();
    const bool runSSR = runtime_settings.ssr && ssrTargetsReady && ssrShader && ssrShader->isValid() && ssrBlurShader && ssrBlurShader->isValid();
    const bool runHeightFog = runtime_settings.height_fog && heightFogTargetsReady && heightFogShader && heightFogShader->isValid();
    const bool runVolumetricFog = runtime_settings.volumetric_fog && volumetricFogTargetsReady && volumetricFogShader &&
                                  volumetricFogShader->isValid() && volumetricCompositeShader && volumetricCompositeShader->isValid();

    if ((runSSAO || runSSGI || runSSR || runHeightFog || runVolumetricFog) && prePassShader && prePassShader->isValid()) {
        if (profilingEnabled) {
            profilerBeginGpu(ProfilePass::PrePass);
            cpuBegin = Clock::now();
        }
        {
            renderer_detail::ScopedDebugGroup debugGroup("PrePass");
            renderPrePass(scene, instanceGroups, aspectRatio);
        }
        if (profilingEnabled) {
            profilerEndGpu(ProfilePass::PrePass);
            profilerAddCpu(ProfilePass::PrePass, std::chrono::duration<float, std::milli>(Clock::now() - cpuBegin).count());
        }
    }

    if (runSSAO) {
        if (profilingEnabled) {
            profilerBeginGpu(ProfilePass::SSAO);
            cpuBegin = Clock::now();
        }
        {
            renderer_detail::ScopedDebugGroup debugGroup("SSAO");
            renderSSAO(scene, aspectRatio);
        }
        if (profilingEnabled) {
            profilerEndGpu(ProfilePass::SSAO);
            profilerAddCpu(ProfilePass::SSAO, std::chrono::duration<float, std::milli>(Clock::now() - cpuBegin).count());
        }
    }

    if (runSSGI) {
        if (profilingEnabled) {
            profilerBeginGpu(ProfilePass::SSGI);
            cpuBegin = Clock::now();
        }
        {
            renderer_detail::ScopedDebugGroup debugGroup("SSGI");
            renderSSGI(scene, instanceGroups, aspectRatio);
        }
        if (profilingEnabled) {
            profilerEndGpu(ProfilePass::SSGI);
            profilerAddCpu(ProfilePass::SSGI, std::chrono::duration<float, std::milli>(Clock::now() - cpuBegin).count());
        }
    }

    if (runSSR) {
        if (profilingEnabled) {
            profilerBeginGpu(ProfilePass::SSR);
            cpuBegin = Clock::now();
        }
        {
            renderer_detail::ScopedDebugGroup debugGroup("SSR");
            renderSSR(scene, aspectRatio, runSSGI);
        }
        if (profilingEnabled) {
            profilerEndGpu(ProfilePass::SSR);
            profilerAddCpu(ProfilePass::SSR, std::chrono::duration<float, std::milli>(Clock::now() - cpuBegin).count());
        }
    }

    if (runtime_settings.ssgi_debug_view && runtime_settings.ssgi && ssgiDebugShader && ssgiDebugShader->isValid()) {
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(outputFramebuffer));
        glViewport(0, 0, framebufferWidth, framebufferHeight);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_BLEND);

        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, ssgiBlurTexture);

        ssgiDebugShader->use();
        ssgiDebugShader->set("ssgiInput", 0);
        ssgiDebugShader->set("displayIntensity", sanitizeAtLeast(runtime_settings.ssgi_intensity, 0.01f, 0.35f));

        renderQuad();

        glEnable(GL_DEPTH_TEST);
        glEnable(GL_BLEND);
        if (profilingEnabled) {
            profilerCollectGpuResults();
            profilerMaybeLog();
        }
        return {};
    }

    if (runtime_settings.ssr_debug_view && runtime_settings.ssr && ssrDebugShader && ssrDebugShader->isValid()) {
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(outputFramebuffer));
        glViewport(0, 0, framebufferWidth, framebufferHeight);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_BLEND);

        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, ssrBlurTexture);

        ssrDebugShader->use();
        ssrDebugShader->set("ssrInput", 0);

        renderQuad();

        glEnable(GL_DEPTH_TEST);
        glEnable(GL_BLEND);
        if (profilingEnabled) {
            profilerCollectGpuResults();
            profilerMaybeLog();
        }
        return {};
    }

    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, sceneColorFBO);
    glViewport(0, 0, renderWidth, renderHeight);
    glDepthMask(GL_TRUE);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    // Draw opaque geometry first to populate depth, then skybox to reduce overdraw.
    if (profilingEnabled) {
        profilerBeginGpu(ProfilePass::ForwardOpaque);
        cpuBegin = Clock::now();
    }
    {
        renderer_detail::ScopedDebugGroup debugGroup("Forward Opaque");
        renderObjects(scene, instanceGroups, camera, aspectRatio, true, true, false, false);
    }

    // Skybox is drawn after opaque objects with depth test LEQUAL so it only shades
    // background pixels (skybox shader outputs depth 1.0 via pos.xyww).
    {
        renderer_detail::ScopedDebugGroup debugGroup("Skybox");
        renderSkybox(scene.getCubeMap(), camera, aspectRatio);
    }
    if (profilingEnabled) {
        profilerEndGpu(ProfilePass::ForwardOpaque);
        profilerAddCpu(ProfilePass::ForwardOpaque, std::chrono::duration<float, std::milli>(Clock::now() - cpuBegin).count());
    }

    // Particles go last: they are translucent, depth-test against the scene and
    // blend over both the skybox and the geometry without writing depth.
    if (profilingEnabled) {
        profilerBeginGpu(ProfilePass::Particles);
        cpuBegin = Clock::now();
    }
    {
        renderer_detail::ScopedDebugGroup debugGroup("Particles");
        renderParticles(scene.getParticleSystems(), camera, aspectRatio);

        for (const GpuParticleSystem* gpuParticles : scene.getGpuParticleSystems()) {
            if (gpuParticles) {
                gpuParticles->draw(camera, aspectRatio);
            }
        }
    }
    if (profilingEnabled) {
        profilerEndGpu(ProfilePass::Particles);
        profilerAddCpu(ProfilePass::Particles, std::chrono::duration<float, std::milli>(Clock::now() - cpuBegin).count());
    }

    sceneColorHistoryValid = true;

    GLuint postProcessInput = sceneColorTexture;

    if (runHeightFog) {
        if (profilingEnabled) {
            profilerBeginGpu(ProfilePass::HeightFog);
            cpuBegin = Clock::now();
        }
        {
            renderer_detail::ScopedDebugGroup debugGroup("HeightFog");
            renderHeightFog(scene, aspectRatio);
        }
        if (profilingEnabled) {
            profilerEndGpu(ProfilePass::HeightFog);
            profilerAddCpu(ProfilePass::HeightFog, std::chrono::duration<float, std::milli>(Clock::now() - cpuBegin).count());
        }
        postProcessInput = heightFogTexture;
    }

    if (runVolumetricFog) {
        renderer_detail::ScopedDebugGroup debugGroup("VolumetricFog");
        renderVolumetricFog(scene, aspectRatio, postProcessInput);
        postProcessInput = volumetricCompositeTexture;
    }

    if (profilingEnabled) {
        profilerBeginGpu(ProfilePass::PostProcessing);
        cpuBegin = Clock::now();
    }
    VoidResult postResult;
    {
        renderer_detail::ScopedDebugGroup debugGroup("PostProcessing");
        postResult = renderPostProcessing(static_cast<GLuint>(outputFramebuffer), postProcessInput);
    }
    if (!postResult) {
        if (profilingEnabled) {
            profilerEndGpu(ProfilePass::PostProcessing);
            profilerCollectGpuResults();
        }
        return postResult;
    }
    if (profilingEnabled) {
        profilerEndGpu(ProfilePass::PostProcessing);
        profilerAddCpu(ProfilePass::PostProcessing, std::chrono::duration<float, std::milli>(Clock::now() - cpuBegin).count());
        profilerCollectGpuResults();
        profilerMaybeLog();
    }

    return {};
}

} // namespace knot
