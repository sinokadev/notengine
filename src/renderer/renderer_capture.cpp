#include <knot/renderer.h>
#include <glad/gl.h>
#include <GLFW/glfw3.h>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <string>
#include <unordered_map>
#include <vector>

#include <knot/utility/cubemap_baker.h>
#include "renderer_internal.h"

#ifdef _WIN32
#define STBIW_WINDOWS_UTF8
#endif
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb/stb_image_write.h>

namespace knot {
namespace {

class ProbeCaptureCamera final : public Camera {
public:
    ProbeCaptureCamera(const glm::vec3& position, const glm::vec3& direction, const glm::vec3& up) : Camera(position) {
        this->direction = direction;
        this->up = up;
    }

    glm::mat4 getViewMatrix() const override {
        return glm::lookAt(position, position + direction, up);
    }

    glm::mat4 getProjectionMatrix(float) const override {
        return glm::perspective(glm::radians(90.0f), 1.0f, nearPlane, farPlane);
    }

private:
    glm::vec3 direction;
    glm::vec3 up;
};

bool readbackFormatInfo(TextureFormat format, GLenum& outGLFormat, GLenum& outGLType, TexturePixelType& outPixelType, std::size_t& outComponents,
                        std::size_t& outElementSize) {
    switch (format) {
    case TextureFormat::RGBA8:
    case TextureFormat::SRGB8_ALPHA8:
        outGLFormat = GL_RGBA;
        outGLType = GL_UNSIGNED_BYTE;
        outPixelType = TexturePixelType::UnsignedByte;
        outComponents = 4u;
        outElementSize = sizeof(unsigned char);
        return true;
    case TextureFormat::RGB8:
        outGLFormat = GL_RGB;
        outGLType = GL_UNSIGNED_BYTE;
        outPixelType = TexturePixelType::UnsignedByte;
        outComponents = 3u;
        outElementSize = sizeof(unsigned char);
        return true;
    case TextureFormat::RG8:
        outGLFormat = GL_RG;
        outGLType = GL_UNSIGNED_BYTE;
        outPixelType = TexturePixelType::UnsignedByte;
        outComponents = 2u;
        outElementSize = sizeof(unsigned char);
        return true;
    case TextureFormat::R8:
        outGLFormat = GL_RED;
        outGLType = GL_UNSIGNED_BYTE;
        outPixelType = TexturePixelType::UnsignedByte;
        outComponents = 1u;
        outElementSize = sizeof(unsigned char);
        return true;
    case TextureFormat::RGBA16F:
    case TextureFormat::RGBA32F:
        outGLFormat = GL_RGBA;
        outGLType = GL_FLOAT;
        outPixelType = TexturePixelType::Float;
        outComponents = 4u;
        outElementSize = sizeof(float);
        return true;
    case TextureFormat::RGB16F:
        outGLFormat = GL_RGB;
        outGLType = GL_FLOAT;
        outPixelType = TexturePixelType::Float;
        outComponents = 3u;
        outElementSize = sizeof(float);
        return true;
    case TextureFormat::RG16F:
        outGLFormat = GL_RG;
        outGLType = GL_FLOAT;
        outPixelType = TexturePixelType::Float;
        outComponents = 2u;
        outElementSize = sizeof(float);
        return true;
    case TextureFormat::R16F:
        outGLFormat = GL_RED;
        outGLType = GL_FLOAT;
        outPixelType = TexturePixelType::Float;
        outComponents = 1u;
        outElementSize = sizeof(float);
        return true;
    case TextureFormat::Depth24:
    case TextureFormat::Depth32F:
        return false;
    }
    return false;
}

} // namespace

VoidResult Renderer::readFramebufferToTexture(const std::shared_ptr<Texture>& target) {
    if (!initialized) {
        return std::unexpected(make_error(ErrorCode::NotInitialized, "Renderer is not initialized"));
    }

    if (!renderer_detail::hasActiveGLContext()) {
        return std::unexpected(make_error(ErrorCode::NotInitialized, "No active OpenGL context"));
    }

    if (!target || !target->isValid()) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Target texture is null or invalid"));
    }

    const TextureDesc& desc = target->getDesc();
    if (desc.type != TextureType::Texture2D) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Renderer::readFramebufferToTexture() supports Texture2D targets only"));
    }

    GLenum glFormat = GL_RGBA;
    GLenum glType = GL_UNSIGNED_BYTE;
    TexturePixelType pixelType = TexturePixelType::UnsignedByte;
    std::size_t components = 4u;
    std::size_t elementSize = sizeof(unsigned char);
    if (!readbackFormatInfo(desc.format, glFormat, glType, pixelType, components, elementSize)) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Renderer::readFramebufferToTexture() requires a color texture format"));
    }

    const int width = desc.width;
    const int height = desc.height;
    if (width <= 0 || height <= 0 || framebufferWidth <= 0 || framebufferHeight <= 0) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Invalid framebuffer or target texture dimensions"));
    }

    if (width != framebufferWidth || height != framebufferHeight) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Target texture dimensions (" + std::to_string(width) + "x" +
                                                                          std::to_string(height) + ") must match framebuffer dimensions (" +
                                                                          std::to_string(framebufferWidth) + "x" + std::to_string(framebufferHeight) +
                                                                          ")"));
    }

    const std::size_t pixelCount = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    const std::size_t bytesPerPixel = components * elementSize;
    if (static_cast<std::size_t>(width) > std::numeric_limits<std::size_t>::max() / bytesPerPixel / static_cast<std::size_t>(height)) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Framebuffer readback dimensions overflow"));
    }

    GLint previousReadFramebuffer = 0;
    GLint previousReadBuffer = 0;
    GLint previousPixelPackBuffer = 0;
    GLint previousPackAlignment = 4;

    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &previousReadFramebuffer);
    glGetIntegerv(GL_READ_BUFFER, &previousReadBuffer);
    glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &previousPixelPackBuffer);
    glGetIntegerv(GL_PACK_ALIGNMENT, &previousPackAlignment);

    std::vector<std::byte> pixels(pixelCount * bytesPerPixel);

    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    glReadBuffer(GL_BACK);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, width, height, glFormat, glType, pixels.data());

    glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(previousReadFramebuffer));
    glReadBuffer(static_cast<GLenum>(previousReadBuffer));
    glBindBuffer(GL_PIXEL_PACK_BUFFER, static_cast<GLuint>(previousPixelPackBuffer));
    glPixelStorei(GL_PACK_ALIGNMENT, previousPackAlignment);

    return target->update(pixels.data(), pixelType, desc.generateMipmaps);
}

VoidResult Renderer::renderToTexture(Scene& scene, const std::shared_ptr<Texture>& target, float aspectRatio) {
    if (!initialized) {
        return std::unexpected(make_error(ErrorCode::NotInitialized, "Renderer is not initialized"));
    }

    if (!renderer_detail::hasActiveGLContext()) {
        return std::unexpected(make_error(ErrorCode::NotInitialized, "No active OpenGL context"));
    }

    if (!target || !target->isValid()) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Render target texture is null or invalid"));
    }

    const TextureDesc& desc = target->getDesc();
    if (desc.type != TextureType::Texture2D) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Renderer::renderToTexture() supports Texture2D targets only"));
    }

    if (desc.format == TextureFormat::Depth24 || desc.format == TextureFormat::Depth32F) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Renderer::renderToTexture() requires a color texture format"));
    }

    const int width = desc.width;
    const int height = desc.height;
    if (width <= 0 || height <= 0) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Render target texture has invalid dimensions"));
    }

    GLint maxTextureSize = 0;
    GLint maxRenderbufferSize = 0;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxTextureSize);
    glGetIntegerv(GL_MAX_RENDERBUFFER_SIZE, &maxRenderbufferSize);

    const GLint maxCaptureSize = std::min(maxTextureSize, maxRenderbufferSize);
    if (width > maxCaptureSize || height > maxCaptureSize) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Render target dimensions exceed the GPU limit (" +
                                                                          std::to_string(maxCaptureSize) + "): " + std::to_string(width) + "x" +
                                                                          std::to_string(height)));
    }

    const float resolvedAspectRatio =
        (aspectRatio > 0.0f && std::isfinite(aspectRatio)) ? aspectRatio : static_cast<float>(width) / static_cast<float>(height);

    GLint previousReadFramebuffer = 0;
    GLint previousDrawFramebuffer = 0;
    GLint previousReadBuffer = 0;
    GLint previousDrawBuffer = 0;
    GLint previousTexture = 0;
    GLint previousRenderbuffer = 0;
    GLint previousActiveTexture = 0;
    GLint previousViewport[4] = {};
    GLfloat clearColor[4] = {};

    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &previousReadFramebuffer);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &previousDrawFramebuffer);
    glGetIntegerv(GL_READ_BUFFER, &previousReadBuffer);
    glGetIntegerv(GL_DRAW_BUFFER0, &previousDrawBuffer);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &previousTexture);
    glGetIntegerv(GL_RENDERBUFFER_BINDING, &previousRenderbuffer);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &previousActiveTexture);
    glGetIntegerv(GL_VIEWPORT, previousViewport);
    glGetFloatv(GL_COLOR_CLEAR_VALUE, clearColor);

    const int oldFramebufferWidth = framebufferWidth;
    const int oldFramebufferHeight = framebufferHeight;
    Scene* const oldActiveScene = activeScene;
    const bool oldCapturingScreenshot = capturingScreenshot;
    const bool needResize = (width != oldFramebufferWidth || height != oldFramebufferHeight);

    GLuint targetFBO = 0;
    GLuint targetDepth = 0;
    bool renderSucceeded = true;
    Error renderError{ErrorCode::InternalError, "Render to texture failed"};

    glGenFramebuffers(1, &targetFBO);
    glGenRenderbuffers(1, &targetDepth);

    glBindFramebuffer(GL_FRAMEBUFFER, targetFBO);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target->getNativeHandle(), 0);

    glBindRenderbuffer(GL_RENDERBUFFER, targetDepth);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, width, height);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, targetDepth);

    glDrawBuffer(GL_COLOR_ATTACHMENT0);
    glReadBuffer(GL_COLOR_ATTACHMENT0);

    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        renderSucceeded = false;
        renderError = make_error(ErrorCode::OpenGLError, "Render target framebuffer is not complete");
    }

    if (renderSucceeded) {
        if (needResize) {
            framebufferWidth = width;
            framebufferHeight = height;
            updateRenderResolution();
            resizeSSAOTargets(renderWidth, renderHeight);
            if (!resizePostProcessTargets(renderWidth, renderHeight)) {
                renderSucceeded = false;
                renderError = make_error(ErrorCode::OpenGLError, "Failed to resize post-process targets for renderToTexture");
            }
        }

        if (renderSucceeded) {
            glViewport(0, 0, width, height);
            glClearColor(clearColor[0], clearColor[1], clearColor[2], clearColor[3]);
            glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

            capturingScreenshot = true;
            auto sceneResult = renderScene(scene, resolvedAspectRatio);
            capturingScreenshot = oldCapturingScreenshot;

            if (!sceneResult) {
                renderSucceeded = false;
                renderError = sceneResult.error();
            }
        }
    }

    glDeleteRenderbuffers(1, &targetDepth);
    glDeleteFramebuffers(1, &targetFBO);

    if (needResize) {
        framebufferWidth = oldFramebufferWidth;
        framebufferHeight = oldFramebufferHeight;
        updateRenderResolution();
        resizeSSAOTargets(renderWidth, renderHeight);
        resizePostProcessTargets(renderWidth, renderHeight);
    }

    activeScene = oldActiveScene;
    capturingScreenshot = oldCapturingScreenshot;

    if (renderSucceeded && desc.generateMipmaps) {
        glBindTexture(GL_TEXTURE_2D, target->getNativeHandle());
        glGenerateMipmap(GL_TEXTURE_2D);
    }

    glActiveTexture(static_cast<GLenum>(previousActiveTexture));
    glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(previousTexture));
    glBindRenderbuffer(GL_RENDERBUFFER, static_cast<GLuint>(previousRenderbuffer));
    glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(previousReadFramebuffer));
    glReadBuffer(static_cast<GLenum>(previousReadBuffer));
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(previousDrawFramebuffer));
    glDrawBuffer(static_cast<GLenum>(previousDrawBuffer));
    glViewport(previousViewport[0], previousViewport[1], previousViewport[2], previousViewport[3]);
    glClearColor(clearColor[0], clearColor[1], clearColor[2], clearColor[3]);

    if (!renderSucceeded) {
        return std::unexpected(renderError);
    }

    return {};
}

VoidResult Renderer::captureReflectionProbe(Scene& scene) {
    if (!initialized) {
        return std::unexpected(make_error(ErrorCode::NotInitialized, "Renderer is not initialized"));
    }

    if (!renderer_detail::hasActiveGLContext()) {
        return std::unexpected(make_error(ErrorCode::NotInitialized, "No active OpenGL context"));
    }

    if (!scene.reflectionProbe) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Scene has no reflection probe configured"));
    }

    auto& probe = *scene.reflectionProbe;
    const int size = probe.resolution;

    const glm::vec3 directions[] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    const glm::vec3 up[] = {{0, -1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}, {0, -1, 0}, {0, -1, 0}};

    // Save the GL state this capture temporarily changes.
    GLint originalDrawFramebuffer = 0;
    GLint originalReadFramebuffer = 0;
    GLint originalViewport[4];
    GLint originalDepthFunction = GL_LESS;
    GLint originalCullFaceMode = GL_BACK;
    GLint originalRenderbuffer = 0;
    GLint originalActiveTexture = GL_TEXTURE0;
    GLint originalCubeMapBinding = 0;
    GLint originalBlendFunctions[4];
    GLint originalBlendEquations[2];
    GLfloat originalClearColor[4];
    GLboolean originalDepthMask = GL_TRUE;

    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &originalDrawFramebuffer);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &originalReadFramebuffer);
    glGetIntegerv(GL_VIEWPORT, originalViewport);
    glGetIntegerv(GL_DEPTH_FUNC, &originalDepthFunction);
    glGetIntegerv(GL_CULL_FACE_MODE, &originalCullFaceMode);
    glGetIntegerv(GL_RENDERBUFFER_BINDING, &originalRenderbuffer);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &originalActiveTexture);
    glGetIntegerv(GL_TEXTURE_BINDING_CUBE_MAP, &originalCubeMapBinding);
    glGetIntegerv(GL_BLEND_SRC_RGB, &originalBlendFunctions[0]);
    glGetIntegerv(GL_BLEND_DST_RGB, &originalBlendFunctions[1]);
    glGetIntegerv(GL_BLEND_SRC_ALPHA, &originalBlendFunctions[2]);
    glGetIntegerv(GL_BLEND_DST_ALPHA, &originalBlendFunctions[3]);
    glGetIntegerv(GL_BLEND_EQUATION_RGB, &originalBlendEquations[0]);
    glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &originalBlendEquations[1]);

    glGetFloatv(GL_COLOR_CLEAR_VALUE, originalClearColor);
    glGetBooleanv(GL_DEPTH_WRITEMASK, &originalDepthMask);

    const GLboolean depthTestEnabled = glIsEnabled(GL_DEPTH_TEST);
    const GLboolean blendEnabled = glIsEnabled(GL_BLEND);
    const GLboolean cullFaceEnabled = glIsEnabled(GL_CULL_FACE);

    GLuint restoreCubeMapBinding = static_cast<GLuint>(originalCubeMapBinding);

    const unsigned int oldProbeCubeMap = probe.cubeMap;
    const unsigned int oldProbeIrradianceMap = probe.irradianceMap;
    const unsigned int oldProbePrefilterMap = probe.prefilterMap;

    // Restore the saved bindings and fixed-function state after capture.
    auto restoreGLState = [&]() {
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(originalDrawFramebuffer));
        glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(originalReadFramebuffer));
        glViewport(originalViewport[0], originalViewport[1], originalViewport[2], originalViewport[3]);

        glDepthFunc(static_cast<GLenum>(originalDepthFunction));
        glCullFace(static_cast<GLenum>(originalCullFaceMode));
        glBindRenderbuffer(GL_RENDERBUFFER, static_cast<GLuint>(originalRenderbuffer));

        glBlendFuncSeparate(static_cast<GLenum>(originalBlendFunctions[0]), static_cast<GLenum>(originalBlendFunctions[1]),
                            static_cast<GLenum>(originalBlendFunctions[2]), static_cast<GLenum>(originalBlendFunctions[3]));
        glBlendEquationSeparate(static_cast<GLenum>(originalBlendEquations[0]), static_cast<GLenum>(originalBlendEquations[1]));

        glActiveTexture(static_cast<GLenum>(originalActiveTexture));
        glBindTexture(GL_TEXTURE_CUBE_MAP, restoreCubeMapBinding);
        glDepthMask(originalDepthMask);
        glClearColor(originalClearColor[0], originalClearColor[1], originalClearColor[2], originalClearColor[3]);

        if (depthTestEnabled)
            glEnable(GL_DEPTH_TEST);
        else
            glDisable(GL_DEPTH_TEST);

        if (blendEnabled)
            glEnable(GL_BLEND);
        else
            glDisable(GL_BLEND);

        if (cullFaceEnabled)
            glEnable(GL_CULL_FACE);
        else
            glDisable(GL_CULL_FACE);
    };

    // Allocate the radiance cubemap and its framebuffer attachments.
    GLuint captureCubeMap = 0;
    GLuint captureFramebuffer = 0;
    GLuint captureDepth = 0;

    glGenTextures(1, &captureCubeMap);
    glBindTexture(GL_TEXTURE_CUBE_MAP, captureCubeMap);

    for (unsigned int face = 0; face < 6; ++face)
        glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, 0, GL_RGB16F, size, size, 0, GL_RGB, GL_FLOAT, nullptr);

    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);

    // Attach a depth buffer for rendering each cubemap face.
    glGenFramebuffers(1, &captureFramebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, captureFramebuffer);

    glGenRenderbuffers(1, &captureDepth);
    glBindRenderbuffer(GL_RENDERBUFFER, captureDepth);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, size, size);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, captureDepth);

    glDrawBuffer(GL_COLOR_ATTACHMENT0);
    glReadBuffer(GL_COLOR_ATTACHMENT0);

    // Gather scene instances and update shadow data before capturing the probe.
    std::unordered_map<const Model*, std::vector<VisibleInstance>> instances;

    for (const auto& object : scene.getObjectManager().getObjects()) {
        if (object->model && !object->model->subMeshes.empty())
            instances[object->model.get()].push_back({object.get(), object->getWorldMatrix()});
    }

    renderShadow(scene, instances);
    processPointLights(scene.getLightManager().getPointLights());

    // Render the scene into each face using linear HDR output.
    bool complete = true;

    glBindFramebuffer(GL_FRAMEBUFFER, captureFramebuffer);
    glViewport(0, 0, size, size);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);

    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);

    for (unsigned int face = 0; face < 6; ++face) {
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, captureCubeMap, 0);

        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            complete = false;
            break;
        }

        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

        ProbeCaptureCamera camera(probe.position, directions[face], up[face]);
        renderSkybox(scene.getProbeCubeMap(), camera, 1.0f, true);
        renderObjects(scene, instances, camera, 1.0f, false, false, true);
    }

    glDeleteRenderbuffers(1, &captureDepth);
    glDeleteFramebuffers(1, &captureFramebuffer);

    // Discard the incomplete capture and restore GL state on failure.
    if (!complete) {
        glDeleteTextures(1, &captureCubeMap);
        restoreGLState();
        return std::unexpected(make_error(ErrorCode::OpenGLError, "Reflection probe capture framebuffer is not complete"));
    }

    // Bake diffuse and specular IBL from the captured radiance map.
    const unsigned int irradiance = bakeCubemapToIrradianceMap(captureCubeMap, 32);
    const unsigned int prefilter = bakeCubemapToPrefilterMap(captureCubeMap, size);

    if (irradiance == 0 || prefilter == 0) {
        glDeleteTextures(1, &captureCubeMap);

        if (irradiance != 0)
            glDeleteTextures(1, &irradiance);

        if (prefilter != 0)
            glDeleteTextures(1, &prefilter);

        restoreGLState();
        return std::unexpected(make_error(ErrorCode::OpenGLError, "Failed to bake reflection probe irradiance or prefilter maps"));
    }

    // Replace the previous probe maps only after both bakes succeed.
    scene.releaseReflectionProbeMaps();

    probe.cubeMap = captureCubeMap;
    probe.irradianceMap = irradiance;
    probe.prefilterMap = prefilter;

    if (oldProbeCubeMap != 0 && restoreCubeMapBinding == oldProbeCubeMap)
        restoreCubeMapBinding = probe.cubeMap;
    else if (oldProbeIrradianceMap != 0 && restoreCubeMapBinding == oldProbeIrradianceMap)
        restoreCubeMapBinding = probe.irradianceMap;
    else if (oldProbePrefilterMap != 0 && restoreCubeMapBinding == oldProbePrefilterMap)
        restoreCubeMapBinding = probe.prefilterMap;

    restoreGLState();
    return {};
}

VoidResult Renderer::bakeShProbeGrid(Scene& scene, ShProbeGrid& grid, std::size_t probeStart, std::size_t probeCount, bool finalize) {
    if (!initialized) {
        return std::unexpected(make_error(ErrorCode::NotInitialized, "Renderer is not initialized"));
    }
    if (!renderer_detail::hasActiveGLContext()) {
        return std::unexpected(make_error(ErrorCode::NotInitialized, "No active OpenGL context"));
    }
    if (grid.probes().empty()) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "ShProbeGrid is not initialized or empty"));
    }

    const std::size_t totalProbes = grid.probes().size();
    const std::size_t startIdx = std::min(probeStart, totalProbes);
    const std::size_t maxCount = totalProbes - startIdx;
    const std::size_t count = std::min(probeCount, maxCount);
    const std::size_t endIdx = startIdx + count;

    if (count == 0) {
        if (finalize) {
            grid.repairDeadProbes();
            return grid.uploadToGpu();
        }
        return {};
    }

    const auto& cfg = grid.config();
    const int size = cfg.captureResolution;

    const glm::vec3 directions[] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    const glm::vec3 up[] = {{0, -1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}, {0, -1, 0}, {0, -1, 0}};

    GLint originalDrawFramebuffer = 0;
    GLint originalReadFramebuffer = 0;
    GLint originalViewport[4]{};
    GLint originalDepthFunction = GL_LESS;
    GLint originalRenderbuffer = 0;
    GLint originalPackAlignment = 4;
    GLfloat originalClearColor[4]{};
    GLboolean originalDepthMask = GL_TRUE;

    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &originalDrawFramebuffer);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &originalReadFramebuffer);
    glGetIntegerv(GL_VIEWPORT, originalViewport);
    glGetIntegerv(GL_DEPTH_FUNC, &originalDepthFunction);
    glGetIntegerv(GL_RENDERBUFFER_BINDING, &originalRenderbuffer);
    glGetIntegerv(GL_PACK_ALIGNMENT, &originalPackAlignment);
    glGetFloatv(GL_COLOR_CLEAR_VALUE, originalClearColor);
    glGetBooleanv(GL_DEPTH_WRITEMASK, &originalDepthMask);

    const GLboolean depthTestEnabled = glIsEnabled(GL_DEPTH_TEST);
    const GLboolean blendEnabled = glIsEnabled(GL_BLEND);

    auto restoreGLState = [&]() {
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(originalDrawFramebuffer));
        glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(originalReadFramebuffer));
        glViewport(originalViewport[0], originalViewport[1], originalViewport[2], originalViewport[3]);
        glDepthFunc(static_cast<GLenum>(originalDepthFunction));
        glBindRenderbuffer(GL_RENDERBUFFER, static_cast<GLuint>(originalRenderbuffer));
        glPixelStorei(GL_PACK_ALIGNMENT, originalPackAlignment);
        glDepthMask(originalDepthMask);
        glClearColor(originalClearColor[0], originalClearColor[1], originalClearColor[2], originalClearColor[3]);
        if (depthTestEnabled)
            glEnable(GL_DEPTH_TEST);
        else
            glDisable(GL_DEPTH_TEST);
        if (blendEnabled)
            glEnable(GL_BLEND);
        else
            glDisable(GL_BLEND);
    };

    GLuint captureColor = 0;
    GLuint captureDepth = 0;
    GLuint captureFbo = 0;

    glGenTextures(1, &captureColor);
    glBindTexture(GL_TEXTURE_2D, captureColor);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB16F, size, size, 0, GL_RGB, GL_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindTexture(GL_TEXTURE_2D, 0);

    glGenRenderbuffers(1, &captureDepth);
    glBindRenderbuffer(GL_RENDERBUFFER, captureDepth);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, size, size);

    glGenFramebuffers(1, &captureFbo);
    glBindFramebuffer(GL_FRAMEBUFFER, captureFbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, captureColor, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, captureDepth);
    glDrawBuffer(GL_COLOR_ATTACHMENT0);
    glReadBuffer(GL_COLOR_ATTACHMENT0);

    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        glDeleteFramebuffers(1, &captureFbo);
        glDeleteRenderbuffers(1, &captureDepth);
        glDeleteTextures(1, &captureColor);
        restoreGLState();
        return std::unexpected(make_error(ErrorCode::OpenGLError, "SH probe grid capture framebuffer is not complete"));
    }

    // Temporarily detach active SH grid so probes do not capture self-SH feedback.
    const auto previousShGrid = scene.getShProbeGrid();
    scene.setShProbeGrid(nullptr);

    std::unordered_map<const Model*, std::vector<VisibleInstance>> instances;
    for (const auto& object : scene.getObjectManager().getObjects()) {
        if (object->model && !object->model->subMeshes.empty()) {
            instances[object->model.get()].push_back({object.get(), object->getWorldMatrix()});
        }
    }

    // Only rebuild shadow maps and point-light SSBO on the first slice to avoid redundant work during incremental bakes.
    if (startIdx == 0) {
        renderShadow(scene, instances);
        processPointLights(scene.getLightManager().getPointLights());
    }

    glBindFramebuffer(GL_FRAMEBUFFER, captureFbo);
    glViewport(0, 0, size, size);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);

    const std::size_t texelCount = static_cast<std::size_t>(size) * static_cast<std::size_t>(size);
    std::array<std::vector<glm::vec3>, 6> facePixels;
    std::array<std::span<const glm::vec3>, 6> faceSpans;
    for (std::size_t f = 0; f < 6; ++f) {
        facePixels[f].resize(texelCount);
        faceSpans[f] = facePixels[f];
    }

    const std::size_t planeSize = static_cast<std::size_t>(cfg.dim.x) * static_cast<std::size_t>(cfg.dim.y);
    for (std::size_t linearIdx = startIdx; linearIdx < endIdx; ++linearIdx) {
        const int z = static_cast<int>(linearIdx / planeSize);
        const std::size_t rem = linearIdx % planeSize;
        const int y = static_cast<int>(rem / static_cast<std::size_t>(cfg.dim.x));
        const int x = static_cast<int>(rem % static_cast<std::size_t>(cfg.dim.x));

        const glm::vec3 pos = grid.probePosition(x, y, z);
        for (unsigned int face = 0; face < 6; ++face) {
            glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
            ProbeCaptureCamera camera(pos, directions[face], up[face]);
            renderSkybox(scene.getProbeCubeMap(), camera, 1.0f, true);
            renderObjects(scene, instances, camera, 1.0f, false, false, true);
            glReadPixels(0, 0, size, size, GL_RGB, GL_FLOAT, facePixels[face].data());
        }

        float invalidRatio = 0.0f;
        const auto sh = projectCubemapToShL2(faceSpans, size, &invalidRatio);
        ShProbe& probe = grid.probes()[linearIdx];
        probe.sh = sh;
        probe.validity = (invalidRatio > cfg.deadProbeThreshold) ? 0.0f : 1.0f;
    }

    scene.setShProbeGrid(previousShGrid);

    glDeleteFramebuffers(1, &captureFbo);
    glDeleteRenderbuffers(1, &captureDepth);
    glDeleteTextures(1, &captureColor);
    restoreGLState();

    if (finalize) {
        grid.repairDeadProbes();
        return grid.uploadToGpu();
    }
    return {};
}

} // namespace knot
