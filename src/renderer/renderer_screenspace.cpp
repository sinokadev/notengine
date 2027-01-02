#include <knot/renderer.h>
#include <glad/gl.h>
#include <glm/gtc/matrix_inverse.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <string>
#include <vector>

#include <knot/logger.h>
#include <knot/manager.h>
#include <knot/state.h>

#include "renderer_internal.h"

namespace knot {
using renderer_detail::restoreCullState;
using renderer_detail::sanitizeAtLeast;
using renderer_detail::setMaterialCullState;

void Renderer::ensureQuad() {
    if (quadVAO != 0) {
        return;
    }

    float quadVertices[] = {
        -1.0f, 1.0f, 0.0f, 0.0f, 1.0f, -1.0f, -1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f, 1.0f, 1.0f, -1.0f, 0.0f, 1.0f, 0.0f,
    };

    glGenVertexArrays(1, &quadVAO);
    glGenBuffers(1, &quadVBO);

    glBindVertexArray(quadVAO);
    glBindBuffer(GL_ARRAY_BUFFER, quadVBO);
    glBufferData(GL_ARRAY_BUFFER, sizeof(quadVertices), &quadVertices, GL_STATIC_DRAW);

    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 5 * sizeof(float), (void*)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 5 * sizeof(float), (void*)(3 * sizeof(float)));

    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}

void Renderer::renderQuad() {
    ensureQuad();

    glBindVertexArray(quadVAO);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glBindVertexArray(0);
}

bool Renderer::generateBRDFLUT() {
    // Allocate and configure the BRDF lookup texture.
    glGenTextures(1, &brdfLUTTexture);
    glBindTexture(GL_TEXTURE_2D, brdfLUTTexture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RG16F, 512, 512, 0, GL_RG, GL_FLOAT, nullptr);

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

    // Attach the lookup texture to a temporary framebuffer.
    GLuint captureFBO;
    glGenFramebuffers(1, &captureFBO);
    glBindFramebuffer(GL_FRAMEBUFFER, captureFBO);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, brdfLUTTexture, 0);

    // Load the BRDF integration shader.
    auto brdfSource = std::make_shared<ShaderSource>(getEngineRoot() + "shaders/brdf.vert", getEngineRoot() + "shaders/brdf.frag");
    auto brdfShaderResult = ShaderManager::get().createInternalShader(brdfSource, "internal.brdf");

    if (!brdfShaderResult) {
        glDeleteFramebuffers(1, &captureFBO);
        return false;
    }

    auto brdfShader = *brdfShaderResult;

    // Save the viewport so it can be restored after the bake.
    GLint prevViewport[4];
    glGetIntegerv(GL_VIEWPORT, prevViewport);

    // Disable blending because the shader writes only the RG channels.
    const GLboolean wasBlendEnabled = glIsEnabled(GL_BLEND);
    glDisable(GL_BLEND);
    glViewport(0, 0, 512, 512);

    brdfShader->use();
    glClear(GL_COLOR_BUFFER_BIT);
    renderQuad();

    // Restore the borrowed GL state and release the temporary framebuffer.
    if (wasBlendEnabled) {
        glEnable(GL_BLEND);
    }

    glViewport(prevViewport[0], prevViewport[1], prevViewport[2], prevViewport[3]);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteFramebuffers(1, &captureFBO);

    return true;
}

void Renderer::resizeSSAOTargets(int width, int height) {
    const bool fullResolutionSSR = runtime_settings.ssr_full_resolution;

    if (width <= 0 || height <= 0 || (width == ssaoWidth && height == ssaoHeight && fullResolutionSSR == ssrFullResolutionTargets)) {
        return;
    }

    ssaoWidth = width;
    ssaoHeight = height;
    ssrFullResolutionTargets = fullResolutionSSR;

    // Resize the pre-pass attachments to match the active framebuffer.
    glBindTexture(GL_TEXTURE_2D, prePassTexture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, width, height, 0, GL_RGBA, GL_FLOAT, nullptr);

    glBindTexture(GL_TEXTURE_2D, prePassRoughnessTexture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R16F, width, height, 0, GL_RED, GL_FLOAT, nullptr);

    glBindTexture(GL_TEXTURE_2D, prePassDepth);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, width, height, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);

    // Keep a fully-lit fallback until the next SSAO pass completes.
    glBindTexture(GL_TEXTURE_2D, ssaoTexture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R16F, width, height, 0, GL_RED, GL_FLOAT, nullptr);

    glBindTexture(GL_TEXTURE_2D, ssaoBlurTexture);
    std::vector<float> fullyLit(static_cast<std::size_t>(width) * static_cast<std::size_t>(height), 1.0f);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R16F, width, height, 0, GL_RED, GL_FLOAT, fullyLit.data());

    // Ceil division keeps the half-resolution targets aligned with odd-sized
    // framebuffers and covers the final row/column during reconstruction.
    ssgiWidth = std::max(1, (width + 1) / 2);
    ssgiHeight = std::max(1, (height + 1) / 2);
    ssrWidth = fullResolutionSSR ? width : ssgiWidth;
    ssrHeight = fullResolutionSSR ? height : ssgiHeight;

    glBindTexture(GL_TEXTURE_2D, ssgiRadianceTexture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, ssgiWidth, ssgiHeight, 0, GL_RGBA, GL_FLOAT, nullptr);

    glBindTexture(GL_TEXTURE_2D, ssgiRadianceDepth);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, ssgiWidth, ssgiHeight, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);

    for (GLuint texture : {ssgiTexture, ssgiBlurTexture}) {
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, ssgiWidth, ssgiHeight, 0, GL_RGBA, GL_FLOAT, nullptr);
    }

    for (GLuint texture : {ssrTexture, ssrBlurTexture}) {
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, ssrWidth, ssrHeight, 0, GL_RGBA, GL_FLOAT, nullptr);
    }

    GLint previousDrawFramebuffer = 0;
    GLint previousReadFramebuffer = 0;

    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &previousDrawFramebuffer);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &previousReadFramebuffer);

    const auto isFramebufferComplete = [](GLuint framebuffer) {
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, framebuffer);
        return glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    };

    ssgiTargetsReady = isFramebufferComplete(ssgiRadianceFBO) && isFramebufferComplete(ssgiFBO) && isFramebufferComplete(ssgiBlurFBO);
    ssrTargetsReady = isFramebufferComplete(ssrFBO) && isFramebufferComplete(ssrBlurFBO);

    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(previousDrawFramebuffer));
    glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(previousReadFramebuffer));

    if (!ssgiTargetsReady) {
        log::renderer("SSGI").error("SSGI framebuffer targets are incomplete at " + std::to_string(width) + "x" + std::to_string(height) + ".");
    }

    if (!ssrTargetsReady) {
        log::renderer("SSR").error("SSR framebuffer targets are incomplete at " + std::to_string(width) + "x" + std::to_string(height) + ".");
    }
}

void Renderer::renderPrePass(Scene& scene, const std::unordered_map<const Model*, std::vector<VisibleInstance>>& instanceGroups, float aspectRatio) {
    if (!prePassShader || !prePassShader->isValid()) {
        return;
    }

    const auto& camera = scene.getCamera();
    const glm::mat4 view = camera.getViewMatrix();
    const glm::mat4 projection = camera.getProjectionMatrix(aspectRatio);

    glViewport(0, 0, ssaoWidth, ssaoHeight);
    glBindFramebuffer(GL_FRAMEBUFFER, prePassFBO);

    const GLfloat emptyColor[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    glClearBufferfv(GL_COLOR, 0, emptyColor);

    const GLfloat defaultRoughness[4] = {1.0f, 0.0f, 0.0f, 0.0f};
    glClearBufferfv(GL_COLOR, 1, defaultRoughness);

    glClear(GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glEnable(GL_CULL_FACE);
    glCullFace(GL_BACK);

    const unsigned int basePrePassProgram = prePassShader->getShaderProgram();
    const int modelLoc = prePassShader->getUniformLocation("model");
    const int isInstancedLoc = prePassShader->getUniformLocation("isInstanced");
    const int hasAlbedoMapLoc = prePassShader->getUniformLocation("hasAlbedoMap");
    const int materialOpacityLoc = prePassShader->getUniformLocation("materialOpacity");
    const int materialRoughnessLoc = prePassShader->getUniformLocation("materialRoughness");
    const int hasRoughnessMapLoc = prePassShader->getUniformLocation("hasRoughnessMap");

    prePassShader->use();
    prePassShader->set("view", view);
    prePassShader->set("projection", projection);
    prePassShader->set("alphaPass", 1);
    prePassShader->set("material.albedoMap", 0);
    prePassShader->set("material.roughnessMap", 1);

    unsigned int boundProgram = basePrePassProgram;
    int isInstancedState = -1;
    bool cullEnabled = true;

    // Draw each visible model with the same instancing threshold as the main pass.
    shadowInstanceData.clear();
    for (const auto& [modelKey, instances] : instanceGroups) {
        (void)modelKey;

        if (instances.empty() || !instances.front().object || !instances.front().object->model) {
            continue;
        }

        const auto& model = instances.front().object->model;
        const bool useInstancing = instances.size() >= getEngineConfig().renderer_instance_threshold;

        if (useInstancing) {
            shadowInstanceData.clear();
            shadowInstanceData.reserve(instances.size());

            for (const auto& instance : instances) {
                shadowInstanceData.push_back({instance.worldMatrix});
            }

            glBindBuffer(GL_ARRAY_BUFFER, instanceVBO);
            glBufferData(GL_ARRAY_BUFFER, shadowInstanceData.size() * sizeof(InstanceData), shadowInstanceData.data(), GL_STREAM_DRAW);
        }

        for (const auto& subMesh : model->subMeshes) {
            if (!subMesh.mesh || !subMesh.mesh->isReady() || !subMesh.material) {
                continue;
            }

            const auto& deformer = subMesh.material->getVertexDeformer();
            auto activePrePass =
                deformer ? renderer_detail::getOrCreateDeformedShader(prePassShader, deformer, "prepass", true, true, false) : prePassShader;
            const bool isDeformed = (activePrePass != prePassShader);
            const unsigned int activeProgram = activePrePass->getShaderProgram();

            const auto* pbrMaterial = dynamic_cast<const PbrMaterial*>(subMesh.material.get());
            const auto* textureMaterial = pbrMaterial ? nullptr : dynamic_cast<const TextureMaterial*>(subMesh.material.get());
            const auto pbrAlbedo = pbrMaterial ? pbrMaterial->albedoMap : nullptr;
            const auto simpleAlbedo = textureMaterial ? textureMaterial->getTexture() : nullptr;
            const bool hasAlbedoMap = (pbrAlbedo && pbrAlbedo->isValid()) || (simpleAlbedo && simpleAlbedo->isValid());
            const GLuint albedoHandle = pbrAlbedo && pbrAlbedo->isValid()
                                            ? pbrAlbedo->getNativeHandle()
                                            : (simpleAlbedo && simpleAlbedo->isValid() ? simpleAlbedo->getNativeHandle() : 0u);
            const float materialOpacity = pbrMaterial ? pbrMaterial->getOpacity() : 1.0f;
            const auto roughnessMap = pbrMaterial ? pbrMaterial->roughnessMap : nullptr;
            const GLuint roughnessHandle = roughnessMap && roughnessMap->isValid() ? roughnessMap->getNativeHandle() : 0u;
            const float materialRoughness = pbrMaterial ? pbrMaterial->baseRoughness : 1.0f;
            const bool hasRoughnessMap = pbrMaterial && pbrMaterial->hasRoughnessMap();

            if (isDeformed) {
                if (boundProgram != activeProgram) {
                    activePrePass->use();
                    boundProgram = activeProgram;
                    isInstancedState = -1;
                }
                activePrePass->set("view", view);
                activePrePass->set("projection", projection);
                activePrePass->set("alphaPass", 1);
                activePrePass->set("isInstanced", useInstancing);
                activePrePass->set("material.albedoMap", 0);
                activePrePass->set("hasAlbedoMap", hasAlbedoMap);
                activePrePass->set("materialOpacity", materialOpacity);
                activePrePass->set("material.roughnessMap", 1);
                activePrePass->set("materialRoughness", materialRoughness);
                activePrePass->set("hasRoughnessMap", hasRoughnessMap);
                if (deformer && deformer->bind) {
                    deformer->bind(*activePrePass);
                }
            } else {
                if (boundProgram != basePrePassProgram) {
                    prePassShader->use();
                    boundProgram = basePrePassProgram;
                    isInstancedState = -1;
                }
                const int wantInstanced = useInstancing ? 1 : 0;
                if (isInstancedState != wantInstanced) {
                    if (isInstancedLoc >= 0) {
                        glUniform1i(isInstancedLoc, wantInstanced);
                    }
                    isInstancedState = wantInstanced;
                }
                if (hasAlbedoMapLoc >= 0) {
                    glUniform1i(hasAlbedoMapLoc, hasAlbedoMap ? 1 : 0);
                }
                if (materialOpacityLoc >= 0) {
                    glUniform1f(materialOpacityLoc, materialOpacity);
                }
                if (materialRoughnessLoc >= 0) {
                    glUniform1f(materialRoughnessLoc, materialRoughness);
                }
                if (hasRoughnessMapLoc >= 0) {
                    glUniform1i(hasRoughnessMapLoc, hasRoughnessMap ? 1 : 0);
                }
            }

            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, albedoHandle);
            glActiveTexture(GL_TEXTURE1);
            glBindTexture(GL_TEXTURE_2D, roughnessHandle);

            renderer_detail::setCullFaceTracked(pbrMaterial && pbrMaterial->doubleSided, cullEnabled);

            if (useInstancing) {
                subMesh.mesh->setupInstanceAttributes(instanceVBO);

                glBindVertexArray(subMesh.mesh->vao);
                glDrawElementsInstanced(GL_TRIANGLES, subMesh.mesh->indexCount, GL_UNSIGNED_INT, nullptr, static_cast<GLsizei>(instances.size()));
            } else {
                glBindVertexArray(subMesh.mesh->vao);
                for (const auto& instance : instances) {
                    if (isDeformed) {
                        activePrePass->set("model", instance.worldMatrix);
                    } else if (modelLoc >= 0) {
                        glUniformMatrix4fv(modelLoc, 1, GL_FALSE, &instance.worldMatrix[0][0]);
                    }
                    glDrawElements(GL_TRIANGLES, subMesh.mesh->indexCount, GL_UNSIGNED_INT, nullptr);
                }
            }
        }
    }

    renderer_detail::restoreCullFaceTracked(cullEnabled, true);

    glBindVertexArray(0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, framebufferWidth, framebufferHeight);

    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glEnable(GL_BLEND);
}

void Renderer::renderSSAO(Scene& scene, float aspectRatio) {
    const bool runSSAO = runtime_settings.ssao && ssaoShader && ssaoShader->isValid() && ssaoBlurShader && ssaoBlurShader->isValid();

    if (!runSSAO || !prePassShader || !prePassShader->isValid()) {
        return;
    }

    const auto& camera = scene.getCamera();
    const glm::mat4 projection = camera.getProjectionMatrix(aspectRatio);

    glBindVertexArray(0);
    glBindFramebuffer(GL_FRAMEBUFFER, ssaoFBO);
    glViewport(0, 0, ssaoWidth, ssaoHeight);
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_BLEND);

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, prePassTexture);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, ssaoNoiseTexture);

    ssaoShader->use();
    ssaoShader->set("projection", projection);
    ssaoShader->set("inverseProjection", glm::inverse(projection));
    ssaoShader->set("orthographicProjection", std::abs(projection[3][3]) > 0.5f);
    ssaoShader->set("screenSize", glm::vec2(static_cast<float>(ssaoWidth), static_cast<float>(ssaoHeight)));

    renderQuad();

    // Blur the raw estimate while preserving depth and normal edges.
    glBindFramebuffer(GL_FRAMEBUFFER, ssaoBlurFBO);
    glClear(GL_COLOR_BUFFER_BIT);

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, ssaoTexture);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, prePassTexture);

    ssaoBlurShader->use();
    ssaoBlurShader->set("screenSize", glm::vec2(static_cast<float>(ssaoWidth), static_cast<float>(ssaoHeight)));

    renderQuad();

    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, framebufferWidth, framebufferHeight);

    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glEnable(GL_BLEND);
}

void Renderer::renderSSGI(Scene& scene, const std::unordered_map<const Model*, std::vector<VisibleInstance>>& instanceGroups, float aspectRatio) {
    if (!runtime_settings.ssgi || !ssgiTargetsReady || !prePassShader || !prePassShader->isValid() || !ssgiShader || !ssgiShader->isValid() ||
        !ssgiBlurShader || !ssgiBlurShader->isValid())
        return;

    const auto& camera = scene.getCamera();
    const glm::mat4 view = camera.getViewMatrix();
    const glm::mat4 projection = camera.getProjectionMatrix(aspectRatio);

    glViewport(0, 0, ssgiWidth, ssgiHeight);
    glBindFramebuffer(GL_FRAMEBUFFER, ssgiRadianceFBO);

    const GLfloat emptyColor[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    glClearBufferfv(GL_COLOR, 0, emptyColor);
    glClear(GL_DEPTH_BUFFER_BIT);

    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);

    renderObjects(scene, instanceGroups, camera, aspectRatio, false, false, false, true);

    glViewport(0, 0, ssgiWidth, ssgiHeight);
    glBindFramebuffer(GL_FRAMEBUFFER, ssgiFBO);
    glClear(GL_COLOR_BUFFER_BIT);

    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, prePassTexture);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, ssgiRadianceTexture);

    ssgiShader->use();
    ssgiShader->set("gNormalDepth", 0);
    ssgiShader->set("radianceMap", 1);
    ssgiShader->set("projection", projection);
    ssgiShader->set("inverseProjection", glm::inverse(projection));
    ssgiShader->set("orthographicProjection", std::abs(projection[3][3]) > 0.5f);
    ssgiShader->set("radius", sanitizeAtLeast(runtime_settings.ssgi_radius, 0.01f, 4.0f));

    renderQuad();

    glBindFramebuffer(GL_FRAMEBUFFER, ssgiBlurFBO);
    glClear(GL_COLOR_BUFFER_BIT);

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, ssgiTexture);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, prePassTexture);

    ssgiBlurShader->use();
    ssgiBlurShader->set("ssgiInput", 0);
    ssgiBlurShader->set("gNormalDepth", 1);
    ssgiBlurShader->set("inverseProjection", glm::inverse(projection));
    ssgiBlurShader->set("orthographicProjection", std::abs(projection[3][3]) > 0.5f);
    ssgiBlurShader->set("screenSize", glm::vec2(static_cast<float>(ssgiWidth), static_cast<float>(ssgiHeight)));

    renderQuad();

    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, framebufferWidth, framebufferHeight);

    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glEnable(GL_BLEND);
}

void Renderer::renderSSR(Scene& scene, float aspectRatio, bool ssgiRadianceAvailable) {
    if (!runtime_settings.ssr || !ssrTargetsReady || !ssrShader || !ssrShader->isValid() || !ssrBlurShader || !ssrBlurShader->isValid()) {
        return;
    }

    const auto& camera = scene.getCamera();
    const glm::mat4 projection = camera.getProjectionMatrix(aspectRatio);
    const bool useSceneHistory = sceneColorHistoryValid;
    const bool radianceAvailable = useSceneHistory || ssgiRadianceAvailable;
    const GLuint radianceTexture = useSceneHistory ? sceneColorTexture : ssgiRadianceTexture;

    glViewport(0, 0, ssrWidth, ssrHeight);
    glBindFramebuffer(GL_FRAMEBUFFER, ssrFBO);
    glClear(GL_COLOR_BUFFER_BIT);

    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, prePassTexture);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, radianceTexture);

    ssrShader->use();
    ssrShader->set("gNormalDepth", 0);
    ssrShader->set("radianceMap", 1);
    ssrShader->set("projection", projection);
    ssrShader->set("inverseProjection", glm::inverse(projection));
    ssrShader->set("nearPlane", camera.nearPlane);
    ssrShader->set("orthographicProjection", std::abs(projection[3][3]) > 0.5f);
    ssrShader->set("maxDistance", sanitizeAtLeast(runtime_settings.ssr_max_distance, 0.01f, 30.0f));
    ssrShader->set("radianceAvailable", radianceAvailable);

    renderQuad();

    glBindFramebuffer(GL_FRAMEBUFFER, ssrBlurFBO);
    glClear(GL_COLOR_BUFFER_BIT);

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, ssrTexture);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, prePassTexture);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, prePassRoughnessTexture);

    ssrBlurShader->use();
    ssrBlurShader->set("ssrInput", 0);
    ssrBlurShader->set("gNormalDepth", 1);
    ssrBlurShader->set("gRoughness", 2);

    renderQuad();

    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, framebufferWidth, framebufferHeight);

    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glEnable(GL_BLEND);
}

} // namespace knot
