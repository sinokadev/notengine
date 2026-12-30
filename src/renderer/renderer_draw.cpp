#include <knot/renderer.h>
#include <glad/gl.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <knot/state.h>

#include "renderer_internal.h"

namespace knot {
namespace {

constexpr float directionalShadowNearPlane = 0.1f;
constexpr float directionalShadowFarPlane = 30.0f;

} // namespace

using renderer_detail::restoreCullState;
using renderer_detail::sanitizeAtLeast;
using renderer_detail::sanitizeNonNegative;
using renderer_detail::setMaterialCullState;

void Renderer::processDirLights(const std::shared_ptr<Shader>& shader, const std::vector<const DirLight*>& dirLights) {
    if (!shader)
        return;

    const DirLight* activeDirLight = renderer_detail::selectActiveDirLight(dirLights);

    // Upload the selected light, or clear the uniforms when none is usable.
    if (activeDirLight) {
        shader->set("dirLight.direction", activeDirLight->getDirection());
        shader->set("dirLight.ambient", activeDirLight->ambient);
        shader->set("dirLight.diffuse", activeDirLight->diffuse);
        shader->set("dirLight.specular", activeDirLight->specular);
    } else {
        shader->set("dirLight.direction", glm::vec3(0.0f, -1.0f, 0.0f));

        shader->set("dirLight.ambient", glm::vec3(0.0f));
        shader->set("dirLight.diffuse", glm::vec3(0.0f));
        shader->set("dirLight.specular", glm::vec3(0.0f));
    }
}

void Renderer::processPointLights(const std::vector<const PbrPointLight*>& pointLights) {
    gpuPointLights.clear();
    gpuPointLights.reserve(pointLights.size());

    // Map shadow-casting lights to their cube-array layer.
    pointShadowLayerLookup.clear();
    pointShadowLayerLookup.reserve(shadowedPointLights.size());

    for (std::size_t i = 0; i < shadowedPointLights.size(); ++i) {
        pointShadowLayerLookup.emplace(shadowedPointLights[i], static_cast<int>(i));
    }

    // Pack scene lights into the GPU buffer layout.
    for (const auto* light : pointLights) {
        GPUMovingPointLight gpuLight;

        const auto layer = pointShadowLayerLookup.find(light);
        const int shadowLayer = light->castsShadow && layer != pointShadowLayerLookup.end() ? layer->second : -1;

        gpuLight.position = glm::vec4(light->position, static_cast<float>(shadowLayer));
        gpuLight.color = glm::vec4(light->color, light->intensity);
        gpuLight.radius = light->radius > 0.0f ? light->radius : 5.0f * std::sqrt(std::max(0.0f, light->intensity));

        gpuLight.constant = 1.0f;
        gpuLight.linear = 0.09f;
        gpuLight.quadratic = 0.032f;

        gpuPointLights.push_back(gpuLight);
    }

    // Upload the packed light list to the shader storage buffer.
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, lightSSBO);

    if (!gpuPointLights.empty()) {
        glBufferData(GL_SHADER_STORAGE_BUFFER, gpuPointLights.size() * sizeof(GPUMovingPointLight), gpuPointLights.data(), GL_DYNAMIC_DRAW);
    }

    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, lightSSBO);

    glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
}

void Renderer::uploadCameraAndFrameUniforms(const std::shared_ptr<Shader>& shader, const Camera& camera, float aspectRatio, bool isInstanced,
                                            bool captureRadiance, const glm::mat4* modelMatrix) const {
    if (!shader || !shader->isValid())
        return;

    const std::uint64_t cameraTransformVersion = camera.getTransformVersion();
    if (cameraUniformCacheCamera != &camera || cameraUniformCacheFrame != frameCount ||
        cameraUniformCacheTransformVersion != cameraTransformVersion || cameraUniformCacheAspect != aspectRatio) {
        cameraUniformCacheCamera = &camera;
        cameraUniformCacheFrame = frameCount;
        cameraUniformCacheTransformVersion = cameraTransformVersion;
        cameraUniformCacheAspect = aspectRatio;
        cameraUniformView = camera.getViewMatrix();
        cameraUniformProjection = camera.getProjectionMatrix(aspectRatio);
        cameraUniformViewProjection = cameraUniformProjection * cameraUniformView;
        cameraUniformInverseView = glm::inverse(cameraUniformView);
        cameraUniformInverseProjection = glm::inverse(cameraUniformProjection);
        cameraUniformInverseViewProjection = glm::inverse(cameraUniformViewProjection);
    }

    // Draw mode flags.
    shader->set("isInstanced", isInstanced);
    shader->set("reflectionProbeCapture", captureRadiance);

    // Object transform (non-instanced draws only).
    if (modelMatrix != nullptr) {
        shader->set("model", *modelMatrix);
        shader->set("normalMatrix", glm::mat3(glm::transpose(glm::inverse(*modelMatrix))));
    }

    // Camera matrices and basis vectors.
    shader->set("view", cameraUniformView);
    shader->set("projection", cameraUniformProjection);
    shader->set("viewProjection", cameraUniformViewProjection);
    shader->set("invView", cameraUniformInverseView);
    shader->set("invProjection", cameraUniformInverseProjection);
    shader->set("invViewProjection", cameraUniformInverseViewProjection);
    shader->set("cameraPos", camera.position);
    shader->set("cameraFront", camera.getFront());
    shader->set("cameraRight", camera.getRight());
    shader->set("cameraUp", camera.getUp());
    shader->set("nearPlane", camera.nearPlane);
    shader->set("farPlane", camera.farPlane);
    shader->set("orthographicProjection", std::abs(cameraUniformProjection[3][3]) > 0.5f);

    // Viewport and timing uniforms.
    const float safeW = static_cast<float>(std::max(1, renderWidth));
    const float safeH = static_cast<float>(std::max(1, renderHeight));
    shader->set("resolution", glm::vec2(safeW, safeH));
    shader->set("texelSize", glm::vec2(1.0f / safeW, 1.0f / safeH));
    shader->set("aspectRatio", aspectRatio);
    shader->set("time", static_cast<float>(elapsedTime));
    shader->set("deltaTime", frameDeltaTime);
    shader->set("frameCount", static_cast<int>(frameCount));
}

void Renderer::renderInstanced(const std::shared_ptr<Model>& model, const std::vector<VisibleInstance>& instances, const Camera& camera,
                               float aspectRatio, bool captureRadiance) {
    if (!model || model->subMeshes.empty() || instances.empty())
        return;

    instanceDataScratch.clear();
    instanceDataScratch.reserve(instances.size());

    for (const auto& inst : instances) {
        instanceDataScratch.push_back({inst.worldMatrix});
    }

    // Upload transforms once, then draw each submesh as one instanced batch.
    glBindBuffer(GL_ARRAY_BUFFER, instanceVBO);

    glBufferData(GL_ARRAY_BUFFER, instanceDataScratch.size() * sizeof(InstanceData), instanceDataScratch.data(), GL_STREAM_DRAW);

    for (const auto& subMesh : model->subMeshes) {
        if (!subMesh.mesh || !subMesh.material || !subMesh.mesh->isReady())
            continue;

        auto baseShader = subMesh.material->getShader();

        if (!baseShader || !baseShader->isValid())
            continue;

        const auto& deformer = subMesh.material->getVertexDeformer();
        auto shader = deformer ? renderer_detail::getOrCreateDeformedShader(baseShader, deformer, "forward") : baseShader;
        const bool isDeformedVariant = (shader != baseShader);

        const bool cullWasEnabled = setMaterialCullState(subMesh.material);
        if (isDeformedVariant) {
            shader->use();
            subMesh.material->bindWithShader(shader);
            if (deformer->bind) {
                deformer->bind(*shader);
            }
        } else {
            shader->use();
            subMesh.material->bind();
        }

        // Set the per-draw mode, camera, viewport, and timing uniforms.
        uploadCameraAndFrameUniforms(shader, camera, aspectRatio, true, captureRadiance);

        subMesh.mesh->setupInstanceAttributes(instanceVBO);

        // Draw this submesh for all instances in the group.
        glBindVertexArray(subMesh.mesh->vao);

        glDrawElementsInstanced(GL_TRIANGLES, subMesh.mesh->indexCount, GL_UNSIGNED_INT, nullptr, static_cast<GLsizei>(instanceDataScratch.size()));

        glBindVertexArray(0);
        restoreCullState(cullWasEnabled);
    }
}

void Renderer::renderSingle(const std::shared_ptr<Model>& model, const glm::mat4& worldMatrix, const Camera& camera, float aspectRatio,
                            bool captureRadiance) {
    if (!model || model->subMeshes.empty())
        return;

    for (const auto& subMesh : model->subMeshes) {
        if (!subMesh.mesh || !subMesh.material || !subMesh.mesh->isReady())
            continue;

        auto baseShader = subMesh.material->getShader();
        if (!baseShader || !baseShader->isValid())
            continue;

        const auto& deformer = subMesh.material->getVertexDeformer();
        auto shader = deformer ? renderer_detail::getOrCreateDeformedShader(baseShader, deformer, "forward") : baseShader;
        const bool isDeformedVariant = (shader != baseShader);

        const bool cullWasEnabled = setMaterialCullState(subMesh.material);

        if (isDeformedVariant) {
            shader->use();
            subMesh.material->bindWithShader(shader);
            if (deformer->bind) {
                deformer->bind(*shader);
            }
        } else {
            shader->use();
            subMesh.material->bind();
        }

        // Set the object transform, camera, viewport, and timing uniforms.
        uploadCameraAndFrameUniforms(shader, camera, aspectRatio, false, captureRadiance, &worldMatrix);

        glBindVertexArray(subMesh.mesh->vao);

        glDrawElements(GL_TRIANGLES, subMesh.mesh->indexCount, GL_UNSIGNED_INT, nullptr);

        glBindVertexArray(0);
        restoreCullState(cullWasEnabled);
    }
}

VoidResult Renderer::renderObject(const VisibleInstance& instance, const Camera& camera, float aspectRatio, bool captureRadiance) {
    if (!initialized) {
        return std::unexpected(make_error(ErrorCode::NotInitialized, "Renderer is not initialized"));
    }

    if (!instance.object) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Visible instance has no object"));
    }

    const auto& object = *instance.object;

    if (!object.model)
        return {};

    if (object.model->subMeshes.empty()) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Object model has no sub-meshes"));
    }

    renderSingle(object.model, instance.worldMatrix, camera, aspectRatio, captureRadiance);
    return {};
}

VoidResult Renderer::renderObject(const Object& object, const Camera& camera, float aspectRatio, bool captureRadiance) {
    return renderObject(VisibleInstance{&object, object.getWorldMatrix()}, camera, aspectRatio, captureRadiance);
}

void Renderer::renderSkybox(unsigned int cubemapID, const Camera& camera, float aspectRatio, bool captureRadiance) {
    if (!runtime_settings.skymap)
        return;

    glDepthMask(GL_FALSE);
    glDepthFunc(GL_LEQUAL);
    glDisable(GL_CULL_FACE);

    glm::mat4 view = glm::mat4(glm::mat3(camera.getViewMatrix()));
    glm::mat4 projection = camera.getProjectionMatrix(aspectRatio);

    if (runtime_settings.atmospheric_scattering && atmosphericSkyShader && atmosphericSkyShader->isValid()) {
        glm::vec3 sunDirection(0.0f, 1.0f, 0.0f);
        glm::vec3 sunColor(1.0f, 0.98f, 0.94f);
        if (activeScene) {
            if (const DirLight* activeDirLight = renderer_detail::selectActiveDirLight(activeScene->getLightManager().getDirLights())) {
                glm::vec3 dir = -activeDirLight->getDirection();
                if (glm::length(dir) > 0.0001f) {
                    sunDirection = glm::normalize(dir);
                }
                sunColor = glm::max(activeDirLight->color, glm::vec3(0.0f));
            }
        }

        atmosphericSkyShader->use();
        atmosphericSkyShader->set("view", view);
        atmosphericSkyShader->set("projection", projection);
        atmosphericSkyShader->set("u_SunDirection", sunDirection);
        atmosphericSkyShader->set("u_SunColor", sunColor);
        atmosphericSkyShader->set("u_SunIntensity", sanitizeNonNegative(runtime_settings.atmospheric_sun_intensity, 20.0f));
        atmosphericSkyShader->set("u_RayleighScale", sanitizeNonNegative(runtime_settings.atmospheric_rayleigh_scale, 1.0f));
        atmosphericSkyShader->set("u_MieScale", sanitizeNonNegative(runtime_settings.atmospheric_mie_scale, 1.0f));
        atmosphericSkyShader->set("u_AmbientIntensity", sanitizeNonNegative(runtime_settings.ambient, 1.0f));
        atmosphericSkyShader->set("u_CaptureRadiance", captureRadiance);

        glBindVertexArray(skyboxMesh->vao);
        glDrawElements(GL_TRIANGLES, skyboxMesh->indexCount, GL_UNSIGNED_INT, nullptr);
    } else {
        // Remove camera translation so the skybox stays centered around the view.
        skyboxShader->use();

        skyboxShader->set("view", view);
        skyboxShader->set("projection", projection);
        skyboxShader->set("ambientIntensity", sanitizeNonNegative(runtime_settings.ambient, 1.0f));
        skyboxShader->set("captureRadiance", captureRadiance);

        // Bind the cubemap and draw the skybox cube.
        glBindVertexArray(skyboxMesh->vao);

        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_CUBE_MAP, cubemapID);
        skyboxShader->set("skybox", 0);

        glDrawElements(GL_TRIANGLES, skyboxMesh->indexCount, GL_UNSIGNED_INT, nullptr);
    }

    // Restore the depth and culling state used by the main scene pass.
    glBindVertexArray(0);
    glEnable(GL_CULL_FACE);
    glDepthFunc(GL_LESS);
    glDepthMask(GL_TRUE);
}

void Renderer::renderParticles(const std::vector<const ParticleSystem*>& systems, const Camera& camera, float aspectRatio) {
    if (!initialized || !particleShader || !particleShader->isValid() || systems.empty())
        return;

    // Pack every live particle of every system into one contiguous instance list.
    particleInstances.clear();

    for (const ParticleSystem* system : systems) {
        if (!system)
            continue;

        const auto& particles = system->particles();
        const std::size_t alive = system->aliveCount();

        for (std::size_t i = 0; i < alive && i < particles.size(); ++i) {
            const Particle& particle = particles[i];

            if (particle.size <= 0.0f || particle.color.a <= 0.0f)
                continue;

            particleInstances.push_back(
                ParticleInstance{particle.position, particle.size, particle.velocity, particle.normalizedAge(), particle.color});
        }
    }

    if (particleInstances.empty())
        return;

    glBindBuffer(GL_ARRAY_BUFFER, particleInstanceVBO);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(particleInstances.size() * sizeof(ParticleInstance)), particleInstances.data(),
                 GL_STREAM_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0);

    // Save the pieces of state this pass borrows, then set up the translucent
    // depth-tested / depth-write-off configuration it needs.
    const GLboolean depthTestWasEnabled = glIsEnabled(GL_DEPTH_TEST);
    const GLboolean cullFaceWasEnabled = glIsEnabled(GL_CULL_FACE);
    const GLboolean blendWasEnabled = glIsEnabled(GL_BLEND);

    GLboolean depthWriteWasEnabled = GL_TRUE;
    glGetBooleanv(GL_DEPTH_WRITEMASK, &depthWriteWasEnabled);

    GLint previousSrcRgb = GL_SRC_ALPHA;
    GLint previousDstRgb = GL_ONE_MINUS_SRC_ALPHA;
    GLint previousSrcAlpha = GL_ONE;
    GLint previousDstAlpha = GL_ONE_MINUS_SRC_ALPHA;

    glGetIntegerv(GL_BLEND_SRC_RGB, &previousSrcRgb);
    glGetIntegerv(GL_BLEND_DST_RGB, &previousDstRgb);
    glGetIntegerv(GL_BLEND_SRC_ALPHA, &previousSrcAlpha);
    glGetIntegerv(GL_BLEND_DST_ALPHA, &previousDstAlpha);

    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    particleShader->use();

    particleShader->set("view", camera.getViewMatrix());
    particleShader->set("projection", camera.getProjectionMatrix(aspectRatio));
    particleShader->set("stretch", particleStretch);
    particleShader->set("maxStretch", sanitizeAtLeast(getEngineConfig().renderer_particle_max_stretch, 1.0f, 24.0f));

    glBindVertexArray(particleVAO);
    glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, static_cast<GLsizei>(particleInstances.size()));
    glBindVertexArray(0);

    // Restore the forward-pass state so whatever runs next sees what it expects.
    glBlendFuncSeparate(static_cast<GLenum>(previousSrcRgb), static_cast<GLenum>(previousDstRgb), static_cast<GLenum>(previousSrcAlpha),
                        static_cast<GLenum>(previousDstAlpha));

    if (!blendWasEnabled)
        glDisable(GL_BLEND);

    glDepthMask(depthWriteWasEnabled);

    if (cullFaceWasEnabled)
        glEnable(GL_CULL_FACE);
    else
        glDisable(GL_CULL_FACE);

    if (!depthTestWasEnabled)
        glDisable(GL_DEPTH_TEST);
}

void Renderer::renderObjects(Scene& scene, const std::unordered_map<const Model*, std::vector<VisibleInstance>>& instanceGroups, const Camera& camera,
                             float aspectRatio, bool useReflectionProbe, bool useSSAO, bool captureRadiance, bool ssgiRadiancePass) {
    const auto& dirLights = scene.getLightManager().getDirLights();
    const auto& pointLights = scene.getLightManager().getPointLights();

    auto setupSceneUniforms = [&](const std::shared_ptr<Shader>& shader) {
        if (!shader || !shader->isValid())
            return;

        shader->use();

        // Upload the scene's directional and point-light data.
        processDirLights(shader, dirLights);
        const DirLight* activeDirLight = renderer_detail::selectActiveDirLight(dirLights);
        shader->set("hasDirLight", activeDirLight != nullptr);
        shader->set("dirLightIntensity", activeDirLight ? activeDirLight->intensity : 0.0f);
        shader->set("dirLightColor", activeDirLight ? activeDirLight->diffuse : glm::vec3(0.0f));

        shader->set("activePointLightCount", static_cast<int>(pointLights.size()));

        // Bind environment skybox cubemap only for shaders that request it.
        if (shader->hasUniform("skyboxMap")) {
            glActiveTexture(GL_TEXTURE19);
            glBindTexture(GL_TEXTURE_CUBE_MAP, scene.getCubeMap());
            shader->set("skyboxMap", 19);
        }

        // Bind image-based lighting resources.
        // Irradiance Map
        glActiveTexture(GL_TEXTURE8);
        glBindTexture(GL_TEXTURE_CUBE_MAP, scene.getIrradianceMap());
        shader->set("irradianceMap", 8);

        // Prefilter Map
        glActiveTexture(GL_TEXTURE9);
        glBindTexture(GL_TEXTURE_CUBE_MAP, scene.getPrefilterMap());
        shader->set("prefilterMap", 9);

        // BRDF LUT
        glActiveTexture(GL_TEXTURE10);
        glBindTexture(GL_TEXTURE_2D, brdfLUTTexture);
        shader->set("brdfLUT", 10);

        // Bind the directional and point-shadow samplers.
        glActiveTexture(GL_TEXTURE11);
        glBindTexture(GL_TEXTURE_2D_ARRAY, depthMap);
        shader->set("csmShadowMap", 11);

        glActiveTexture(GL_TEXTURE6);
        glBindTexture(GL_TEXTURE_2D_ARRAY, depthMapRaw);
        shader->set("csmShadowMapRaw", 6);

        glActiveTexture(GL_TEXTURE16);
        glBindTexture(GL_TEXTURE_2D, legacyDepthMap);
        shader->set("legacyShadowMap", 16);

        glActiveTexture(GL_TEXTURE17);
        glBindTexture(GL_TEXTURE_2D, legacyDepthMapRaw);
        shader->set("legacyShadowMapRaw", 17);

        glActiveTexture(GL_TEXTURE12);
        glBindTexture(GL_TEXTURE_CUBE_MAP_ARRAY, pointDepthMap);
        shader->set("pointShadowMap", 12);

        // Upload shadow filtering options and cascade transforms.
        shader->set("pointShadowCount", pointShadowCount);
        shader->set("shadowsEnabled", runtime_settings.shadow);
        shader->set("dirShadowBias", sanitizeNonNegative(runtime_settings.dir_shadow_bias, 0.0005f));
        shader->set("dirShadowSlopeBias", sanitizeNonNegative(runtime_settings.dir_shadow_slope_bias, 0.0025f));
        shader->set("pointShadowBias", sanitizeNonNegative(runtime_settings.point_shadow_bias, 0.008f));
        shader->set("pointShadowSlopeBias", sanitizeNonNegative(runtime_settings.point_shadow_slope_bias, 0.03f));
        shader->set("shadowPCFSteps", std::clamp(runtime_settings.shadow_pcf_steps, 0, 4));

        shader->set("pcssEnabled", runtime_settings.pcss);

        const float shadowFrustumWidth = sanitizeAtLeast(runtime_settings.dir_shadow_frustum_width, 0.1f, 30.0f);

        shader->set("pcssLightWorldSize", sanitizeNonNegative(runtime_settings.pcss_light_size, 0.005f) * shadowFrustumWidth);
        shader->set("pcssBlockerSamples", std::clamp(runtime_settings.pcss_blocker_samples, 4, 64));
        shader->set("pcssPCFSamples", std::clamp(runtime_settings.pcss_pcf_samples, 4, 64));

        shader->set("dirShadowNearPlane", runtime_settings.csm ? directionalShadowNearPlane : legacyDirShadowNearPlane);
        shader->set("dirShadowFarPlane", runtime_settings.csm ? directionalShadowFarPlane : legacyDirShadowFarPlane);
        shader->set("dirShadowFrustumWidth", runtime_settings.csm ? shadowFrustumWidth : legacyDirShadowFrustumWidth);
        shader->set("csmEnabled", runtime_settings.csm);
        shader->set("dirShadowCascadeCount", runtime_settings.csm ? static_cast<int>(dirShadowCascadeCount) : 1);
        shader->set("csmViewMatrix", scene.getCamera().getViewMatrix());
        shader->set("legacyDirLightSpaceMatrix", dirLightSpaceMatrices[0]);

        for (unsigned int cascade = 0; cascade < EngineConfig::renderer_max_dir_shadow_cascades; ++cascade) {
            shader->set("dirLightSpaceMatrix[" + std::to_string(cascade) + "]", dirLightSpaceMatrices[cascade]);
            shader->set("dirShadowCascadeSplits[" + std::to_string(cascade) + "]", dirShadowCascadeSplits[cascade]);
            shader->set("dirShadowCascadeNear[" + std::to_string(cascade) + "]", dirShadowCascadeNear[cascade]);
            shader->set("dirShadowCascadeFar[" + std::to_string(cascade) + "]", dirShadowCascadeFar[cascade]);
            shader->set("dirShadowCascadeWidth[" + std::to_string(cascade) + "]", dirShadowCascadeWidth[cascade]);
        }

        // Bind screen-space occlusion and indirect-light inputs.
        glActiveTexture(GL_TEXTURE13);
        glBindTexture(GL_TEXTURE_2D, ssaoBlurTexture);
        shader->set("ssaoMap", 13);
        shader->set("ssaoEnabled", useSSAO && runtime_settings.ssao);

        glActiveTexture(GL_TEXTURE5);
        glBindTexture(GL_TEXTURE_2D, ssgiBlurTexture);
        shader->set("ssgiMap", 5);

        glActiveTexture(GL_TEXTURE7);
        glBindTexture(GL_TEXTURE_2D, prePassTexture);
        shader->set("ssgiNormalDepth", 7);

        shader->set("ssgiEnabled", runtime_settings.ssgi && !captureRadiance && !ssgiRadiancePass);
        shader->set("ssgiRadiancePass", ssgiRadiancePass);
        shader->set("ssgiIntensity", sanitizeNonNegative(runtime_settings.ssgi_intensity, 0.35f));

        glActiveTexture(GL_TEXTURE18);
        glBindTexture(GL_TEXTURE_2D, ssrBlurTexture);
        shader->set("ssrMap", 18);
        shader->set("ssrEnabled", runtime_settings.ssr && ssrTargetsReady && !captureRadiance && !ssgiRadiancePass);
        shader->set("ssrIntensity", sanitizeNonNegative(runtime_settings.ssr_intensity, 1.0f));

        // Select local probe maps when available, otherwise use global IBL.
        const auto* probe = scene.getReflectionProbe();
        const bool probeReady =
            runtime_settings.reflection_probe && useReflectionProbe && probe && probe->irradianceMap != 0 && probe->prefilterMap != 0;

        glActiveTexture(GL_TEXTURE14);
        glBindTexture(GL_TEXTURE_CUBE_MAP, probeReady ? probe->irradianceMap : scene.getIrradianceMap());
        shader->set("reflectionProbeIrradianceMap", 14);

        glActiveTexture(GL_TEXTURE15);
        glBindTexture(GL_TEXTURE_CUBE_MAP, probeReady ? probe->prefilterMap : scene.getPrefilterMap());
        shader->set("reflectionProbePrefilterMap", 15);

        shader->set("reflectionProbeEnabled", probeReady);
        shader->set("reflectionProbeIntensity", sanitizeNonNegative(runtime_settings.reflection_probe_intensity, 1.0f));

        if (probeReady) {
            shader->set("reflectionProbePosition", probe->position);
            shader->set("reflectionProbeBoundsMin", probe->boundsMin);
            shader->set("reflectionProbeBoundsMax", probe->boundsMax);
        }

        shader->set("skyIblIntensity", sanitizeNonNegative(runtime_settings.sky_ibl_intensity, 1.0f));

        // [Experimental] Sync hemisphere ambient lighting to procedural atmospheric sky when active.
        shader->set("atmosphericSkyEnabled", runtime_settings.atmospheric_scattering);
        if (runtime_settings.atmospheric_scattering) {
            glm::vec3 sunDir(0.0f, 1.0f, 0.0f);
            glm::vec3 sunColor(1.0f, 0.98f, 0.94f);
            if (const DirLight* activeDirLight = renderer_detail::selectActiveDirLight(dirLights)) {
                glm::vec3 d = -activeDirLight->getDirection();
                if (glm::length(d) > 0.0001f) {
                    sunDir = glm::normalize(d);
                }
                sunColor = glm::max(activeDirLight->color, glm::vec3(0.0f));
            }
            const float sunElevation = glm::clamp(sunDir.y, -0.25f, 1.0f);
            const float dayFactor = glm::smoothstep(-0.08f, 0.28f, sunElevation);
            const float sunsetFactor = glm::smoothstep(-0.10f, 0.04f, sunElevation) * (1.0f - glm::smoothstep(0.06f, 0.35f, sunElevation));

            const glm::vec3 nightZenith(0.02f, 0.03f, 0.07f);
            const glm::vec3 dayZenith(0.16f, 0.38f, 0.85f);
            const glm::vec3 sunsetZenith(0.14f, 0.18f, 0.42f);
            const glm::vec3 zenith = glm::mix(glm::mix(nightZenith, dayZenith, dayFactor), sunsetZenith, sunsetFactor) * sunColor;

            const glm::vec3 nightHorizon(0.03f, 0.04f, 0.08f);
            const glm::vec3 dayHorizon(0.55f, 0.72f, 0.92f);
            const glm::vec3 sunsetHorizon(0.95f, 0.42f, 0.16f);
            const glm::vec3 horizon = glm::mix(glm::mix(nightHorizon, dayHorizon, dayFactor), sunsetHorizon, sunsetFactor) * sunColor;

            const glm::vec3 ground = horizon * glm::vec3(0.26f, 0.23f, 0.20f);

            shader->set("atmosphericZenithColor", zenith);
            shader->set("atmosphericHorizonColor", horizon);
            shader->set("atmosphericGroundColor", ground);
        }

        // Set the remaining global lighting, exposure, and fog uniforms.
        shader->set("maxReflectionLOD", 4.0f);
        shader->set("ambientIntensity", sanitizeNonNegative(runtime_settings.ambient, 1.0f));
        shader->set("exposure",
                    runtime_settings.auto_exposure ? autoExposureDebug.adaptedExposure : sanitizeNonNegative(runtime_settings.exposure, 1.0f));

        shader->set("fogEnabled", runtime_settings.height_fog);
        shader->set("fogColor", runtime_settings.fog_color);
        shader->set("fogSunColor", runtime_settings.fog_sun_color);
        shader->set("fogDensity", sanitizeNonNegative(runtime_settings.fog_density, 0.035f));
        shader->set("fogHeight", std::isfinite(runtime_settings.fog_height) ? runtime_settings.fog_height : 2.0f);
        shader->set("fogHeightFalloff", sanitizeNonNegative(runtime_settings.fog_height_falloff, 0.25f));
        shader->set("maxFogDistance", sanitizeAtLeast(runtime_settings.fog_max_distance, 0.01f, 300.0f));
    };

    struct TranslucentDraw {
        const SubMesh* subMesh;
        glm::mat4 worldMatrix;
        float depth;
    };

    std::vector<TranslucentDraw> translucentDraws;
    std::unordered_map<unsigned int, bool> alphaShaders;
    std::unordered_set<unsigned int> preparedShaders;
    const auto view = camera.getViewMatrix();

    // Establish the opaque depth buffer before blending any translucent pixels.
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

    // Draw opaque fragments first and collect translucent submesh instances.
    for (const auto& [modelKey, instances] : instanceGroups) {
        if (instances.empty())
            continue;

        const auto& model = instances.front().object->model;
        if (!model || model->subMeshes.empty())
            continue;

        // Prepare shader state and find submeshes that support the alpha pass.
        for (const auto& subMesh : model->subMeshes) {
            if (!subMesh.material)
                continue;

            auto baseShader = subMesh.material->getShader();
            if (!baseShader || !baseShader->isValid())
                continue;

            const auto& deformer = subMesh.material->getVertexDeformer();
            auto shader = deformer ? renderer_detail::getOrCreateDeformedShader(baseShader, deformer, "forward") : baseShader;

            if (preparedShaders.insert(shader->getShaderProgram()).second) {
                setupSceneUniforms(shader);

                const bool supportsAlphaPass = shader->hasUniform("alphaPass");
                alphaShaders[shader->getShaderProgram()] = supportsAlphaPass;
                shader->set("alphaPass", 1);
            }

            // Custom shaders without the pass uniform are drawn only once.
            if (subMesh.mesh && subMesh.mesh->isReady() && alphaShaders[shader->getShaderProgram()]) {
                for (const auto& inst : instances) {
                    const auto center = view * inst.worldMatrix * glm::vec4(subMesh.mesh->boundsCenter, 1.0f);
                    translucentDraws.push_back({&subMesh, inst.worldMatrix, -center.z});
                }
            }
        }

        // Use instancing for larger groups; draw smaller groups individually.
        if (instances.size() >= getEngineConfig().renderer_instance_threshold) {
            renderInstanced(model, instances, camera, aspectRatio, captureRadiance);
        } else {
            for (const auto& inst : instances) {
                renderObject(inst, camera, aspectRatio, captureRadiance);
            }
        }
    }

    if (ssgiRadiancePass) {
        glBindVertexArray(0);
        glDepthMask(GL_TRUE);
        return;
    }

    // Sort globally across models and instances. Depth testing remains enabled,
    // but blended fragments must not prevent farther surfaces from contributing.
    std::stable_sort(translucentDraws.begin(), translucentDraws.end(), [](const auto& a, const auto& b) { return a.depth > b.depth; });

    // Prepare screen-space refraction when enabled and at least one translucent PBR material is present.
    bool useRefraction = false;
    GLint refractionViewport[4] = {0, 0, renderWidth, renderHeight};
    if (runtime_settings.refraction && !captureRadiance && refractionTargetsReady && refractionShader && refractionShader->isValid()) {
        for (const auto& draw : translucentDraws) {
            if (const auto* pbr = dynamic_cast<const PbrMaterial*>(draw.subMesh->material.get()); pbr && pbr->getOpacity() < 1.0f) {
                useRefraction = true;
                break;
            }
        }
    }

    if (useRefraction) {
        GLint currentDrawFBO = 0;
        GLint currentReadFBO = 0;
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &currentDrawFBO);
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &currentReadFBO);
        glGetIntegerv(GL_VIEWPORT, refractionViewport);

        const GLint blitW = std::min(refractionViewport[2], postProcessWidth);
        const GLint blitH = std::min(refractionViewport[3], postProcessHeight);
        if (blitW > 0 && blitH > 0) {
            glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(currentDrawFBO));
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, refractionFBO);
            glBlitFramebuffer(refractionViewport[0], refractionViewport[1], refractionViewport[0] + blitW, refractionViewport[1] + blitH, 0, 0, blitW,
                              blitH, GL_COLOR_BUFFER_BIT, GL_LINEAR);
            glBlitFramebuffer(refractionViewport[0], refractionViewport[1], refractionViewport[0] + blitW, refractionViewport[1] + blitH, 0, 0, blitW,
                              blitH, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(currentDrawFBO));
            glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(currentReadFBO));

            glActiveTexture(GL_TEXTURE5);
            glBindTexture(GL_TEXTURE_2D, refractionColorTexture);
            glGenerateMipmap(GL_TEXTURE_2D);
        } else {
            useRefraction = false;
        }
    }

    // Blend translucent fragments from far to near without writing depth.
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glDepthMask(GL_FALSE);

    const glm::mat4 projection = camera.getProjectionMatrix(aspectRatio);
    const float refractionStrength = sanitizeNonNegative(runtime_settings.refraction_strength, 0.04f);
    const float refractionIOR = sanitizeAtLeast(runtime_settings.refraction_ior, 1.0f, 1.52f);

    for (const auto& draw : translucentDraws) {
        const auto& subMesh = *draw.subMesh;
        const auto* pbr = dynamic_cast<const PbrMaterial*>(subMesh.material.get());
        const bool drawWithRefraction = useRefraction && pbr && pbr->getOpacity() < 1.0f;

        const bool cullWasEnabled = setMaterialCullState(subMesh.material);
        if (drawWithRefraction) {
            glDisable(GL_BLEND);
            refractionShader->use();

            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, pbr->albedoMap ? pbr->albedoMap->getNativeHandle() : 0u);
            refractionShader->set("material.albedoMap", 0);
            refractionShader->set("albedoMapIsLinear", pbr->isAlbedoMapLinear());

            glActiveTexture(GL_TEXTURE1);
            glBindTexture(GL_TEXTURE_2D, pbr->metallicMap ? pbr->metallicMap->getNativeHandle() : 0u);
            refractionShader->set("material.metallicMap", 1);

            glActiveTexture(GL_TEXTURE2);
            glBindTexture(GL_TEXTURE_2D, pbr->roughnessMap ? pbr->roughnessMap->getNativeHandle() : 0u);
            refractionShader->set("material.roughnessMap", 2);

            glActiveTexture(GL_TEXTURE4);
            glBindTexture(GL_TEXTURE_2D, pbr->normalMap ? pbr->normalMap->getNativeHandle() : 0u);
            refractionShader->set("material.normalMap", 4);
            refractionShader->set("materialOpacity", pbr->getOpacity());

            glActiveTexture(GL_TEXTURE5);
            glBindTexture(GL_TEXTURE_2D, refractionColorTexture);
            refractionShader->set("refractionColorTex", 5);

            glActiveTexture(GL_TEXTURE6);
            glBindTexture(GL_TEXTURE_2D, refractionDepthTexture);
            refractionShader->set("refractionDepthTex", 6);

            glActiveTexture(GL_TEXTURE9);
            glBindTexture(GL_TEXTURE_CUBE_MAP, scene.getPrefilterMap());
            refractionShader->set("prefilterMap", 9);

            refractionShader->set("skyIblIntensity", sanitizeNonNegative(runtime_settings.sky_ibl_intensity, 1.0f));
            refractionShader->set("refractionScreenSize",
                                  glm::vec2(static_cast<float>(refractionViewport[2]), static_cast<float>(refractionViewport[3])));
            refractionShader->set("refractionStrength", refractionStrength);
            refractionShader->set("refractionIOR", refractionIOR);
            refractionShader->set("isInstanced", false);
            refractionShader->set("model", draw.worldMatrix);
            refractionShader->set("view", view);
            refractionShader->set("projection", projection);
            refractionShader->set("cameraPos", camera.position);

            glBindVertexArray(subMesh.mesh->vao);
            glDrawElements(GL_TRIANGLES, subMesh.mesh->indexCount, GL_UNSIGNED_INT, nullptr);

            glEnable(GL_BLEND);
            glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        } else {
            auto shader = subMesh.material->getShader();
            subMesh.material->bind();

            shader->set("alphaPass", 2);
            uploadCameraAndFrameUniforms(shader, camera, aspectRatio, false, captureRadiance, &draw.worldMatrix);

            glBindVertexArray(subMesh.mesh->vao);
            glDrawElements(GL_TRIANGLES, subMesh.mesh->indexCount, GL_UNSIGNED_INT, nullptr);

            // Preserve the default behavior of subsequent direct renderSingle calls.
            shader->set("alphaPass", 0);
        }

        restoreCullState(cullWasEnabled);
    }

    glBindVertexArray(0);
    glDepthMask(GL_TRUE);
}

} // namespace knot
