#include <knot/renderer.h>
#include <glad/gl.h>

#include <algorithm>
#include <chrono>
#include <cmath>

#include <knot/manager.h>
#include <knot/state.h>
#include <knot/utility.h>

#include "renderer_internal.h"

namespace knot {
using renderer_detail::sanitizeAtLeast;

Renderer& Renderer::get() {
    ShaderManager::get();
    static Renderer instance;
    return instance;
}

Renderer::~Renderer() {
    shutdown();
}

unsigned int Renderer::bakeHDRMapToCubemap(unsigned int hdrTexture2D, int size) {
    return knot::bakeHDRMapToCubemap(hdrTexture2D, size);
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

    framebufferWidth = fbWidth;
    framebufferHeight = fbHeight;
    updateRenderResolution();

    resizeSSAOTargets(renderWidth, renderHeight);

    glViewport(0, 0, framebufferWidth, framebufferHeight);
}

VoidResult Renderer::renderScene(Scene& scene, float aspectRatio) {
    if (!initialized) {
        return std::unexpected(make_error(ErrorCode::NotInitialized, "Renderer is not initialized"));
    }

    updateRenderResolution();
    resizeSSAOTargets(renderWidth, renderHeight);
    activeScene = &scene;

    GLint outputFramebuffer = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &outputFramebuffer);

    // var
    const auto& camera = scene.getCamera();
    auto& objectManager = scene.getObjectManager();
    auto& lightManager = scene.getLightManager();

    // Cache the scene lights for both shadowing and the main pass.
    const auto dirLights = lightManager.getDirLights();
    const auto pointLights = lightManager.getPointLights();

    // Group visible instances for the forward and shadow passes.
    instanceGroups.clear();
    shadowGroups.clear();

    const Frustum& frustum = camera.getFrustum(aspectRatio);

    // Build the shadow list and cull the main-pass list against the camera.
    for (const auto& object : objectManager.getObjects()) {
        if (!object->model || object->model->subMeshes.empty())
            continue;

        glm::mat4 worldMatrix = object->getWorldMatrix();

        shadowGroups[object->model.get()].push_back(VisibleInstance{object.get(), worldMatrix});

        // Only camera-visible objects contribute to the forward and shared pre-passes.
        if (!object->isVisible(frustum, worldMatrix))
            continue;

        instanceGroups[object->model.get()].push_back(VisibleInstance{object.get(), worldMatrix});
    }

    // Run shadow and shared normal/depth pre-passes before the forward pass.
    renderShadow(scene, shadowGroups);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(outputFramebuffer));
    glViewport(0, 0, framebufferWidth, framebufferHeight);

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

    if ((runSSAO || runSSGI || runSSR || runHeightFog) && prePassShader && prePassShader->isValid()) {
        renderPrePass(scene, instanceGroups, aspectRatio);
    }

    renderSSAO(scene, aspectRatio);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(outputFramebuffer));
    glViewport(0, 0, framebufferWidth, framebufferHeight);

    renderSSGI(scene, instanceGroups, aspectRatio);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(outputFramebuffer));
    glViewport(0, 0, framebufferWidth, framebufferHeight);

    renderSSR(scene, aspectRatio, runSSGI);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(outputFramebuffer));
    glViewport(0, 0, framebufferWidth, framebufferHeight);

    if (runtime_settings.ssgi_debug_view && runtime_settings.ssgi && ssgiDebugShader && ssgiDebugShader->isValid()) {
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
        return {};
    }

    if (runtime_settings.ssr_debug_view && runtime_settings.ssr && ssrDebugShader && ssrDebugShader->isValid()) {
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_BLEND);

        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, ssrBlurTexture);

        ssrDebugShader->use();
        ssrDebugShader->set("ssrInput", 0);

        renderQuad();

        glEnable(GL_DEPTH_TEST);
        glEnable(GL_BLEND);
        return {};
    }

    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, sceneColorFBO);
    glViewport(0, 0, renderWidth, renderHeight);
    glDepthMask(GL_TRUE);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    // Draw the sky and forward-lit geometry.
    renderSkybox(scene.getCubeMap(), camera, aspectRatio);

    renderObjects(scene, instanceGroups, camera, aspectRatio, true, true, false, false);

    // Particles go last: they are translucent, depth-test against the scene and
    // blend over both the skybox and the geometry without writing depth.
    renderParticles(scene.getParticleSystems(), camera, aspectRatio);

    for (const GpuParticleSystem* gpuParticles : scene.getGpuParticleSystems()) {
        if (gpuParticles) {
            gpuParticles->draw(camera, aspectRatio);
        }
    }

    sceneColorHistoryValid = true;

    GLuint postProcessInput = sceneColorTexture;

    if (runHeightFog) {
        renderHeightFog(scene, aspectRatio);
        postProcessInput = heightFogTexture;
    }

    if (auto postResult = renderPostProcessing(static_cast<GLuint>(outputFramebuffer), postProcessInput); !postResult) {
        return postResult;
    }

    return {};
}

} // namespace knot
