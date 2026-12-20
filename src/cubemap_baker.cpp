#include <knot/utility/cubemap_baker.h>

#include <algorithm>
#include <cmath>

#include <glad/gl.h>
#include <knot/manager.h>
#include <knot/renderer.h>

namespace knot {
unsigned int bakeHDRMapToCubemap(unsigned int hdrTexture2D, int size) {
    if (hdrTexture2D == 0 || size <= 0) {
        return 0;
    }
    auto bakeSource = std::make_shared<ShaderSource>(getEngineRoot() + "shaders/cubemap_bake.vert", getEngineRoot() + "shaders/cubemap_bake.frag");
    auto bakeShaderResult = ShaderManager::get().createInternalShader(bakeSource, "internal.cubemapBake");
    if (!bakeShaderResult) {
        return 0;
    }
    std::shared_ptr<Shader> bakeShader = *bakeShaderResult;
    if (!bakeShader) {
        return 0;
    }

    glEnable(GL_TEXTURE_CUBE_MAP_SEAMLESS);

    std::shared_ptr<Mesh> boxMesh = createCube();

    unsigned int cubemapID;
    glGenTextures(1, &cubemapID);
    glBindTexture(GL_TEXTURE_CUBE_MAP, cubemapID);
    for (unsigned int i = 0; i < 6; ++i) {
        glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + i, 0, GL_RGB16F, size, size, 0, GL_RGB, GL_FLOAT, nullptr);
    }

    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);

    glm::mat4 captureProjection = glm::perspective(glm::radians(90.0f), 1.0f, 0.1f, 10.0f);
    glm::mat4 captureViews[] = {glm::lookAt(glm::vec3(0.0f), glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f)),
                                glm::lookAt(glm::vec3(0.0f), glm::vec3(-1.0f, 0.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f)),
                                glm::lookAt(glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f)),
                                glm::lookAt(glm::vec3(0.0f), glm::vec3(0.0f, -1.0f, 0.0f), glm::vec3(0.0f, 0.0f, -1.0f)),
                                glm::lookAt(glm::vec3(0.0f), glm::vec3(0.0f, 0.0f, 1.0f), glm::vec3(0.0f, -1.0f, 0.0f)),
                                glm::lookAt(glm::vec3(0.0f), glm::vec3(0.0f, 0.0f, -1.0f), glm::vec3(0.0f, -1.0f, 0.0f))};

    GLint originalDrawFBO = 0;
    GLint originalReadFBO = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &originalDrawFBO);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &originalReadFBO);

    unsigned int captureFBO;
    glGenFramebuffers(1, &captureFBO);
    glBindFramebuffer(GL_FRAMEBUFFER, captureFBO);

    GLint originalViewport[4];
    glGetIntegerv(GL_VIEWPORT, originalViewport);
    GLboolean depthTestEnabled = glIsEnabled(GL_DEPTH_TEST);
    GLboolean cullFaceEnabled = glIsEnabled(GL_CULL_FACE);
    GLboolean blendEnabled = glIsEnabled(GL_BLEND);
    GLboolean scissorEnabled = glIsEnabled(GL_SCISSOR_TEST);

    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_BLEND);
    glDisable(GL_SCISSOR_TEST);

    bakeShader->use();
    bakeShader->set("equirectangularMap", 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, hdrTexture2D);
    glViewport(0, 0, size, size);

    for (unsigned int i = 0; i < 6; ++i) {
        bakeShader->set("view", captureViews[i]);
        bakeShader->set("projection", captureProjection);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_CUBE_MAP_POSITIVE_X + i, cubemapID, 0);
        glClear(GL_COLOR_BUFFER_BIT);

        glBindVertexArray(boxMesh->vao);

        glDrawElements(GL_TRIANGLES, boxMesh->indexCount, GL_UNSIGNED_INT, nullptr);
    }

    glBindTexture(GL_TEXTURE_CUBE_MAP, cubemapID);
    glGenerateMipmap(GL_TEXTURE_CUBE_MAP);

    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(originalDrawFBO));
    glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(originalReadFBO));

    if (depthTestEnabled) {
        glEnable(GL_DEPTH_TEST);
    }
    if (cullFaceEnabled) {
        glEnable(GL_CULL_FACE);
    }
    if (blendEnabled) {
        glEnable(GL_BLEND);
    }
    if (scissorEnabled) {
        glEnable(GL_SCISSOR_TEST);
    }
    glViewport(originalViewport[0], originalViewport[1], originalViewport[2], originalViewport[3]);

    glDeleteFramebuffers(1, &captureFBO);
    return cubemapID;
}

unsigned int bakeCubemapToIrradianceMap(unsigned int envCubemapID, int size = 32) {
    if (envCubemapID == 0 || size <= 0) {
        return 0;
    }
    auto irradSource = std::make_shared<ShaderSource>(getEngineRoot() + "shaders/irradiance_convolution.vert",
                                                      getEngineRoot() + "shaders/irradiance_convolution.frag");
    auto irradShaderResult = ShaderManager::get().createInternalShader(irradSource, "internal.irradiance");
    if (!irradShaderResult) {
        return 0;
    }
    std::shared_ptr<Shader> irradShader = *irradShaderResult;
    if (!irradShader) {
        return 0;
    }

    std::shared_ptr<Mesh> boxMesh = createCube();

    unsigned int irradianceMapID;
    glGenTextures(1, &irradianceMapID);
    glBindTexture(GL_TEXTURE_CUBE_MAP, irradianceMapID);
    for (unsigned int i = 0; i < 6; ++i) {
        // 32x32 is sufficient for diffuse irradiance.
        glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + i, 0, GL_RGB16F, size, size, 0, GL_RGB, GL_FLOAT, nullptr);
    }

    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);

    glm::mat4 captureProjection = glm::perspective(glm::radians(90.0f), 1.0f, 0.1f, 10.0f);
    glm::mat4 captureViews[] = {glm::lookAt(glm::vec3(0.0f), glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f)),
                                glm::lookAt(glm::vec3(0.0f), glm::vec3(-1.0f, 0.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f)),
                                glm::lookAt(glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f)),
                                glm::lookAt(glm::vec3(0.0f), glm::vec3(0.0f, -1.0f, 0.0f), glm::vec3(0.0f, 0.0f, -1.0f)),
                                glm::lookAt(glm::vec3(0.0f), glm::vec3(0.0f, 0.0f, 1.0f), glm::vec3(0.0f, -1.0f, 0.0f)),
                                glm::lookAt(glm::vec3(0.0f), glm::vec3(0.0f, 0.0f, -1.0f), glm::vec3(0.0f, -1.0f, 0.0f))};

    GLint originalDrawFBO = 0;
    GLint originalReadFBO = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &originalDrawFBO);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &originalReadFBO);

    unsigned int captureFBO;
    glGenFramebuffers(1, &captureFBO);
    glBindFramebuffer(GL_FRAMEBUFFER, captureFBO);

    GLint originalViewport[4];
    glGetIntegerv(GL_VIEWPORT, originalViewport);
    GLboolean depthTestEnabled = glIsEnabled(GL_DEPTH_TEST);
    GLboolean cullFaceEnabled = glIsEnabled(GL_CULL_FACE);
    GLboolean blendEnabled = glIsEnabled(GL_BLEND);
    GLboolean scissorEnabled = glIsEnabled(GL_SCISSOR_TEST);

    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_BLEND);
    glDisable(GL_SCISSOR_TEST);

    irradShader->use();
    irradShader->set("environmentMap", 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_CUBE_MAP, envCubemapID);

    glViewport(0, 0, size, size);

    for (unsigned int i = 0; i < 6; ++i) {
        irradShader->set("view", captureViews[i]);
        irradShader->set("projection", captureProjection);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_CUBE_MAP_POSITIVE_X + i, irradianceMapID, 0);
        glClear(GL_COLOR_BUFFER_BIT);

        glBindVertexArray(boxMesh->vao);
        glDrawElements(GL_TRIANGLES, boxMesh->indexCount, GL_UNSIGNED_INT, nullptr);
    }

    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(originalDrawFBO));
    glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(originalReadFBO));

    if (depthTestEnabled)
        glEnable(GL_DEPTH_TEST);
    if (cullFaceEnabled)
        glEnable(GL_CULL_FACE);
    if (blendEnabled)
        glEnable(GL_BLEND);
    if (scissorEnabled)
        glEnable(GL_SCISSOR_TEST);
    glViewport(originalViewport[0], originalViewport[1], originalViewport[2], originalViewport[3]);

    glDeleteFramebuffers(1, &captureFBO);

    return irradianceMapID;
}

unsigned int bakeCubemapToPrefilterMap(unsigned int envCubemapID, int size) {
    if (envCubemapID == 0 || size <= 0) {
        return 0;
    }
    auto prefilterSource = std::make_shared<ShaderSource>(getEngineRoot() + "shaders/prefilter.vert", getEngineRoot() + "shaders/prefilter.frag");
    auto prefilterShaderResult = ShaderManager::get().createInternalShader(prefilterSource, "internal.prefilter");
    if (!prefilterShaderResult) {
        return 0;
    }
    std::shared_ptr<Shader> prefilterShader = *prefilterShaderResult;
    if (!prefilterShader) {
        return 0;
    }

    glEnable(GL_TEXTURE_CUBE_MAP_SEAMLESS);

    std::shared_ptr<Mesh> boxMesh = createCube();

    // Prefilter output requires mip levels.
    unsigned int prefilterMapID;
    glGenTextures(1, &prefilterMapID);
    glBindTexture(GL_TEXTURE_CUBE_MAP, prefilterMapID);
    for (unsigned int i = 0; i < 6; ++i) {
        glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + i, 0, GL_RGB16F, size, size, 0, GL_RGB, GL_FLOAT, nullptr);
    }

    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);

    glGenerateMipmap(GL_TEXTURE_CUBE_MAP);

    glm::mat4 captureProjection = glm::perspective(glm::radians(90.0f), 1.0f, 0.1f, 10.0f);
    glm::mat4 captureViews[] = {glm::lookAt(glm::vec3(0.0f), glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f)),
                                glm::lookAt(glm::vec3(0.0f), glm::vec3(-1.0f, 0.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f)),
                                glm::lookAt(glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f)),
                                glm::lookAt(glm::vec3(0.0f), glm::vec3(0.0f, -1.0f, 0.0f), glm::vec3(0.0f, 0.0f, -1.0f)),
                                glm::lookAt(glm::vec3(0.0f), glm::vec3(0.0f, 0.0f, 1.0f), glm::vec3(0.0f, -1.0f, 0.0f)),
                                glm::lookAt(glm::vec3(0.0f), glm::vec3(0.0f, 0.0f, -1.0f), glm::vec3(0.0f, -1.0f, 0.0f))};

    GLint originalDrawFBO = 0;
    GLint originalReadFBO = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &originalDrawFBO);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &originalReadFBO);

    unsigned int captureFBO;
    glGenFramebuffers(1, &captureFBO);
    glBindFramebuffer(GL_FRAMEBUFFER, captureFBO);

    GLint originalViewport[4];
    glGetIntegerv(GL_VIEWPORT, originalViewport);
    GLboolean depthTestEnabled = glIsEnabled(GL_DEPTH_TEST);
    GLboolean cullFaceEnabled = glIsEnabled(GL_CULL_FACE);
    GLboolean blendEnabled = glIsEnabled(GL_BLEND);
    GLboolean scissorEnabled = glIsEnabled(GL_SCISSOR_TEST);

    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_BLEND);
    glDisable(GL_SCISSOR_TEST);

    prefilterShader->use();
    prefilterShader->set("environmentMap", 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_CUBE_MAP, envCubemapID);

    const unsigned int availableMips = 1u + static_cast<unsigned int>(std::floor(std::log2(static_cast<double>(size))));
    const unsigned int maxMipLevels = std::clamp(availableMips, 1u, 5u);
    for (unsigned int mip = 0; mip < maxMipLevels; ++mip) {
        const unsigned int mipWidth = std::max(1u, static_cast<unsigned int>(size) >> mip);
        const unsigned int mipHeight = std::max(1u, static_cast<unsigned int>(size) >> mip);
        glViewport(0, 0, static_cast<GLsizei>(mipWidth), static_cast<GLsizei>(mipHeight));

        const float roughness = maxMipLevels > 1u ? static_cast<float>(mip) / static_cast<float>(maxMipLevels - 1u) : 0.0f;
        prefilterShader->set("roughness", roughness);

        for (unsigned int i = 0; i < 6; ++i) {
            prefilterShader->set("view", captureViews[i]);
            prefilterShader->set("projection", captureProjection);

            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_CUBE_MAP_POSITIVE_X + i, prefilterMapID, mip);
            glClear(GL_COLOR_BUFFER_BIT);

            glBindVertexArray(boxMesh->vao);
            glDrawElements(GL_TRIANGLES, boxMesh->indexCount, GL_UNSIGNED_INT, nullptr);
        }
    }

    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(originalDrawFBO));
    glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(originalReadFBO));

    if (depthTestEnabled)
        glEnable(GL_DEPTH_TEST);
    if (cullFaceEnabled)
        glEnable(GL_CULL_FACE);
    if (blendEnabled)
        glEnable(GL_BLEND);
    if (scissorEnabled)
        glEnable(GL_SCISSOR_TEST);
    glViewport(originalViewport[0], originalViewport[1], originalViewport[2], originalViewport[3]);

    glDeleteFramebuffers(1, &captureFBO);

    return prefilterMapID;
}

} // namespace knot
