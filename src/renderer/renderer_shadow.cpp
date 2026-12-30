#include <knot/renderer.h>
#include <glad/gl.h>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

#include <knot/state.h>

#include "renderer_internal.h"

namespace knot {
using renderer_detail::isMaterialDoubleSided;
using renderer_detail::restoreCullFaceTracked;
using renderer_detail::sanitizeAtLeast;
using renderer_detail::setCullFaceTracked;

namespace {

struct ActiveShadowUniforms {
    glm::mat4 lightSpaceMatrix{1.0f};
    glm::vec3 lightPos{0.0f};
    float farPlane = 1.0f;
    bool hasPointParams = false;
};

ActiveShadowUniforms g_activeShadowUniforms{};

std::array<glm::vec4, 6> extractClipPlanes(const glm::mat4& clipFromWorld) {
    const glm::vec4 row0(clipFromWorld[0][0], clipFromWorld[1][0], clipFromWorld[2][0], clipFromWorld[3][0]);
    const glm::vec4 row1(clipFromWorld[0][1], clipFromWorld[1][1], clipFromWorld[2][1], clipFromWorld[3][1]);
    const glm::vec4 row2(clipFromWorld[0][2], clipFromWorld[1][2], clipFromWorld[2][2], clipFromWorld[3][2]);
    const glm::vec4 row3(clipFromWorld[0][3], clipFromWorld[1][3], clipFromWorld[2][3], clipFromWorld[3][3]);

    std::array<glm::vec4, 6> planes = {row3 + row0, row3 - row0, row3 + row1, row3 - row1, row3 + row2, row3 - row2};
    for (glm::vec4& plane : planes) {
        const float normalLength = glm::length(glm::vec3(plane));
        if (normalLength > 0.0f) {
            plane /= normalLength;
        }
    }
    return planes;
}

bool sphereIntersectsCascadeCasterVolume(const std::array<glm::vec4, 6>& planes, const glm::vec3& center, float radius) {
    // Test Left (0), Right (1), Bottom (2), Top (3), and Far (5).
    // Skip Near (4): casters between the sun and the cascade slice sit in front of zNear
    // and are kept by GL_DEPTH_CLAMP so overhead roofs/buildings still cast shadows into near cascades.
    static constexpr std::array<std::size_t, 5> kCasterPlanes = {0, 1, 2, 3, 5};
    for (std::size_t idx : kCasterPlanes) {
        const glm::vec4& plane = planes[idx];
        if (glm::dot(glm::vec3(plane), center) + plane.w < -radius) {
            return false;
        }
    }
    return true;
}

float conservativeWorldRadius(const glm::mat4& worldMatrix, float localRadius) {
    const glm::mat3 linear(worldMatrix);
    const glm::mat3 gram = glm::transpose(linear) * linear;
    float maxRowSum = 0.0f;
    for (int row = 0; row < 3; ++row) {
        float rowSum = 0.0f;
        for (int col = 0; col < 3; ++col) {
            rowSum += std::abs(gram[col][row]);
        }
        maxRowSum = std::max(maxRowSum, rowSum);
    }
    return localRadius * std::sqrt(maxRowSum);
}

std::uint64_t mixCasterKey(std::uint64_t value) {
    value ^= value >> 30;
    value *= 0xbf58476d1ce4e5b9ULL;
    value ^= value >> 27;
    value *= 0x94d049bb133111ebULL;
    return value ^ (value >> 31);
}

} // namespace

void Renderer::computeShadowCasterSignature(const std::unordered_map<const Model*, std::vector<VisibleInstance>>& instanceGroups,
                                            std::uint64_t& outSignatureA, std::uint64_t& outSignatureB, bool& outHasDynamicDeformer) const {
    std::uint64_t casterSignatureA = 0;
    std::uint64_t casterSignatureB = 0;
    std::uint64_t casterCount = 0;
    bool hasDynamicDeformer = false;

    for (const auto& [model, instances] : instanceGroups) {
        if (!model || instances.empty()) {
            continue;
        }
        if (!hasDynamicDeformer) {
            for (const auto& subMesh : model->subMeshes) {
                if (subMesh.material) {
                    const auto& deformer = subMesh.material->getVertexDeformer();
                    if (deformer && deformer->dynamic) {
                        hasDynamicDeformer = true;
                        break;
                    }
                }
            }
        }
        const std::uint64_t modelPtr = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(model));
        for (const VisibleInstance& instance : instances) {
            std::uint64_t key = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(instance.object));
            key ^= modelPtr + 0x9e3779b97f4a7c15ULL + (key << 6) + (key >> 2);
            key ^= (instance.object ? instance.object->getWorldVersion() : 0) * 0xd6e8feb86659fd93ULL;
            key = mixCasterKey(key);
            casterSignatureA ^= key;
            casterSignatureB += key;
            ++casterCount;
        }
    }
    casterSignatureA ^= casterCount * 0xa0761d6478bd642fULL;
    casterSignatureB ^= casterCount;

    outSignatureA = casterSignatureA;
    outSignatureB = casterSignatureB;
    outHasDynamicDeformer = hasDynamicDeformer;
}

void Renderer::renderDirShadow(Scene& scene, const std::unordered_map<const Model*, std::vector<VisibleInstance>>& instanceGroups,
                               std::uint64_t casterSignatureA, std::uint64_t casterSignatureB, bool hasDynamicDeformer) {
    if (!dirShadowShader || !dirShadowShader->isValid() || dirShadowRes == 0 || dirShadowCascadeCount == 0)
        return;

    renderer_detail::ScopedDebugGroup debugGroup("Directional Shadow");

    const auto& dirLights = scene.getLightManager().getDirLights();
    glm::vec3 lightDir(0.0f, -1.0f, 0.0f);

    if (const DirLight* activeDirLight = renderer_detail::selectActiveDirLight(dirLights)) {
        lightDir = activeDirLight->getDirection();
    }

    // Normalize the direction and choose a non-parallel up vector.
    if (glm::length(lightDir) < 0.0001f) { // is 0 vector?
        lightDir = glm::vec3(0.0f, -1.0f, 0.0f);
    } else {
        lightDir = glm::normalize(lightDir);
    }

    const int modelLoc = dirShadowShader->getUniformLocation("model");
    const int isInstancedLoc = dirShadowShader->getUniformLocation("isInstanced");
    const int lightSpaceMatrixLoc = dirShadowShader->getUniformLocation("lightSpaceMatrix");
    const unsigned int baseProgram = dirShadowShader->getShaderProgram();

    if (!runtime_settings.csm) {
        glm::vec3 lightUpHint(0.0f, 1.0f, 0.0f);

        if (std::abs(glm::dot(lightDir, lightUpHint)) > 0.99f) {
            lightUpHint = glm::vec3(1.0f, 0.0f, 0.0f);
        }

        const glm::vec3 lightRight = glm::normalize(glm::cross(lightDir, lightUpHint));
        const glm::vec3 lightUp = glm::normalize(glm::cross(lightRight, lightDir));

        const float frustumWidth = sanitizeAtLeast(runtime_settings.dir_shadow_frustum_width, 0.1f, 30.0f);
        const float halfFrustumWidth = frustumWidth * 0.5f;
        const float texelWorldSize = frustumWidth / static_cast<float>(dirShadowRes);

        const glm::vec3 cameraTarget = scene.getCamera().position;
        const float centerX = std::floor(glm::dot(cameraTarget, lightRight) / texelWorldSize + 0.5f) * texelWorldSize;
        const float centerY = std::floor(glm::dot(cameraTarget, lightUp) / texelWorldSize + 0.5f) * texelWorldSize;

        float minZ = std::numeric_limits<float>::max();
        float maxZ = std::numeric_limits<float>::lowest();
        bool hasCasters = false;

        for (const auto& [model, instances] : instanceGroups) {
            if (!model)
                continue;

            for (const VisibleInstance& instance : instances) {
                if (!instance.object)
                    continue;

                const glm::vec3 center = glm::vec3(instance.worldMatrix * glm::vec4(model->boundsCenter, 1.0f));
                const float radius = conservativeWorldRadius(instance.worldMatrix, model->boundsRadius);
                const float centerZ = glm::dot(center, lightDir);

                minZ = std::min(minZ, centerZ - radius);
                maxZ = std::max(maxZ, centerZ + radius);
                hasCasters = true;
            }
        }

        if (!hasCasters) {
            const float targetZ = glm::dot(cameraTarget, lightDir);
            minZ = targetZ - 50.0f;
            maxZ = targetZ + 50.0f;
        }

        const float depthRange = std::max(maxZ - minZ, 0.001f);
        constexpr float depthPadding = 50.0f;

        const glm::vec3 eye = lightRight * centerX + lightUp * centerY + lightDir * (minZ - depthPadding);
        const glm::mat4 lightView = glm::lookAt(eye, eye + lightDir, lightUp);

        legacyDirShadowNearPlane = 0.1f;
        legacyDirShadowFarPlane = depthRange + 2.0f * depthPadding;
        legacyDirShadowFrustumWidth = frustumWidth;

        const glm::mat4 lightProjection =
            glm::ortho(-halfFrustumWidth, halfFrustumWidth, -halfFrustumWidth, halfFrustumWidth, legacyDirShadowNearPlane, legacyDirShadowFarPlane);

        dirLightSpaceMatrices[0] = lightProjection * lightView;

        DirShadowCascadeCacheEntry& cache = dirShadowCache[0];
        const bool isClean = !hasDynamicDeformer && cache.valid && cache.scene == &scene && !cache.csmEnabled && cache.resolution == dirShadowRes &&
                             cache.cascadeCount == 1 && cache.lightSpaceMatrix == dirLightSpaceMatrices[0] &&
                             cache.casterSignatureA == casterSignatureA && cache.casterSignatureB == casterSignatureB;
        if (isClean) {
            return;
        }

        glViewport(0, 0, static_cast<GLsizei>(dirShadowRes), static_cast<GLsizei>(dirShadowRes));
        glBindFramebuffer(GL_FRAMEBUFFER, depthMapFBO);
        glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, depthMap, 0, 0);
        glClear(GL_DEPTH_BUFFER_BIT);
        glEnable(GL_DEPTH_CLAMP);

        dirShadowShader->use();
        if (lightSpaceMatrixLoc >= 0) {
            glUniformMatrix4fv(lightSpaceMatrixLoc, 1, GL_FALSE, &dirLightSpaceMatrices[0][0][0]);
        }
        g_activeShadowUniforms = {dirLightSpaceMatrices[0], glm::vec3(0.0f), 1.0f, false};

        glEnable(GL_POLYGON_OFFSET_FILL);
        glPolygonOffset(1.1f, 1.0f);

        bool cullEnabled = true;
        unsigned int boundProgram = baseProgram;
        int isInstancedState = -1;
        for (const auto& [model, instances] : instanceGroups) {
            if (!model || instances.empty()) {
                continue;
            }
            renderShadowModelInstances(model, instances, dirShadowShader, cullEnabled, boundProgram, isInstancedState, modelLoc, isInstancedLoc);
        }
        restoreCullFaceTracked(cullEnabled, true);

        glDisable(GL_POLYGON_OFFSET_FILL);
        glDisable(GL_DEPTH_CLAMP);

        glBindVertexArray(0);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glViewport(0, 0, framebufferWidth, framebufferHeight);

        cache.scene = &scene;
        cache.lightSpaceMatrix = dirLightSpaceMatrices[0];
        cache.resolution = dirShadowRes;
        cache.cascadeCount = 1;
        cache.csmEnabled = false;
        cache.casterSignatureA = casterSignatureA;
        cache.casterSignatureB = casterSignatureB;
        cache.valid = true;
        return;
    }

    const Camera& camera = scene.getCamera();
    const float nearPlane = std::max(camera.nearPlane, 0.0001f);
    const float farPlane = std::max(camera.farPlane, nearPlane + 0.0001f);
    const float shadowFarPlane =
        std::min(farPlane, std::max(nearPlane + 1.0f, sanitizeAtLeast(runtime_settings.dir_shadow_max_distance, 1.0f, 120.0f)));
    const float splitLambda = std::clamp(runtime_settings.dir_shadow_cascade_split_lambda, 0.0f, 1.0f);
    const unsigned int cascadeCount = std::min(runtime_settings.csm ? dirShadowCascadeCount : 1u, EngineConfig::renderer_max_dir_shadow_cascades);

    dirShadowCascadeSplits.fill(shadowFarPlane);
    dirShadowCascadeSplits[cascadeCount - 1] = shadowFarPlane;

    for (unsigned int i = 1; i < cascadeCount; ++i) {
        const float fraction = static_cast<float>(i) / static_cast<float>(cascadeCount);
        const float uniformSplit = nearPlane + (shadowFarPlane - nearPlane) * fraction;
        const float logarithmicSplit = nearPlane * std::pow(shadowFarPlane / nearPlane, fraction);
        dirShadowCascadeSplits[i - 1] = std::clamp(splitLambda * logarithmicSplit + (1.0f - splitLambda) * uniformSplit, nearPlane, shadowFarPlane);
    }

    const float aspectRatio =
        framebufferWidth > 0 && framebufferHeight > 0 ? static_cast<float>(framebufferWidth) / static_cast<float>(framebufferHeight) : 1.0f;
    const glm::mat4 inverseCamera = glm::inverse(camera.getProjectionMatrix(aspectRatio) * camera.getViewMatrix());

    const std::array<glm::vec4, 8> ndcCorners = {{
        {-1.0f, -1.0f, -1.0f, 1.0f},
        {1.0f, -1.0f, -1.0f, 1.0f},
        {1.0f, 1.0f, -1.0f, 1.0f},
        {-1.0f, 1.0f, -1.0f, 1.0f},
        {-1.0f, -1.0f, 1.0f, 1.0f},
        {1.0f, -1.0f, 1.0f, 1.0f},
        {1.0f, 1.0f, 1.0f, 1.0f},
        {-1.0f, 1.0f, 1.0f, 1.0f},
    }};

    std::array<glm::vec3, 8> fullCorners;

    for (unsigned int i = 0; i < fullCorners.size(); ++i) {
        glm::vec4 world = inverseCamera * ndcCorners[i];
        fullCorners[i] = glm::vec3(world) / world.w;
    }

    glm::vec3 lightUpHint(0.0f, 1.0f, 0.0f);

    if (std::abs(glm::dot(lightDir, lightUpHint)) > 0.99f) {
        lightUpHint = glm::vec3(1.0f, 0.0f, 0.0f);
    }

    const glm::vec3 lightRight = glm::normalize(glm::cross(lightDir, lightUpHint));
    const glm::vec3 lightUp = glm::normalize(glm::cross(lightRight, lightDir));

    // Casters sitting between the light and the camera slice still need to land in the map.
    // The eye is pulled back by the shadow far distance; the ortho range itself stays on the slice
    // so depth precision is not spent on that empty gap. GL_DEPTH_CLAMP keeps the nearer casters.
    const float casterReach = std::max(shadowFarPlane, 1.0f);

    bool passBound = false;
    bool cullEnabled = true;
    unsigned int boundProgram = 0;
    int isInstancedState = -1;
    bool boundsPrepared = false;

    float previousSplit = nearPlane;

    for (unsigned int cascade = 0; cascade < cascadeCount; ++cascade) {
        const float farSplit = dirShadowCascadeSplits[cascade];
        const float nearRatio = (previousSplit - nearPlane) / (farPlane - nearPlane);
        const float farRatio = (farSplit - nearPlane) / (farPlane - nearPlane);

        std::array<glm::vec3, 8> cascadeCorners;

        for (unsigned int corner = 0; corner < 4; ++corner) {
            const glm::vec3 nearCorner = glm::mix(fullCorners[corner], fullCorners[corner + 4], nearRatio);
            cascadeCorners[corner] = nearCorner;
            cascadeCorners[corner + 4] = glm::mix(fullCorners[corner], fullCorners[corner + 4], farRatio);
        }

        glm::vec3 center(0.0f);

        for (const glm::vec3& corner : cascadeCorners) {
            center += corner;
        }

        center /= static_cast<float>(cascadeCorners.size());

        float minX = std::numeric_limits<float>::max();
        float maxX = std::numeric_limits<float>::lowest();
        float minY = std::numeric_limits<float>::max();
        float maxY = std::numeric_limits<float>::lowest();
        float minZ = std::numeric_limits<float>::max();
        float maxZ = std::numeric_limits<float>::lowest();

        for (const glm::vec3& corner : cascadeCorners) {
            const glm::vec3 relative = corner - center;

            minX = std::min(minX, glm::dot(relative, lightRight));
            maxX = std::max(maxX, glm::dot(relative, lightRight));
            minY = std::min(minY, glm::dot(relative, lightUp));
            maxY = std::max(maxY, glm::dot(relative, lightUp));

            const float lightZ = -glm::dot(relative, lightDir);
            minZ = std::min(minZ, lightZ);
            maxZ = std::max(maxZ, lightZ);
        }

        const float zRange = std::max(maxZ - minZ, 0.001f);
        const float receiverPad = std::min(std::max(zRange * 0.1f, 0.5f), casterReach * 0.5f);

        float extent = std::max(maxX - minX, maxY - minY);
        extent = std::max(extent, 0.001f);

        const float shadowMapSize = static_cast<float>(dirShadowRes);
        extent += extent / shadowMapSize * 2.0f;

        const float texelWorld = extent / shadowMapSize;
        const float centerDotRight = glm::dot(center, lightRight);
        const float centerDotUp = glm::dot(center, lightUp);
        const float worldCenterX = centerDotRight + (minX + maxX) * 0.5f;
        const float worldCenterY = centerDotUp + (minY + maxY) * 0.5f;
        const float snappedWorldX = std::floor(worldCenterX / texelWorld + 0.5f) * texelWorld;
        const float snappedWorldY = std::floor(worldCenterY / texelWorld + 0.5f) * texelWorld;
        const float centerX = snappedWorldX - centerDotRight;
        const float centerY = snappedWorldY - centerDotUp;
        const float halfExtent = extent * 0.5f;

        // glm::ortho takes positive distances. Light-view z is negative in front of the eye,
        // so the old path (passing that z through as near/far) projected every receiver outside [0, 1].
        const float pullback = maxZ + casterReach;
        const glm::vec3 eye = center - lightDir * pullback;
        const glm::mat4 lightView = glm::lookAt(eye, eye + lightDir, lightUp);

        const float zNear = std::max(casterReach - receiverPad, 0.05f);
        const float zFar = std::max(pullback - minZ + receiverPad, zNear + 0.1f);
        const glm::mat4 lightProjection =
            glm::ortho(centerX - halfExtent, centerX + halfExtent, centerY - halfExtent, centerY + halfExtent, zNear, zFar);

        dirLightSpaceMatrices[cascade] = lightProjection * lightView;
        dirShadowCascadeNear[cascade] = zNear;
        dirShadowCascadeFar[cascade] = zFar;
        dirShadowCascadeWidth[cascade] = extent;

        DirShadowCascadeCacheEntry& cache = dirShadowCache[cascade];
        const bool isClean = !hasDynamicDeformer && cache.valid && cache.scene == &scene && cache.csmEnabled && cache.resolution == dirShadowRes &&
                             cache.cascadeCount == cascadeCount && cache.lightSpaceMatrix == dirLightSpaceMatrices[cascade] &&
                             cache.casterSignatureA == casterSignatureA && cache.casterSignatureB == casterSignatureB;
        if (isClean) {
            previousSplit = farSplit;
            continue;
        }

        if (!boundsPrepared) {
            std::size_t casterCount = 0;
            for (const auto& [model, instances] : instanceGroups) {
                if (model && model->boundsRadius > 0.0f) {
                    casterCount += instances.size();
                }
            }
            cascadeShadowBounds.clear();
            cascadeShadowBounds.reserve(casterCount);
            for (const auto& [model, instances] : instanceGroups) {
                if (!model || model->boundsRadius <= 0.0f) {
                    continue;
                }
                for (const VisibleInstance& instance : instances) {
                    cascadeShadowBounds.push_back({model, instance, glm::vec3(instance.worldMatrix * glm::vec4(model->boundsCenter, 1.0f)),
                                                   conservativeWorldRadius(instance.worldMatrix, model->boundsRadius)});
                }
            }
            boundsPrepared = true;
        }

        if (!passBound) {
            glViewport(0, 0, static_cast<GLsizei>(dirShadowRes), static_cast<GLsizei>(dirShadowRes));
            glBindFramebuffer(GL_FRAMEBUFFER, depthMapFBO);
            glEnable(GL_DEPTH_CLAMP);
            dirShadowShader->use();
            boundProgram = baseProgram;
            glEnable(GL_POLYGON_OFFSET_FILL);
            glPolygonOffset(1.1f, 1.0f);
            passBound = true;
        } else if (boundProgram != baseProgram) {
            dirShadowShader->use();
            boundProgram = baseProgram;
            isInstancedState = -1;
        }

        glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, depthMap, 0, static_cast<GLint>(cascade));
        glClear(GL_DEPTH_BUFFER_BIT);

        if (lightSpaceMatrixLoc >= 0) {
            glUniformMatrix4fv(lightSpaceMatrixLoc, 1, GL_FALSE, &dirLightSpaceMatrices[cascade][0][0]);
        }
        g_activeShadowUniforms = {dirLightSpaceMatrices[cascade], glm::vec3(0.0f), 1.0f, false};

        // Cull per cascade using precomputed world spheres, flushing contiguous model runs
        // directly without per-instance unordered_map hashing.
        const auto cascadePlanes = extractClipPlanes(dirLightSpaceMatrices[cascade]);
        const Model* runModel = nullptr;
        scratchCascadeInstances.clear();

        for (const ShadowBoundsInstance& candidate : cascadeShadowBounds) {
            if (!sphereIntersectsCascadeCasterVolume(cascadePlanes, candidate.center, candidate.radius)) {
                continue;
            }
            if (candidate.model != runModel) {
                if (runModel && !scratchCascadeInstances.empty()) {
                    renderShadowModelInstances(runModel, scratchCascadeInstances, dirShadowShader, cullEnabled, boundProgram, isInstancedState,
                                               modelLoc, isInstancedLoc);
                    scratchCascadeInstances.clear();
                }
                runModel = candidate.model;
            }
            scratchCascadeInstances.push_back(candidate.instance);
        }
        if (runModel && !scratchCascadeInstances.empty()) {
            renderShadowModelInstances(runModel, scratchCascadeInstances, dirShadowShader, cullEnabled, boundProgram, isInstancedState, modelLoc,
                                       isInstancedLoc);
        }

        cache.scene = &scene;
        cache.lightSpaceMatrix = dirLightSpaceMatrices[cascade];
        cache.resolution = dirShadowRes;
        cache.cascadeCount = cascadeCount;
        cache.csmEnabled = true;
        cache.casterSignatureA = casterSignatureA;
        cache.casterSignatureB = casterSignatureB;
        cache.valid = true;

        previousSplit = farSplit;
    }

    for (unsigned int cascade = cascadeCount; cascade < EngineConfig::renderer_max_dir_shadow_cascades; ++cascade) {
        dirLightSpaceMatrices[cascade] = dirLightSpaceMatrices[cascadeCount - 1];
        dirShadowCascadeNear[cascade] = dirShadowCascadeNear[cascadeCount - 1];
        dirShadowCascadeFar[cascade] = dirShadowCascadeFar[cascadeCount - 1];
        dirShadowCascadeWidth[cascade] = dirShadowCascadeWidth[cascadeCount - 1];
    }

    if (passBound) {
        restoreCullFaceTracked(cullEnabled, true);
        glDisable(GL_POLYGON_OFFSET_FILL);
        glDisable(GL_DEPTH_CLAMP);

        glBindVertexArray(0);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glViewport(0, 0, framebufferWidth, framebufferHeight);
    }
}

void Renderer::renderShadowModelInstances(const Model* model, const std::vector<VisibleInstance>& instances, const std::shared_ptr<Shader>& shader,
                                          bool& cullEnabled, unsigned int& boundProgram, int& isInstancedState, int modelLoc, int isInstancedLoc) {
    if (instances.empty() || !model || model->subMeshes.empty()) {
        return;
    }

    const unsigned int baseProgram = shader->getShaderProgram();
    const bool useInstancing = instances.size() >= getEngineConfig().renderer_instance_threshold;

    if (useInstancing) {
        // Reuse scratch buffer to upload model transforms for the instanced shadow draw.
        shadowInstanceData.clear();
        shadowInstanceData.reserve(instances.size());

        for (const auto& inst : instances) {
            shadowInstanceData.push_back({inst.worldMatrix});
        }

        glBindBuffer(GL_ARRAY_BUFFER, instanceVBO);
        glBufferData(GL_ARRAY_BUFFER, shadowInstanceData.size() * sizeof(InstanceData), shadowInstanceData.data(), GL_STREAM_DRAW);

        // Draw all submeshes with the shared instance transform buffer.
        for (const auto& subMesh : model->subMeshes) {
            if (!subMesh.mesh || !subMesh.mesh->isReady()) {
                continue;
            }

            const auto deformer = subMesh.material ? subMesh.material->getVertexDeformer() : nullptr;
            auto activeShader = deformer ? renderer_detail::getOrCreateDeformedShader(shader, deformer, "shadow", false, false, false) : shader;
            const unsigned int activeProgram = activeShader->getShaderProgram();
            if (activeShader != shader) {
                if (boundProgram != activeProgram) {
                    activeShader->use();
                    boundProgram = activeProgram;
                    isInstancedState = -1;
                }
                activeShader->set("isInstanced", true);
                activeShader->set("lightSpaceMatrix", g_activeShadowUniforms.lightSpaceMatrix);
                if (g_activeShadowUniforms.hasPointParams) {
                    activeShader->set("lightPos", g_activeShadowUniforms.lightPos);
                    activeShader->set("farPlane", g_activeShadowUniforms.farPlane);
                }
                if (deformer->bind) {
                    deformer->bind(*activeShader);
                }
            } else {
                if (boundProgram != baseProgram) {
                    shader->use();
                    boundProgram = baseProgram;
                    isInstancedState = -1;
                }
                if (isInstancedState != 1) {
                    if (isInstancedLoc >= 0) {
                        glUniform1i(isInstancedLoc, 1);
                    }
                    isInstancedState = 1;
                }
            }

            setCullFaceTracked(isMaterialDoubleSided(subMesh.material), cullEnabled);
            subMesh.mesh->setupInstanceAttributes(instanceVBO);

            glBindVertexArray(subMesh.mesh->vao);
            glDrawElementsInstanced(GL_TRIANGLES, subMesh.mesh->indexCount, GL_UNSIGNED_INT, nullptr,
                                    static_cast<GLsizei>(shadowInstanceData.size()));
        }
    } else {
        // Draw each instance with its own model matrix.
        for (const auto& instance : instances) {
            for (const auto& subMesh : model->subMeshes) {
                if (!subMesh.mesh || !subMesh.mesh->isReady()) {
                    continue;
                }

                const auto deformer = subMesh.material ? subMesh.material->getVertexDeformer() : nullptr;
                auto activeShader = deformer ? renderer_detail::getOrCreateDeformedShader(shader, deformer, "shadow", false, false, false) : shader;
                const unsigned int activeProgram = activeShader->getShaderProgram();
                if (activeShader != shader) {
                    if (boundProgram != activeProgram) {
                        activeShader->use();
                        boundProgram = activeProgram;
                        isInstancedState = -1;
                    }
                    activeShader->set("isInstanced", false);
                    activeShader->set("model", instance.worldMatrix);
                    activeShader->set("lightSpaceMatrix", g_activeShadowUniforms.lightSpaceMatrix);
                    if (g_activeShadowUniforms.hasPointParams) {
                        activeShader->set("lightPos", g_activeShadowUniforms.lightPos);
                        activeShader->set("farPlane", g_activeShadowUniforms.farPlane);
                    }
                    if (deformer->bind) {
                        deformer->bind(*activeShader);
                    }
                } else {
                    if (boundProgram != baseProgram) {
                        shader->use();
                        boundProgram = baseProgram;
                        isInstancedState = -1;
                    }
                    if (isInstancedState != 0) {
                        if (isInstancedLoc >= 0) {
                            glUniform1i(isInstancedLoc, 0);
                        }
                        isInstancedState = 0;
                    }
                    if (modelLoc >= 0) {
                        glUniformMatrix4fv(modelLoc, 1, GL_FALSE, &instance.worldMatrix[0][0]);
                    }
                }

                setCullFaceTracked(isMaterialDoubleSided(subMesh.material), cullEnabled);
                glBindVertexArray(subMesh.mesh->vao);
                glDrawElements(GL_TRIANGLES, subMesh.mesh->indexCount, GL_UNSIGNED_INT, nullptr);
            }
        }
    }
}

void Renderer::renderShadowObjects(const std::unordered_map<const Model*, std::vector<VisibleInstance>>& instanceGroups,
                                   const std::shared_ptr<Shader>& shader) {
    if (!shader || !shader->isValid()) {
        return;
    }

    const int modelLoc = shader->getUniformLocation("model");
    const int isInstancedLoc = shader->getUniformLocation("isInstanced");
    bool cullEnabled = true;
    unsigned int boundProgram = shader->getShaderProgram();
    int isInstancedState = -1;

    for (const auto& [model, instances] : instanceGroups) {
        renderShadowModelInstances(model, instances, shader, cullEnabled, boundProgram, isInstancedState, modelLoc, isInstancedLoc);
    }

    restoreCullFaceTracked(cullEnabled, true);
    glBindVertexArray(0);
}

void Renderer::renderShadow(Scene& scene, const std::unordered_map<const Model*, std::vector<VisibleInstance>>& instanceGroups) {
    if (!runtime_settings.shadow) {
        shadowedPointLights.clear();
        pointShadowCount = 0;
        for (auto& entry : pointShadowCache) {
            entry.valid = false;
        }
        for (auto& entry : dirShadowCache) {
            entry.valid = false;
        }

        if (depthMapFBO != 0 && !dirShadowClearedWhenDisabled) {
            glBindFramebuffer(GL_FRAMEBUFFER, depthMapFBO);

            for (unsigned int cascade = 0; cascade < dirShadowCascadeCount; ++cascade) {
                glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, depthMap, 0, static_cast<GLint>(cascade));
                glClear(GL_DEPTH_BUFFER_BIT);
            }

            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            dirShadowClearedWhenDisabled = true;
        }

        return;
    }

    dirShadowClearedWhenDisabled = false;

    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glDepthFunc(GL_LESS);
    glEnable(GL_CULL_FACE);
    glCullFace(GL_BACK);

    std::uint64_t casterSignatureA = 0;
    std::uint64_t casterSignatureB = 0;
    bool hasDynamicDeformer = false;
    computeShadowCasterSignature(instanceGroups, casterSignatureA, casterSignatureB, hasDynamicDeformer);

    renderDirShadow(scene, instanceGroups, casterSignatureA, casterSignatureB, hasDynamicDeformer);
    renderPointShadow(scene, instanceGroups, casterSignatureA, casterSignatureB, hasDynamicDeformer);
}

void Renderer::renderPointShadow(Scene& scene, const std::unordered_map<const Model*, std::vector<VisibleInstance>>& instanceGroups,
                                 std::uint64_t casterSignatureA, std::uint64_t casterSignatureB, bool hasDynamicDeformer) {
    renderer_detail::ScopedDebugGroup debugGroup("Point Shadow");
    shadowedPointLights.clear();

    if (!pointShadowShader || !pointShadowShader->isValid()) {
        pointShadowCount = 0;
        return;
    }

    const auto& lights = scene.getLightManager().getPointLights();

    if (maxArrayTextureLayers <= 0) {
        glGetIntegerv(GL_MAX_ARRAY_TEXTURE_LAYERS, &maxArrayTextureLayers);
    }
    const std::size_t maxPointLights = maxArrayTextureLayers > 0 ? static_cast<std::size_t>(maxArrayTextureLayers / 6) : 0;

    for (const auto* light : lights) {
        if (light->castsShadow && shadowedPointLights.size() < maxPointLights) {
            shadowedPointLights.push_back(light);
        }
    }

    const int count = static_cast<int>(shadowedPointLights.size());

    // Grow cube-array storage only when the number of shadowed lights increases.
    if (count > pointShadowCapacity) {
        glActiveTexture(GL_TEXTURE12);
        glBindTexture(GL_TEXTURE_CUBE_MAP_ARRAY, pointDepthMap);

        const int maxCap = static_cast<int>(maxPointLights);
        const int grown = std::max(count, std::max(1, pointShadowCapacity * 2));
        pointShadowCapacity = maxCap > 0 ? std::min(grown, maxCap) : grown;

        glTexImage3D(GL_TEXTURE_CUBE_MAP_ARRAY, 0, GL_DEPTH_COMPONENT32F, static_cast<GLsizei>(pointShadowRes), static_cast<GLsizei>(pointShadowRes),
                     pointShadowCapacity * 6, 0, GL_DEPTH_COMPONENT, GL_FLOAT, nullptr);

        // Configure sampling once when the texture storage grows.
        glTexParameteri(GL_TEXTURE_CUBE_MAP_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_CUBE_MAP_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_CUBE_MAP_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_CUBE_MAP_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_CUBE_MAP_ARRAY, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);

        // The PBR shader samples this texture through samplerCubeArrayShadow.
        glTexParameteri(GL_TEXTURE_CUBE_MAP_ARRAY, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
        glTexParameteri(GL_TEXTURE_CUBE_MAP_ARRAY, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);

        // Reallocating storage clears all layers, so invalidate every cached light.
        pointShadowCache.assign(static_cast<std::size_t>(pointShadowCapacity), PointShadowCacheEntry{});
    }

    pointShadowCount = count;

    if (count == 0)
        return;

    if (static_cast<int>(pointShadowCache.size()) < pointShadowCapacity) {
        pointShadowCache.resize(static_cast<std::size_t>(pointShadowCapacity));
    }

    const glm::vec3 directions[] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    const glm::vec3 up[] = {{0, -1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}, {0, -1, 0}, {0, -1, 0}};

    const float pointShadowNear = std::max(getEngineConfig().camera_near_plane, 0.15f);
    const float minPointShadowFarPlane = std::max(pointShadowNear * 2.0f, 0.2f);
    bool passBound = false;

    // Render all six cube faces for each shadow-casting light whose inputs changed.
    for (int light = 0; light < count; ++light) {
        const auto* pointLight = shadowedPointLights[light];
        const auto& position = pointLight->position;
        const float farPlane = std::max(minPointShadowFarPlane,
                                        pointLight->radius > 0.0f ? pointLight->radius : 5.0f * std::sqrt(std::max(0.0f, pointLight->intensity)));

        PointShadowCacheEntry& cache = pointShadowCache[static_cast<std::size_t>(light)];
        const bool cacheKeyMatches = !hasDynamicDeformer && cache.valid && cache.scene == &scene && cache.light == pointLight &&
                                     cache.position == position && cache.farPlane == farPlane && cache.resolution == pointShadowRes &&
                                     cache.casterSignatureA == casterSignatureA && cache.casterSignatureB == casterSignatureB;
        if (cacheKeyMatches) {
            continue;
        }

        // Reuse the same grouping storage while culling for each light.
        for (auto& [model, groupedInstances] : culledPointShadowGroups) {
            (void)model;
            groupedInstances.clear();
        }
        scratchPointShadowCasters.clear();

        for (const auto& [model, instances] : instanceGroups) {
            if (!model) {
                continue;
            }
            for (const auto& inst : instances) {
                const glm::vec3 worldCenter = glm::vec3(inst.worldMatrix * glm::vec4(model->boundsCenter, 1.0f));
                const float scaleX = glm::length(glm::vec3(inst.worldMatrix[0]));
                const float scaleY = glm::length(glm::vec3(inst.worldMatrix[1]));
                const float scaleZ = glm::length(glm::vec3(inst.worldMatrix[2]));
                const float maxScale = std::max({scaleX, scaleY, scaleZ});
                const float worldRadius = model->boundsRadius * maxScale;

                const float dist = glm::distance(position, worldCenter);
                if (dist <= farPlane + worldRadius) {
                    culledPointShadowGroups[model].push_back(inst);
                    const std::uint64_t version = inst.object ? inst.object->getWorldVersion() : 0;
                    scratchPointShadowCasters.push_back(PointShadowCasterKey{inst.object, model, version});
                }
            }
        }

        std::sort(scratchPointShadowCasters.begin(), scratchPointShadowCasters.end(),
                  [](const PointShadowCasterKey& a, const PointShadowCasterKey& b) {
                      if (a.object != b.object)
                          return a.object < b.object;
                      if (a.model != b.model)
                          return a.model < b.model;
                      return a.worldVersion < b.worldVersion;
                  });

        const bool isClean = !hasDynamicDeformer && cache.valid && cache.scene == &scene && cache.light == pointLight && cache.position == position &&
                             cache.farPlane == farPlane && cache.resolution == pointShadowRes && cache.casters == scratchPointShadowCasters;

        if (isClean) {
            cache.casterSignatureA = casterSignatureA;
            cache.casterSignatureB = casterSignatureB;
            continue;
        }

        if (!passBound) {
            glActiveTexture(GL_TEXTURE12);
            glBindTexture(GL_TEXTURE_CUBE_MAP_ARRAY, pointDepthMap);
            glViewport(0, 0, static_cast<GLsizei>(pointShadowRes), static_cast<GLsizei>(pointShadowRes));
            glBindFramebuffer(GL_FRAMEBUFFER, pointDepthFBO);
            glDrawBuffer(GL_NONE);
            glReadBuffer(GL_NONE);
            pointShadowShader->use();
            passBound = true;
        }

        // Clear all six layers when this light has no nearby geometry.
        if (scratchPointShadowCasters.empty()) {
            for (int face = 0; face < 6; ++face) {
                glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, pointDepthMap, 0, light * 6 + face);
                glClear(GL_DEPTH_BUFFER_BIT);
            }
        } else {
            const auto projection = glm::perspective(glm::radians(90.0f), 1.0f, pointShadowNear, farPlane);

            pointShadowShader->set("lightPos", position);
            pointShadowShader->set("farPlane", farPlane);

            // Attach and render each cubemap face in turn.
            for (int face = 0; face < 6; ++face) {
                glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, pointDepthMap, 0, light * 6 + face);
                glClear(GL_DEPTH_BUFFER_BIT);

                const glm::mat4 faceMatrix = projection * glm::lookAt(position, position + directions[face], up[face]);
                pointShadowShader->set("lightSpaceMatrix", faceMatrix);
                g_activeShadowUniforms = {faceMatrix, position, farPlane, true};

                renderShadowObjects(culledPointShadowGroups, pointShadowShader);
            }
        }

        cache.scene = &scene;
        cache.light = pointLight;
        cache.position = position;
        cache.farPlane = farPlane;
        cache.resolution = pointShadowRes;
        cache.casterSignatureA = casterSignatureA;
        cache.casterSignatureB = casterSignatureB;
        cache.casters = scratchPointShadowCasters;
        cache.valid = true;
    }

    if (passBound) {
        glBindVertexArray(0);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glViewport(0, 0, framebufferWidth, framebufferHeight);
    }
}

} // namespace knot
