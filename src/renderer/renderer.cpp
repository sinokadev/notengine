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

    const bool profilingEnabled = profilerEnabled();
    profiler.setAutoLog(runtime_settings.profiling_auto_log);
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
        profiler.addCpu(ProfilePass::CullingAndGrouping, std::chrono::duration<float, std::milli>(Clock::now() - cpuBegin).count(), true);
    }

    // Run shadow and shared normal/depth pre-passes before the forward pass.
    if (profilingEnabled) {
        profiler.beginGpu(ProfilePass::Shadow, true);
        cpuBegin = Clock::now();
    }
    {
        renderer_detail::ScopedDebugGroup debugGroup("Shadow");
        renderShadow(scene, shadowGroups);
    }
    if (profilingEnabled) {
        profiler.endGpu(ProfilePass::Shadow, true);
        profiler.addCpu(ProfilePass::Shadow, std::chrono::duration<float, std::milli>(Clock::now() - cpuBegin).count(), true);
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

    const bool hasPrePass = (runSSAO || runSSGI || runSSR || runHeightFog || runVolumetricFog) && prePassShader && prePassShader->isValid();
    if (hasPrePass) {
        if (profilingEnabled) {
            profiler.beginGpu(ProfilePass::PrePass, true);
            cpuBegin = Clock::now();
        }
        {
            renderer_detail::ScopedDebugGroup debugGroup("PrePass");
            renderPrePass(scene, instanceGroups, aspectRatio);
        }
        if (profilingEnabled) {
            profiler.endGpu(ProfilePass::PrePass, true);
            profiler.addCpu(ProfilePass::PrePass, std::chrono::duration<float, std::milli>(Clock::now() - cpuBegin).count(), true);
        }
    }

    if (runSSAO) {
        if (profilingEnabled) {
            profiler.beginGpu(ProfilePass::SSAO, true);
            cpuBegin = Clock::now();
        }
        {
            renderer_detail::ScopedDebugGroup debugGroup("SSAO");
            renderSSAO(scene, aspectRatio);
        }
        if (profilingEnabled) {
            profiler.endGpu(ProfilePass::SSAO, true);
            profiler.addCpu(ProfilePass::SSAO, std::chrono::duration<float, std::milli>(Clock::now() - cpuBegin).count(), true);
        }
    }

    if (runSSGI) {
        if (profilingEnabled) {
            profiler.beginGpu(ProfilePass::SSGI, true);
            cpuBegin = Clock::now();
        }
        {
            renderer_detail::ScopedDebugGroup debugGroup("SSGI");
            renderSSGI(scene, instanceGroups, aspectRatio);
        }
        if (profilingEnabled) {
            profiler.endGpu(ProfilePass::SSGI, true);
            profiler.addCpu(ProfilePass::SSGI, std::chrono::duration<float, std::milli>(Clock::now() - cpuBegin).count(), true);
        }
    }

    if (runSSR) {
        if (profilingEnabled) {
            profiler.beginGpu(ProfilePass::SSR, true);
            cpuBegin = Clock::now();
        }
        {
            renderer_detail::ScopedDebugGroup debugGroup("SSR");
            renderSSR(scene, aspectRatio, runSSGI);
        }
        if (profilingEnabled) {
            profiler.endGpu(ProfilePass::SSR, true);
            profiler.addCpu(ProfilePass::SSR, std::chrono::duration<float, std::milli>(Clock::now() - cpuBegin).count(), true);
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
        ssgiDebugShader->set("displayIntensity", sanitizeAtLeast(runtime_settings.ssgi_intensity, 0.01f, 0.75f));

        renderQuad();

        glEnable(GL_DEPTH_TEST);
        glEnable(GL_BLEND);
        if (profilingEnabled) {
            profiler.collectGpuResults(true);
            profiler.maybeLog(true);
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
            profiler.collectGpuResults(true);
            profiler.maybeLog(true);
        }
        return {};
    }

    const bool reusePrePassDepth = hasPrePass && ssaoWidth == renderWidth && ssaoHeight == renderHeight;
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, sceneColorFBO);
    glViewport(0, 0, renderWidth, renderHeight);
    glDepthMask(GL_TRUE);
    if (reusePrePassDepth) {
        glClear(GL_COLOR_BUFFER_BIT);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, prePassFBO);
        glBlitFramebuffer(0, 0, renderWidth, renderHeight, 0, 0, renderWidth, renderHeight, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    } else {
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    }

    // Draw opaque geometry first to populate depth, then skybox to reduce overdraw.
    if (profilingEnabled) {
        profiler.beginGpu(ProfilePass::ForwardOpaque, true);
        cpuBegin = Clock::now();
    }
    {
        renderer_detail::ScopedDebugGroup debugGroup("Forward Opaque");
        renderObjects(scene, instanceGroups, camera, aspectRatio, true, true, false, false, reusePrePassDepth);
    }

    // Skybox is drawn after opaque objects with depth test LEQUAL so it only shades
    // background pixels (skybox shader outputs depth 1.0 via pos.xyww).
    {
        renderer_detail::ScopedDebugGroup debugGroup("Skybox");
        renderSkybox(scene.getCubeMap(), camera, aspectRatio);
    }
    if (profilingEnabled) {
        profiler.endGpu(ProfilePass::ForwardOpaque, true);
        profiler.addCpu(ProfilePass::ForwardOpaque, std::chrono::duration<float, std::milli>(Clock::now() - cpuBegin).count(), true);
    }

    // Particles go last: they are translucent, depth-test against the scene and
    // blend over both the skybox and the geometry without writing depth.
    if (profilingEnabled) {
        profiler.beginGpu(ProfilePass::Particles, true);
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
        profiler.endGpu(ProfilePass::Particles, true);
        profiler.addCpu(ProfilePass::Particles, std::chrono::duration<float, std::milli>(Clock::now() - cpuBegin).count(), true);
    }

    if (runtime_settings.sh_probe_grid_debug_view) {
        if (const auto shGrid = scene.getShProbeGrid()) {
            renderer_detail::ScopedDebugGroup debugGroup("SH Probe Grid Debug");
            const glm::mat4 vp = camera.getProjectionMatrix(aspectRatio) * camera.getViewMatrix();
            shGrid->drawDebugGridLines(vp, camera.position);
        }
    }

    sceneColorHistoryValid = true;

    GLuint postProcessInput = sceneColorTexture;

    if (runHeightFog) {
        if (profilingEnabled) {
            profiler.beginGpu(ProfilePass::HeightFog, true);
            cpuBegin = Clock::now();
        }
        {
            renderer_detail::ScopedDebugGroup debugGroup("HeightFog");
            renderHeightFog(scene, aspectRatio);
        }
        if (profilingEnabled) {
            profiler.endGpu(ProfilePass::HeightFog, true);
            profiler.addCpu(ProfilePass::HeightFog, std::chrono::duration<float, std::milli>(Clock::now() - cpuBegin).count(), true);
        }
        postProcessInput = heightFogTexture;
    }

    if (runVolumetricFog) {
        if (profilingEnabled) {
            profiler.beginGpu(ProfilePass::VolumetricFog, true);
            cpuBegin = Clock::now();
        }
        {
            renderer_detail::ScopedDebugGroup debugGroup("VolumetricFog");
            renderVolumetricFog(scene, aspectRatio, postProcessInput);
        }
        if (profilingEnabled) {
            profiler.endGpu(ProfilePass::VolumetricFog, true);
            profiler.addCpu(ProfilePass::VolumetricFog, std::chrono::duration<float, std::milli>(Clock::now() - cpuBegin).count(), true);
        }
        postProcessInput = volumetricCompositeTexture;
    }

    if (profilingEnabled) {
        profiler.beginGpu(ProfilePass::PostProcessing, true);
        cpuBegin = Clock::now();
    }
    VoidResult postResult;
    {
        renderer_detail::ScopedDebugGroup debugGroup("PostProcessing");
        postResult = renderPostProcessing(static_cast<GLuint>(outputFramebuffer), postProcessInput);
    }
    if (!postResult) {
        if (profilingEnabled) {
            profiler.endGpu(ProfilePass::PostProcessing, true);
            profiler.collectGpuResults(true);
        }
        return postResult;
    }
    if (profilingEnabled) {
        profiler.endGpu(ProfilePass::PostProcessing, true);
        profiler.addCpu(ProfilePass::PostProcessing, std::chrono::duration<float, std::milli>(Clock::now() - cpuBegin).count(), true);
        profiler.collectGpuResults(true);
        profiler.maybeLog(true);
    }

    return {};
}

} // namespace knot
