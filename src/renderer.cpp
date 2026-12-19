#include <knot/renderer.h>
#include <glad/gl.h>
#include <GLFW/glfw3.h>
#include <glm/gtc/matrix_inverse.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <iostream>
#include <cassert>
#include <cstddef>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <unordered_set>
#include <random>
#include <limits>
#include <knot/mesh.h>
#include <knot/manager.h>
#include <knot/state.h>
#include <knot/utility/cubemap_baker.h>
#include "GeneratedShaders.h"

#ifdef _WIN32
#define STBIW_WINDOWS_UTF8
#endif
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb/stb_image_write.h>

namespace knot {
namespace {

constexpr float directionalShadowNearPlane = 0.1f;
constexpr float directionalShadowFarPlane = 30.0f;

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

float sanitizeNonNegative(float value, float fallback = 0.0f) {
    return std::isfinite(value) ? std::max(0.0f, value) : fallback;
}

float sanitizeAtLeast(float value, float minimum, float fallback) {
    return std::isfinite(value) ? std::max(minimum, value) : fallback;
}

bool setMaterialCullState(const std::shared_ptr<Material>& material) {
    const bool wasEnabled = glIsEnabled(GL_CULL_FACE) == GL_TRUE;
    const auto pbrMaterial = std::dynamic_pointer_cast<PbrMaterial>(material);

    if (pbrMaterial && pbrMaterial->doubleSided) {
        glDisable(GL_CULL_FACE);
    } else {
        glEnable(GL_CULL_FACE);
    }

    return wasEnabled;
}

void restoreCullState(bool wasEnabled) {
    if (wasEnabled) {
        glEnable(GL_CULL_FACE);
    } else {
        glDisable(GL_CULL_FACE);
    }
}

bool writePng(const std::string& path, int width, int height, std::vector<unsigned char>& pixels) {
    const std::size_t rowBytes = static_cast<std::size_t>(width) * 4u;

    if (rowBytes > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        return false;
    }

    for (int row = 0; row < height / 2; ++row) {
        auto* topRow = pixels.data() + static_cast<std::size_t>(row) * rowBytes;
        auto* bottomRow = pixels.data() + static_cast<std::size_t>(height - row - 1) * rowBytes;
        std::swap_ranges(topRow, topRow + rowBytes, bottomRow);
    }

    return stbi_write_png(path.c_str(), width, height, 4, pixels.data(), static_cast<int>(rowBytes)) != 0;
}

} // namespace

Renderer& Renderer::get() {
    ShaderManager::get();
    static Renderer instance;
    return instance;
}

Renderer::~Renderer() {
    shutdown();
}

VoidResult Renderer::init(GLADloadfunc loadProc) {
    if (initialized) {
        return {};
    }

    const EngineConfig& config = getEngineConfig();
    std::string configError;

    if (!validateEngineConfig(config, &configError)) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Invalid EngineConfig for Renderer::init(): " + configError));
    }

    // Load GL
    if (!gladLoadGL(loadProc)) {
        return std::unexpected(make_error(ErrorCode::OpenGLError, "Failed to load OpenGL functions"));
    }

    GLint maxTextureSize = 0;
    GLint maxCubeMapSize = 0;
    GLint maxFragmentTextureUnits = 0;

    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxTextureSize);
    glGetIntegerv(GL_MAX_CUBE_MAP_TEXTURE_SIZE, &maxCubeMapSize);
    glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS, &maxFragmentTextureUnits);

    if (maxFragmentTextureUnits < 19) {
        return std::unexpected(make_error(ErrorCode::OpenGLError, "The renderer requires at least 19 fragment texture units; available: " +
                                                                      std::to_string(maxFragmentTextureUnits)));
    }

    if (maxTextureSize > 0 && config.dir_shadow_res > static_cast<unsigned int>(maxTextureSize)) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "dir_shadow_res (" + std::to_string(config.dir_shadow_res) +
                                                                          ") exceeds GL_MAX_TEXTURE_SIZE (" + std::to_string(maxTextureSize) + ")"));
    }

    if (maxCubeMapSize > 0 && config.point_shadow_res > static_cast<unsigned int>(maxCubeMapSize)) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "point_shadow_res (" + std::to_string(config.point_shadow_res) +
                                                                          ") exceeds GL_MAX_CUBE_MAP_TEXTURE_SIZE (" +
                                                                          std::to_string(maxCubeMapSize) + ")"));
    }

    dirShadowRes = config.dir_shadow_res;
    dirShadowCascadeCount = config.dir_shadow_cascade_count;
    pointShadowRes = config.point_shadow_res;

    auto shaderInit = ShaderManager::get().init();
    if (!shaderInit) {
        dirShadowRes = 0;
        dirShadowCascadeCount = 0;
        dirLightSpaceMatrices.fill(glm::mat4(1.0f));
        dirShadowCascadeSplits.fill(0.0f);
        dirShadowCascadeNear.fill(0.0f);
        dirShadowCascadeFar.fill(0.0f);
        dirShadowCascadeWidth.fill(0.0f);
        pointShadowRes = 0;

        ShaderManager::get().shutdown();
        return shaderInit;
    }

    initialized = true;

    // Set the baseline OpenGL state for scene rendering.
    glEnable(GL_DEPTH_TEST);
    glDisable(GL_MULTISAMPLE);
    glEnable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glCullFace(GL_BACK);

    glGenBuffers(1, &lightSSBO);
    glGenBuffers(1, &instanceVBO);

    // Create the skybox resources and precompute the BRDF lookup table.
    skyboxMesh = createCube();
    auto skyboxSource = std::make_shared<ShaderSource>(getEngineRoot() + "shaders/skybox.vert", getEngineRoot() + "shaders/skybox.frag");
    auto skyboxShaderResult = ShaderManager::get().createInternalShader(skyboxSource, "internal.skybox");

    if (!skyboxShaderResult) {
        shutdown();
        return std::unexpected(skyboxShaderResult.error());
    }

    skyboxShader = *skyboxShaderResult;

    if (!generateBRDFLUT()) {
        shutdown();
        return std::unexpected(make_error(ErrorCode::OpenGLError, "Failed to generate BRDF LUT"));
    }

    // Shadow Map
    glGenFramebuffers(1, &depthMapFBO);

    // Directional shadow cascades are stored in a depth texture array.
    glGenTextures(1, &depthMap);
    glBindTexture(GL_TEXTURE_2D_ARRAY, depthMap);
    glTexStorage3D(GL_TEXTURE_2D_ARRAY, 1, GL_DEPTH_COMPONENT24, static_cast<GLsizei>(dirShadowRes), static_cast<GLsizei>(dirShadowRes),
                   static_cast<GLsizei>(dirShadowCascadeCount));

    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_BORDER);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_BORDER);

    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);

    float borderColor[] = {1.0f, 1.0f, 1.0f, 1.0f};
    glTexParameterfv(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_BORDER_COLOR, borderColor);

    // Layer-zero views preserve the legacy single-map sampler path when CSM is disabled.
    glGenTextures(1, &legacyDepthMap);
    glTextureView(legacyDepthMap, GL_TEXTURE_2D, depthMap, GL_DEPTH_COMPONENT24, 0, 1, 0, 1);
    glBindTexture(GL_TEXTURE_2D, legacyDepthMap);

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_BORDER);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
    glTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_BORDER_COLOR, borderColor);

    glGenTextures(1, &legacyDepthMapRaw);
    glTextureView(legacyDepthMapRaw, GL_TEXTURE_2D, depthMap, GL_DEPTH_COMPONENT24, 0, 1, 0, 1);
    glBindTexture(GL_TEXTURE_2D, legacyDepthMapRaw);

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_BORDER);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_NONE);
    glTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_BORDER_COLOR, borderColor);

    // Raw depth texture view (sampler2DArray: no comparison, for PCSS blocker search)
    glGenTextures(1, &depthMapRaw);
    glTextureView(depthMapRaw, GL_TEXTURE_2D_ARRAY, depthMap, GL_DEPTH_COMPONENT24, 0, 1, 0, dirShadowCascadeCount);
    glBindTexture(GL_TEXTURE_2D_ARRAY, depthMapRaw);

    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_BORDER);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_COMPARE_MODE, GL_NONE);
    glTexParameterfv(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_BORDER_COLOR, borderColor);

    // Attach the depth array and validate the shadow framebuffer.
    glBindFramebuffer(GL_FRAMEBUFFER, depthMapFBO);

    glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, depthMap, 0, 0);

    glDrawBuffer(GL_NONE);
    glReadBuffer(GL_NONE);

    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        shutdown();
        return std::unexpected(make_error(ErrorCode::OpenGLError, "Shadow framebuffer is not complete"));
    } else {
        glClear(GL_DEPTH_BUFFER_BIT);
    }

    glBindFramebuffer(GL_FRAMEBUFFER, 0);

    // Create the shadow, pre-pass, and screen-space effect shaders.
    auto dirShadowSource = std::make_shared<ShaderSource>(getEngineRoot() + "shaders/dir_shadow.vert", getEngineRoot() + "shaders/dir_shadow.frag");
    auto dirShadowShaderResult = ShaderManager::get().createInternalShader(dirShadowSource, "internal.dirShadow");

    if (!dirShadowShaderResult) {
        shutdown();
        return std::unexpected(dirShadowShaderResult.error());
    }

    dirShadowShader = *dirShadowShaderResult;

    auto pointShadowSource =
        std::make_shared<ShaderSource>(getEngineRoot() + "shaders/point_shadow.vert", getEngineRoot() + "shaders/point_shadow.frag");
    auto pointShadowShaderResult = ShaderManager::get().createInternalShader(pointShadowSource, "internal.pointShadow");

    if (!pointShadowShaderResult) {
        shutdown();
        return std::unexpected(pointShadowShaderResult.error());
    }

    pointShadowShader = *pointShadowShaderResult;

    auto prePassSource = std::make_shared<ShaderSource>(getEngineRoot() + "shaders/prepass.vert", getEngineRoot() + "shaders/prepass.frag");
    auto prePassShaderResult = ShaderManager::get().createInternalShader(prePassSource, "internal.prePass");

    if (!prePassShaderResult) {
        shutdown();
        return std::unexpected(prePassShaderResult.error());
    }

    prePassShader = *prePassShaderResult;

    auto ssaoSource = std::make_shared<ShaderSource>(getEngineRoot() + "shaders/ssao.vert", getEngineRoot() + "shaders/ssao.frag");
    auto ssaoShaderResult = ShaderManager::get().createInternalShader(ssaoSource, "internal.ssao");

    if (!ssaoShaderResult) {
        shutdown();
        return std::unexpected(ssaoShaderResult.error());
    }

    ssaoShader = *ssaoShaderResult;

    auto ssaoBlurSource = std::make_shared<ShaderSource>(getEngineRoot() + "shaders/ssao.vert", getEngineRoot() + "shaders/ssao_blur.frag");
    auto ssaoBlurShaderResult = ShaderManager::get().createInternalShader(ssaoBlurSource, "internal.ssaoBlur");

    if (!ssaoBlurShaderResult) {
        shutdown();
        return std::unexpected(ssaoBlurShaderResult.error());
    }

    ssaoBlurShader = *ssaoBlurShaderResult;

    auto ssgiSource = std::make_shared<ShaderSource>(getEngineRoot() + "shaders/ssao.vert", getEngineRoot() + "shaders/ssgi.frag");
    auto ssgiShaderResult = ShaderManager::get().createInternalShader(ssgiSource, "internal.ssgi");

    if (!ssgiShaderResult) {
        shutdown();
        return std::unexpected(ssgiShaderResult.error());
    }

    ssgiShader = *ssgiShaderResult;

    auto ssgiBlurSource = std::make_shared<ShaderSource>(getEngineRoot() + "shaders/ssao.vert", getEngineRoot() + "shaders/ssgi_blur.frag");
    auto ssgiBlurShaderResult = ShaderManager::get().createInternalShader(ssgiBlurSource, "internal.ssgiBlur");

    if (!ssgiBlurShaderResult) {
        shutdown();
        return std::unexpected(ssgiBlurShaderResult.error());
    }

    ssgiBlurShader = *ssgiBlurShaderResult;

    auto ssgiDebugSource = std::make_shared<ShaderSource>(getEngineRoot() + "shaders/postprocess.vert", getEngineRoot() + "shaders/ssgi_debug.frag");
    auto ssgiDebugShaderResult = ShaderManager::get().createInternalShader(ssgiDebugSource, "internal.ssgiDebug");

    if (!ssgiDebugShaderResult) {
        shutdown();
        return std::unexpected(ssgiDebugShaderResult.error());
    }

    ssgiDebugShader = *ssgiDebugShaderResult;

    auto ssrSource = std::make_shared<ShaderSource>(getEngineRoot() + "shaders/ssr.vert", getEngineRoot() + "shaders/ssr.frag");
    auto ssrShaderResult = ShaderManager::get().createInternalShader(ssrSource, "internal.ssr");

    if (!ssrShaderResult) {
        shutdown();
        return std::unexpected(ssrShaderResult.error());
    }

    ssrShader = *ssrShaderResult;

    auto ssrBlurSource = std::make_shared<ShaderSource>(getEngineRoot() + "shaders/ssr.vert", getEngineRoot() + "shaders/ssr_blur.frag");
    auto ssrBlurShaderResult = ShaderManager::get().createInternalShader(ssrBlurSource, "internal.ssrBlur");

    if (!ssrBlurShaderResult) {
        shutdown();
        return std::unexpected(ssrBlurShaderResult.error());
    }

    ssrBlurShader = *ssrBlurShaderResult;

    auto ssrDebugSource = std::make_shared<ShaderSource>(getEngineRoot() + "shaders/postprocess.vert", getEngineRoot() + "shaders/ssr_debug.frag");
    auto ssrDebugShaderResult = ShaderManager::get().createInternalShader(ssrDebugSource, "internal.ssrDebug");

    if (!ssrDebugShaderResult) {
        shutdown();
        return std::unexpected(ssrDebugShaderResult.error());
    }

    ssrDebugShader = *ssrDebugShaderResult;

    auto heightFogSource = std::make_shared<ShaderSource>(getEngineRoot() + "shaders/postprocess.vert", getEngineRoot() + "shaders/height_fog.frag");
    auto heightFogShaderResult = ShaderManager::get().createInternalShader(heightFogSource, "internal.heightFog");

    if (!heightFogShaderResult) {
        shutdown();
        return std::unexpected(heightFogShaderResult.error());
    }

    heightFogShader = *heightFogShaderResult;

    auto toneMapSource = std::make_shared<ShaderSource>(getEngineRoot() + "shaders/postprocess.vert", getEngineRoot() + "shaders/tonemap.frag");
    auto toneMapShaderResult = ShaderManager::get().createInternalShader(toneMapSource, "internal.toneMap");

    if (!toneMapShaderResult) {
        shutdown();
        return std::unexpected(toneMapShaderResult.error());
    }

    toneMapShader = *toneMapShaderResult;

    if (!initParticlePass()) {
        shutdown();
        return std::unexpected(make_error(ErrorCode::OpenGLError, "Failed to initialize particle pass"));
    }

    // Create the view-space normal and depth target.
    glGenFramebuffers(1, &prePassFBO);
    glGenTextures(1, &prePassTexture);
    glGenTextures(1, &prePassRoughnessTexture);
    glGenTextures(1, &prePassDepth);

    glBindFramebuffer(GL_FRAMEBUFFER, prePassFBO);

    glBindTexture(GL_TEXTURE_2D, prePassTexture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, 1, 1, 0, GL_RGBA, GL_FLOAT, nullptr);

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);

    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, prePassTexture, 0);

    glBindTexture(GL_TEXTURE_2D, prePassRoughnessTexture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R16F, 1, 1, 0, GL_RED, GL_FLOAT, nullptr);

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, prePassRoughnessTexture, 0);

    glBindTexture(GL_TEXTURE_2D, prePassDepth);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, 1, 1, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);

    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, prePassDepth, 0);

    const GLenum prePassDrawBuffers[] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1};
    glDrawBuffers(2, prePassDrawBuffers);

    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        std::cerr << "[Error] SSAO pre-pass framebuffer is not complete!\n";
    }

    const GLenum ssaoDrawBuffer = GL_COLOR_ATTACHMENT0;

    // Create the raw and blurred ambient-occlusion targets.
    glGenFramebuffers(1, &ssaoFBO);
    glGenTextures(1, &ssaoTexture);

    glBindFramebuffer(GL_FRAMEBUFFER, ssaoFBO);

    glBindTexture(GL_TEXTURE_2D, ssaoTexture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R16F, 1, 1, 0, GL_RED, GL_FLOAT, nullptr);

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);

    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, ssaoTexture, 0);
    glDrawBuffers(1, &ssaoDrawBuffer);

    glGenFramebuffers(1, &ssaoBlurFBO);
    glGenTextures(1, &ssaoBlurTexture);

    glBindFramebuffer(GL_FRAMEBUFFER, ssaoBlurFBO);

    glBindTexture(GL_TEXTURE_2D, ssaoBlurTexture);
    const float fullyLit = 1.0f;
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R16F, 1, 1, 0, GL_RED, GL_FLOAT, &fullyLit);

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);

    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, ssaoBlurTexture, 0);
    glDrawBuffers(1, &ssaoDrawBuffer);

    // Allocate the scene radiance color and depth targets for SSGI.
    glGenFramebuffers(1, &ssgiRadianceFBO);
    glBindFramebuffer(GL_FRAMEBUFFER, ssgiRadianceFBO);
    glGenTextures(1, &ssgiRadianceTexture);
    glGenTextures(1, &ssgiRadianceDepth);

    glBindTexture(GL_TEXTURE_2D, ssgiRadianceTexture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, 1, 1, 0, GL_RGBA, GL_FLOAT, nullptr);

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, ssgiRadianceTexture, 0);

    glBindTexture(GL_TEXTURE_2D, ssgiRadianceDepth);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, 1, 1, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);

    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, ssgiRadianceDepth, 0);
    glDrawBuffers(1, &ssaoDrawBuffer);

    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        std::cerr << "[Error] SSGI radiance framebuffer is not complete!\n";
    }

    // Allocate the raw SSGI output target.
    glGenFramebuffers(1, &ssgiFBO);
    glBindFramebuffer(GL_FRAMEBUFFER, ssgiFBO);
    glGenTextures(1, &ssgiTexture);

    glBindTexture(GL_TEXTURE_2D, ssgiTexture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, 1, 1, 0, GL_RGBA, GL_FLOAT, nullptr);

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, ssgiTexture, 0);
    glDrawBuffers(1, &ssaoDrawBuffer);

    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        std::cerr << "[Error] SSGI framebuffer is not complete!\n";
    }

    // Allocate the filtered SSGI output target.
    glGenFramebuffers(1, &ssgiBlurFBO);
    glBindFramebuffer(GL_FRAMEBUFFER, ssgiBlurFBO);
    glGenTextures(1, &ssgiBlurTexture);

    glBindTexture(GL_TEXTURE_2D, ssgiBlurTexture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, 1, 1, 0, GL_RGBA, GL_FLOAT, nullptr);

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, ssgiBlurTexture, 0);
    glDrawBuffers(1, &ssaoDrawBuffer);

    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        std::cerr << "[Error] SSGI blur framebuffer is not complete!\n";
    }

    // Allocate half-resolution raw and blurred screen-space reflection targets.
    glGenFramebuffers(1, &ssrFBO);
    glBindFramebuffer(GL_FRAMEBUFFER, ssrFBO);
    glGenTextures(1, &ssrTexture);

    glBindTexture(GL_TEXTURE_2D, ssrTexture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, 1, 1, 0, GL_RGBA, GL_FLOAT, nullptr);

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, ssrTexture, 0);
    glDrawBuffers(1, &ssaoDrawBuffer);

    glGenFramebuffers(1, &ssrBlurFBO);
    glBindFramebuffer(GL_FRAMEBUFFER, ssrBlurFBO);
    glGenTextures(1, &ssrBlurTexture);

    glBindTexture(GL_TEXTURE_2D, ssrBlurTexture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, 1, 1, 0, GL_RGBA, GL_FLOAT, nullptr);

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, ssrBlurTexture, 0);
    glDrawBuffers(1, &ssaoDrawBuffer);

    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        std::cerr << "[Error] SSR framebuffer targets are incomplete!\n";
    }

    // Allocate the scene color and depth targets used by post-processing.
    glGenFramebuffers(1, &sceneColorFBO);
    glGenTextures(1, &sceneColorTexture);
    glGenTextures(1, &sceneDepthTexture);

    glBindFramebuffer(GL_FRAMEBUFFER, sceneColorFBO);

    glBindTexture(GL_TEXTURE_2D, sceneColorTexture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, 1, 1, 0, GL_RGBA, GL_FLOAT, nullptr);

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, sceneColorTexture, 0);

    glBindTexture(GL_TEXTURE_2D, sceneDepthTexture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, 1, 1, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, sceneDepthTexture, 0);

    glGenFramebuffers(1, &heightFogFBO);
    glGenTextures(1, &heightFogTexture);
    glBindFramebuffer(GL_FRAMEBUFFER, heightFogFBO);

    glBindTexture(GL_TEXTURE_2D, heightFogTexture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, 1, 1, 0, GL_RGBA, GL_FLOAT, nullptr);

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, heightFogTexture, 0);

    glGenFramebuffers(static_cast<GLsizei>(postProcessFBOs.size()), postProcessFBOs.data());
    glGenTextures(static_cast<GLsizei>(postProcessTextures.size()), postProcessTextures.data());

    // Create ping-pong targets for the ordered post-process chain.
    for (std::size_t i = 0; i < postProcessFBOs.size(); ++i) {
        glBindFramebuffer(GL_FRAMEBUFFER, postProcessFBOs[i]);
        glBindTexture(GL_TEXTURE_2D, postProcessTextures[i]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, 1, 1, 0, GL_RGBA, GL_FLOAT, nullptr);

        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, postProcessTextures[i], 0);
    }

    // Build a deterministic hemisphere kernel and 4x4 rotation-noise tile.
    std::mt19937 randomGenerator(0x5A17u);
    std::uniform_real_distribution<float> randomUnit(0.0f, 1.0f);

    for (std::size_t i = 0; i < ssaoKernel.size(); ++i) {
        glm::vec3 sample(randomUnit(randomGenerator) * 2.0f - 1.0f, randomUnit(randomGenerator) * 2.0f - 1.0f, randomUnit(randomGenerator));
        sample = glm::normalize(sample) * randomUnit(randomGenerator);

        const float t = static_cast<float>(i) / static_cast<float>(ssaoKernel.size());
        const float scale = glm::mix(0.1f, 1.0f, t * t);

        ssaoKernel[i] = sample * scale;
    }

    std::array<glm::vec3, 16> noise{};

    for (auto& value : noise) {
        value = glm::vec3(randomUnit(randomGenerator) * 2.0f - 1.0f, randomUnit(randomGenerator) * 2.0f - 1.0f, 0.0f);
    }

    glGenTextures(1, &ssaoNoiseTexture);
    glBindTexture(GL_TEXTURE_2D, ssaoNoiseTexture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB16F, 4, 4, 0, GL_RGB, GL_FLOAT, noise.data());

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);

    glBindFramebuffer(GL_FRAMEBUFFER, 0);

    resizeSSAOTargets(framebufferWidth, framebufferHeight);

    if (!resizePostProcessTargets(framebufferWidth, framebufferHeight)) {
        shutdown();
        return std::unexpected(make_error(ErrorCode::OpenGLError, "Failed to create post-process targets"));
    }

    // Set texture units and upload the kernel once during initialization.
    ssaoShader->use();
    ssaoShader->set("gNormalDepth", 0);
    ssaoShader->set("noiseTexture", 1);
    ssaoShader->set("sampleCount", static_cast<int>(ssaoKernel.size()));

    for (std::size_t i = 0; i < ssaoKernel.size(); ++i) {
        ssaoShader->set("samples[" + std::to_string(i) + "]", ssaoKernel[i]);
    }

    ssaoBlurShader->use();
    ssaoBlurShader->set("ssaoInput", 0);
    ssaoBlurShader->set("gNormalDepth", 1);

    heightFogShader->use();
    heightFogShader->set("u_SceneColorTex", 0);
    heightFogShader->set("gNormalDepth", 1);

    toneMapShader->use();
    toneMapShader->set("u_InputTex", EngineConfig::post_process_input_texture_unit);

    glGenFramebuffers(1, &pointDepthFBO);
    glGenTextures(1, &pointDepthMap);

    initAutoExposure();

    return {};
}

void Renderer::shutdown() {
    // Custom passes may own GL resources, so release them even when the renderer
    // never finished initializing. onShutdown() is safe to call repeatedly.
    shutdownPostProcessPasses();
    shutdownAutoExposure();

    instanceGroups.clear();
    shadowGroups.clear();

    if (!initialized) {
        ShaderManager::get().shutdown();
        return;
    }

    const bool hasContext = (glfwGetCurrentContext() != nullptr);

    if (lightSSBO != 0) {
        if (hasContext) {
            glDeleteBuffers(1, &lightSSBO);
        }

        lightSSBO = 0;
    }

    if (instanceVBO != 0) {
        if (hasContext) {
            glDeleteBuffers(1, &instanceVBO);
        }

        instanceVBO = 0;
    }

    if (brdfLUTTexture != 0) {
        if (hasContext) {
            glDeleteTextures(1, &brdfLUTTexture);
        }

        brdfLUTTexture = 0;
    }

    if (hasContext) {
        glDeleteFramebuffers(1, &prePassFBO);
        glDeleteFramebuffers(1, &ssaoFBO);
        glDeleteFramebuffers(1, &ssaoBlurFBO);
        glDeleteFramebuffers(1, &ssgiRadianceFBO);
        glDeleteFramebuffers(1, &ssgiFBO);
        glDeleteFramebuffers(1, &ssgiBlurFBO);
        glDeleteFramebuffers(1, &ssrFBO);
        glDeleteFramebuffers(1, &ssrBlurFBO);
        glDeleteFramebuffers(1, &sceneColorFBO);
        glDeleteFramebuffers(1, &heightFogFBO);
        glDeleteFramebuffers(static_cast<GLsizei>(postProcessFBOs.size()), postProcessFBOs.data());

        glDeleteTextures(1, &prePassTexture);
        glDeleteTextures(1, &prePassRoughnessTexture);
        glDeleteTextures(1, &prePassDepth);
        glDeleteTextures(1, &ssaoTexture);
        glDeleteTextures(1, &ssaoBlurTexture);
        glDeleteTextures(1, &ssaoNoiseTexture);
        glDeleteTextures(1, &ssgiRadianceTexture);
        glDeleteTextures(1, &ssgiRadianceDepth);
        glDeleteTextures(1, &ssgiTexture);
        glDeleteTextures(1, &ssgiBlurTexture);
        glDeleteTextures(1, &ssrTexture);
        glDeleteTextures(1, &ssrBlurTexture);
        glDeleteTextures(1, &sceneColorTexture);
        glDeleteTextures(1, &sceneDepthTexture);
        glDeleteTextures(1, &heightFogTexture);
        glDeleteTextures(static_cast<GLsizei>(postProcessTextures.size()), postProcessTextures.data());
    }

    prePassFBO = prePassTexture = prePassRoughnessTexture = prePassDepth = ssaoFBO = ssaoTexture = ssaoBlurFBO = ssaoBlurTexture = ssaoNoiseTexture =
        0;
    ssgiRadianceFBO = ssgiRadianceTexture = ssgiRadianceDepth = ssgiFBO = ssgiTexture = ssgiBlurFBO = ssgiBlurTexture = 0;
    ssrFBO = ssrTexture = ssrBlurFBO = ssrBlurTexture = 0;
    sceneColorFBO = sceneColorTexture = sceneDepthTexture = 0;
    heightFogFBO = heightFogTexture = 0;

    postProcessFBOs.fill(0);
    postProcessTextures.fill(0);

    ssaoWidth = ssaoHeight = 0;
    ssgiWidth = ssgiHeight = 0;
    ssrWidth = ssrHeight = 0;
    ssrFullResolutionTargets = false;
    postProcessWidth = postProcessHeight = 0;
    postProcessTargetsReady = false;
    heightFogTargetsReady = false;
    ssgiTargetsReady = false;
    ssrTargetsReady = false;
    sceneColorHistoryValid = false;

    if (quadVAO != 0) {
        if (hasContext) {
            glDeleteVertexArrays(1, &quadVAO);
            glDeleteBuffers(1, &quadVBO);
        }

        quadVAO = 0;
        quadVBO = 0;
    }

    if (hasContext) {
        glDeleteFramebuffers(1, &depthMapFBO);
        glDeleteFramebuffers(1, &pointDepthFBO);

        glDeleteTextures(1, &legacyDepthMapRaw);
        glDeleteTextures(1, &legacyDepthMap);
        glDeleteTextures(1, &depthMapRaw);
        glDeleteTextures(1, &depthMap);
        glDeleteTextures(1, &pointDepthMap);
    }

    depthMapFBO = depthMap = depthMapRaw = legacyDepthMap = legacyDepthMapRaw = pointDepthFBO = pointDepthMap = 0;
    dirShadowRes = 0;
    pointShadowRes = 0;
    pointShadowCount = 0;
    pointShadowCapacity = 0;

    shadowedPointLights.clear();
    pointShadowLayerLookup.clear();
    gpuPointLights.clear();

    dirShadowShader.reset();
    pointShadowShader.reset();
    prePassShader.reset();
    ssaoShader.reset();
    ssaoBlurShader.reset();
    ssgiShader.reset();
    ssgiBlurShader.reset();
    ssgiDebugShader.reset();
    ssrShader.reset();
    ssrBlurShader.reset();
    ssrDebugShader.reset();
    heightFogShader.reset();
    toneMapShader.reset();
    // Custom passes were already shut down at the start of shutdown().

    skyboxMesh.reset();
    skyboxShader.reset();

    if (particleVAO != 0) {
        if (hasContext) {
            glDeleteVertexArrays(1, &particleVAO);
            glDeleteBuffers(1, &particleQuadVBO);
            glDeleteBuffers(1, &particleInstanceVBO);
        }

        particleVAO = 0;
        particleQuadVBO = 0;
        particleInstanceVBO = 0;
    }

    particleShader.reset();
    particleInstances.clear();

    ShaderManager::get().shutdown();
    initialized = false;
}

bool Renderer::initParticlePass() {
    particleShader = ShaderManager::get().getShader("particleShader");

    if (!particleShader) {
        std::cerr << "[Error] Failed to create particle shader" << std::endl;
        return false;
    }

    // Unit quad drawn as a triangle strip; corners are in [-0.5, 0.5].
    const float quad[8] = {
        -0.5f, -0.5f, 0.5f, -0.5f, -0.5f, 0.5f, 0.5f, 0.5f,
    };

    glGenVertexArrays(1, &particleVAO);
    glGenBuffers(1, &particleQuadVBO);
    glGenBuffers(1, &particleInstanceVBO);

    glBindVertexArray(particleVAO);

    glBindBuffer(GL_ARRAY_BUFFER, particleQuadVBO);
    glBufferData(GL_ARRAY_BUFFER, sizeof(quad), quad, GL_STATIC_DRAW);

    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), nullptr);
    glVertexAttribDivisor(0, 0);

    // The instance buffer is re-specified every frame with GL_STREAM_DRAW; the
    // attribute layout and the divisors live on the VAO, so re-uploading the
    // storage is all a frame needs.
    glBindBuffer(GL_ARRAY_BUFFER, particleInstanceVBO);
    glBufferData(GL_ARRAY_BUFFER, 0, nullptr, GL_STREAM_DRAW);

    const auto instanceAttribute = [](GLuint location, GLint components, std::size_t offset) {
        glEnableVertexAttribArray(location);
        glVertexAttribPointer(location, components, GL_FLOAT, GL_FALSE, sizeof(ParticleInstance), reinterpret_cast<const void*>(offset));
        glVertexAttribDivisor(location, 1);
    };

    instanceAttribute(4, 3, offsetof(ParticleInstance, position));
    instanceAttribute(5, 3, offsetof(ParticleInstance, velocity));
    instanceAttribute(6, 1, offsetof(ParticleInstance, size));
    instanceAttribute(7, 4, offsetof(ParticleInstance, color));
    instanceAttribute(8, 1, offsetof(ParticleInstance, normalizedAge));

    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    return true;
}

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

    resizeSSAOTargets(fbWidth, fbHeight);

    glViewport(0, 0, framebufferWidth, framebufferHeight);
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

        std::cerr << "[Error] Compute shader compile failed (" << label << "): " << infoLog << '\n';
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

        std::cerr << "[Error] Compute program link failed (" << label << "): " << infoLog << '\n';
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

    std::array<uint32_t, 256> zeros{};

    glGenBuffers(1, &autoExposureHistogramSSBO);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, autoExposureHistogramSSBO);
    glBufferData(GL_SHADER_STORAGE_BUFFER, static_cast<GLsizeiptr>(zeros.size() * sizeof(uint32_t)), zeros.data(), GL_DYNAMIC_COPY);

    autoExposureDebug = AutoExposureDebugInfo{};

    glGenBuffers(1, &autoExposureStateSSBO);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, autoExposureStateSSBO);
    glBufferData(GL_SHADER_STORAGE_BUFFER, static_cast<GLsizeiptr>(sizeof(AutoExposureDebugInfo)), &autoExposureDebug, GL_DYNAMIC_COPY);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);

    autoExposureReady = true;
    autoExposureHasHistory = false;
    autoExposureWasEnabled = false;

    return true;
}

void Renderer::shutdownAutoExposure() {
    const bool hasContext = (glfwGetCurrentContext() != nullptr);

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

    autoExposureReady = false;
    autoExposureHasHistory = false;
    autoExposureWasEnabled = false;
    hasFrameTimestamp = false;
    autoExposureDebug = AutoExposureDebugInfo{};
}

void Renderer::runAutoExposure(GLuint inputHdrTexture) {
    if (!autoExposureReady || inputHdrTexture == 0 || framebufferWidth <= 0 || framebufferHeight <= 0) {
        return;
    }

    // Read back previous completed frame's exposure state without stalling the current dispatch.
    if (autoExposureHasHistory) {
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, autoExposureStateSSBO);
        glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, static_cast<GLsizeiptr>(sizeof(AutoExposureDebugInfo)), &autoExposureDebug);
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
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

    glUniform1i(glGetUniformLocation(autoExposureHistogramProgram, "u_InputTex"), 0);
    glUniform2i(glGetUniformLocation(autoExposureHistogramProgram, "u_Resolution"), framebufferWidth, framebufferHeight);
    glUniform1f(glGetUniformLocation(autoExposureHistogramProgram, "u_MinLogLum"), kAutoExposureMinLogLum);
    glUniform1f(glGetUniformLocation(autoExposureHistogramProgram, "u_InvLogLumRange"), 1.0f / kAutoExposureLogLumRange);

    const GLuint groupsX = static_cast<GLuint>((framebufferWidth + 15) / 16);
    const GLuint groupsY = static_cast<GLuint>((framebufferHeight + 15) / 16);

    glDispatchCompute(groupsX, groupsY, 1u);
    glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);

    // Pass 2: Trimmed weighted log-luminance average & exponential temporal adaptation.
    glUseProgram(autoExposureAdaptProgram);

    glUniform1f(glGetUniformLocation(autoExposureAdaptProgram, "u_MinLogLum"), kAutoExposureMinLogLum);
    glUniform1f(glGetUniformLocation(autoExposureAdaptProgram, "u_LogLumRange"), kAutoExposureLogLumRange);
    glUniform1f(glGetUniformLocation(autoExposureAdaptProgram, "u_DeltaTime"), frameDeltaTime);
    glUniform1f(glGetUniformLocation(autoExposureAdaptProgram, "u_MinExposure"), minExp);
    glUniform1f(glGetUniformLocation(autoExposureAdaptProgram, "u_MaxExposure"), maxExp);
    glUniform1f(glGetUniformLocation(autoExposureAdaptProgram, "u_AdaptSpeed"), adaptSpeed);
    glUniform1f(glGetUniformLocation(autoExposureAdaptProgram, "u_Compensation"), compensation);
    glUniform1f(glGetUniformLocation(autoExposureAdaptProgram, "u_LowPercent"), kAutoExposureLowPercent);
    glUniform1f(glGetUniformLocation(autoExposureAdaptProgram, "u_HighPercent"), kAutoExposureHighPercent);
    glUniform1i(glGetUniformLocation(autoExposureAdaptProgram, "u_ResetAdaptation"), resetAdaptation ? 1 : 0);

    glDispatchCompute(1u, 1u, 1u);
    glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);

    autoExposureHasHistory = true;
    autoExposureWasEnabled = true;
}

VoidResult Renderer::saveScreenshot(const std::string& path, int width, int height) {
    if (!initialized) {
        return std::unexpected(make_error(ErrorCode::NotInitialized, "Renderer is not initialized"));
    }

    if (path.empty() || width <= 0 || height <= 0 || framebufferWidth <= 0 || framebufferHeight <= 0) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Invalid screenshot parameters"));
    }

    GLint maxTextureSize = 0;
    GLint maxRenderbufferSize = 0;

    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxTextureSize);
    glGetIntegerv(GL_MAX_RENDERBUFFER_SIZE, &maxRenderbufferSize);

    const GLint maxCaptureSize = std::min(maxTextureSize, maxRenderbufferSize);

    if (width > maxCaptureSize || height > maxCaptureSize) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Screenshot dimensions exceed the GPU capture limit (" +
                                                                          std::to_string(maxCaptureSize) + "): " + std::to_string(width) + "x" +
                                                                          std::to_string(height)));
    }

    const bool rerenderAtTargetResolution = width != framebufferWidth || height != framebufferHeight;

    if (rerenderAtTargetResolution && !activeScene) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Cannot render a high-resolution screenshot without an active scene"));
    }

    const std::filesystem::path outputPath(path);

    if (!outputPath.parent_path().empty()) {
        std::error_code error;
        std::filesystem::create_directories(outputPath.parent_path(), error);

        if (error) {
            return std::unexpected(make_error(ErrorCode::IoFailed, "Failed to create screenshot directory: " + outputPath.parent_path().string() +
                                                                       ": " + error.message()));
        }
    }

    const std::size_t captureWidth = static_cast<std::size_t>(width);
    const std::size_t captureHeight = static_cast<std::size_t>(height);

    if (captureWidth > std::numeric_limits<std::size_t>::max() / 4u / captureHeight) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Screenshot dimensions overflow"));
    }

    GLint previousReadFramebuffer = 0;
    GLint previousDrawFramebuffer = 0;
    GLint previousReadBuffer = 0;
    GLint previousDrawBuffer = 0;
    GLint previousTexture = 0;
    GLint previousRenderbuffer = 0;
    GLint previousPixelPackBuffer = 0;
    GLint previousPackAlignment = 0;
    GLint previousActiveTexture = 0;
    GLint previousViewport[4] = {};
    GLfloat clearColor[4] = {};

    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &previousReadFramebuffer);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &previousDrawFramebuffer);
    glGetIntegerv(GL_READ_BUFFER, &previousReadBuffer);
    glGetIntegerv(GL_DRAW_BUFFER0, &previousDrawBuffer);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &previousTexture);
    glGetIntegerv(GL_RENDERBUFFER_BINDING, &previousRenderbuffer);
    glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &previousPixelPackBuffer);
    glGetIntegerv(GL_PACK_ALIGNMENT, &previousPackAlignment);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &previousActiveTexture);
    glGetIntegerv(GL_VIEWPORT, previousViewport);
    glGetFloatv(GL_COLOR_CLEAR_VALUE, clearColor);

    std::vector<unsigned char> pixels(captureWidth * captureHeight * 4u);
    bool captureSucceeded = true;
    Error captureError{ErrorCode::InternalError, "Screenshot capture failed"};

    GLuint captureFBO = 0;
    GLuint captureTexture = 0;
    GLuint captureDepth = 0;

    const int oldFramebufferWidth = framebufferWidth;
    const int oldFramebufferHeight = framebufferHeight;

    if (rerenderAtTargetResolution) {
        glGenFramebuffers(1, &captureFBO);
        glGenTextures(1, &captureTexture);
        glGenRenderbuffers(1, &captureDepth);

        glBindFramebuffer(GL_FRAMEBUFFER, captureFBO);

        glBindTexture(GL_TEXTURE_2D, captureTexture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, captureTexture, 0);

        glBindRenderbuffer(GL_RENDERBUFFER, captureDepth);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, width, height);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, captureDepth);

        glDrawBuffer(GL_COLOR_ATTACHMENT0);
        captureSucceeded = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;

        if (!captureSucceeded) {
            captureError = make_error(ErrorCode::OpenGLError, "Screenshot capture framebuffer is not complete");
        }

        if (captureSucceeded) {
            framebufferWidth = width;
            framebufferHeight = height;

            resizeSSAOTargets(width, height);
            captureSucceeded = resizePostProcessTargets(width, height);

            if (!captureSucceeded) {
                captureError = make_error(ErrorCode::OpenGLError, "Failed to resize post-process targets for screenshot");
            }

            glViewport(0, 0, width, height);
            glClearColor(clearColor[0], clearColor[1], clearColor[2], clearColor[3]);
            glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

            if (captureSucceeded) {
                capturingScreenshot = true;
                auto sceneResult = renderScene(*activeScene, static_cast<float>(width) / static_cast<float>(height));
                capturingScreenshot = false;

                captureSucceeded = static_cast<bool>(sceneResult);

                if (!sceneResult) {
                    captureError = sceneResult.error();
                }
            }
        }

        if (captureSucceeded) {
            glBindFramebuffer(GL_READ_FRAMEBUFFER, captureFBO);
            glReadBuffer(GL_COLOR_ATTACHMENT0);
        }
    } else {
        glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
        glReadBuffer(GL_BACK);
    }

    if (captureSucceeded) {
        glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    }

    if (captureFBO != 0)
        glDeleteFramebuffers(1, &captureFBO);
    if (captureTexture != 0)
        glDeleteTextures(1, &captureTexture);
    if (captureDepth != 0)
        glDeleteRenderbuffers(1, &captureDepth);

    if (rerenderAtTargetResolution) {
        framebufferWidth = oldFramebufferWidth;
        framebufferHeight = oldFramebufferHeight;
        resizeSSAOTargets(oldFramebufferWidth, oldFramebufferHeight);
        resizePostProcessTargets(oldFramebufferWidth, oldFramebufferHeight);
    }

    glActiveTexture(previousActiveTexture);
    glBindTexture(GL_TEXTURE_2D, previousTexture);
    glBindRenderbuffer(GL_RENDERBUFFER, previousRenderbuffer);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, previousReadFramebuffer);
    glReadBuffer(previousReadBuffer);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, previousDrawFramebuffer);
    glDrawBuffer(previousDrawBuffer);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, previousPixelPackBuffer);
    glPixelStorei(GL_PACK_ALIGNMENT, previousPackAlignment);
    glViewport(previousViewport[0], previousViewport[1], previousViewport[2], previousViewport[3]);

    if (!captureSucceeded) {
        return std::unexpected(captureError);
    }

    if (!writePng(path, width, height, pixels)) {
        return std::unexpected(make_error(ErrorCode::IoFailed, "Failed to write screenshot: " + path));
    }

    return {};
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
        std::cerr << "[Error] SSGI framebuffer targets are incomplete at " << width << "x" << height << ".\n";
    }

    if (!ssrTargetsReady) {
        std::cerr << "[Error] SSR framebuffer targets are incomplete at " << width << "x" << height << ".\n";
    }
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
        std::cerr << "[Error] Post-processing framebuffer targets are incomplete at " << width << "x" << height << ".\n";
    }

    return complete;
}

void Renderer::processDirLights(const std::shared_ptr<Shader>& shader, const std::vector<const DirLight*>& dirLights) {
    if (!shader)
        return;

    const DirLight* activeDirLight = nullptr;

    for (const auto* dirLight : dirLights) {
        if (dirLight && dirLight->intensity > 0.0f && glm::length(dirLight->diffuse) > 0.0001f) {
            activeDirLight = dirLight;
        }
    }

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
        gpuLight.radius = light->radius > 0.0f ? light->radius : 5.0f * std::sqrt(light->intensity);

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

void Renderer::renderInstanced(const std::shared_ptr<Model>& model, const std::vector<VisibleInstance>& instances, const Camera& camera,
                               float aspectRatio, bool captureRadiance) {
    if (!model || model->subMeshes.empty() || instances.empty())
        return;

    std::vector<InstanceData> instanceData;
    instanceData.reserve(instances.size());

    for (const auto& inst : instances) {
        instanceData.push_back({inst.worldMatrix});
    }

    // Upload transforms once, then draw each submesh as one instanced batch.
    glBindBuffer(GL_ARRAY_BUFFER, instanceVBO);

    glBufferData(GL_ARRAY_BUFFER, instanceData.size() * sizeof(InstanceData), instanceData.data(), GL_STREAM_DRAW);

    for (const auto& subMesh : model->subMeshes) {
        if (!subMesh.mesh || !subMesh.material || !subMesh.mesh->isReady())
            continue;

        auto shader = subMesh.material->getShader();

        if (!shader || !shader->isValid())
            continue;

        const bool cullWasEnabled = setMaterialCullState(subMesh.material);
        shader->use();
        subMesh.material->bind();

        // Set the per-draw mode and camera uniforms.
        shader->set("isInstanced", true);
        shader->set("reflectionProbeCapture", captureRadiance);

        shader->set("view", camera.getViewMatrix());
        shader->set("projection", camera.getProjectionMatrix(aspectRatio));
        shader->set("cameraPos", camera.position);

        subMesh.mesh->setupInstanceAttributes(instanceVBO);

        // Draw this submesh for all instances in the group.
        glBindVertexArray(subMesh.mesh->vao);

        glDrawElementsInstanced(GL_TRIANGLES, subMesh.mesh->indexCount, GL_UNSIGNED_INT, nullptr, static_cast<GLsizei>(instanceData.size()));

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

        auto shader = subMesh.material->getShader();
        if (!shader || !shader->isValid())
            continue;

        const bool cullWasEnabled = setMaterialCullState(subMesh.material);

        shader->use();
        subMesh.material->bind();

        // Set the object transform and camera uniforms.
        shader->set("isInstanced", false);
        shader->set("reflectionProbeCapture", captureRadiance);

        shader->set("model", worldMatrix);
        shader->set("view", camera.getViewMatrix());
        shader->set("projection", camera.getProjectionMatrix(aspectRatio));
        shader->set("cameraPos", camera.position);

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

    // Remove camera translation so the skybox stays centered around the view.
    skyboxShader->use();

    glm::mat4 view = glm::mat4(glm::mat3(camera.getViewMatrix()));
    glm::mat4 projection = camera.getProjectionMatrix(aspectRatio);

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

    GLint previousSrcAlpha = GL_SRC_ALPHA;
    GLint previousDstAlpha = GL_ONE_MINUS_SRC_ALPHA;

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
    glBlendFunc(static_cast<GLenum>(previousSrcAlpha), static_cast<GLenum>(previousDstAlpha));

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
    const auto dirLights = scene.getLightManager().getDirLights();
    const auto pointLights = scene.getLightManager().getPointLights();

    auto setupSceneUniforms = [&](const std::shared_ptr<Shader>& shader) {
        if (!shader || !shader->isValid())
            return;

        shader->use();

        // Upload the scene's directional and point-light data.
        processDirLights(shader, dirLights);

        shader->set("activePointLightCount", static_cast<int>(pointLights.size()));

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

        // Set the remaining global lighting uniforms.
        shader->set("maxReflectionLOD", 4.0f);

        shader->set("ambientIntensity", sanitizeNonNegative(runtime_settings.ambient, 1.0f));
    };

    struct TranslucentDraw {
        const SubMesh* subMesh;
        glm::mat4 worldMatrix;
        float depth;
    };

    std::vector<TranslucentDraw> translucentDraws;
    std::unordered_map<unsigned int, bool> alphaShaders;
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
        std::unordered_set<unsigned int> preparedShaders;

        for (const auto& subMesh : model->subMeshes) {
            if (!subMesh.material)
                continue;

            auto shader = subMesh.material->getShader();
            if (!shader || !shader->isValid())
                continue;

            if (preparedShaders.insert(shader->getShaderProgram()).second) {
                setupSceneUniforms(shader);

                const bool supportsAlphaPass = glGetUniformLocation(shader->getShaderProgram(), "alphaPass") >= 0;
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

    // Blend translucent fragments from far to near without writing depth.
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glDepthMask(GL_FALSE);

    for (const auto& draw : translucentDraws) {
        const auto& subMesh = *draw.subMesh;

        auto shader = subMesh.material->getShader();
        const bool cullWasEnabled = setMaterialCullState(subMesh.material);
        subMesh.material->bind();

        shader->set("alphaPass", 2);
        shader->set("reflectionProbeCapture", captureRadiance);
        shader->set("isInstanced", false);
        shader->set("model", draw.worldMatrix);
        shader->set("view", view);
        shader->set("projection", camera.getProjectionMatrix(aspectRatio));
        shader->set("cameraPos", camera.position);

        glBindVertexArray(subMesh.mesh->vao);
        glDrawElements(GL_TRIANGLES, subMesh.mesh->indexCount, GL_UNSIGNED_INT, nullptr);

        restoreCullState(cullWasEnabled);

        // Preserve the default behavior of subsequent direct renderSingle calls.
        shader->set("alphaPass", 0);
    }

    glBindVertexArray(0);
    glDepthMask(GL_TRUE);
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

    prePassShader->use();
    prePassShader->set("view", view);
    prePassShader->set("projection", projection);
    prePassShader->set("alphaPass", 1);

    // Draw each visible model with the same instancing threshold as the main pass.
    for (const auto& [modelKey, instances] : instanceGroups) {
        (void)modelKey;

        if (instances.empty() || !instances.front().object || !instances.front().object->model) {
            continue;
        }

        const auto& model = instances.front().object->model;
        const bool useInstancing = instances.size() >= getEngineConfig().renderer_instance_threshold;

        if (useInstancing) {
            std::vector<InstanceData> instanceData;
            instanceData.reserve(instances.size());

            for (const auto& instance : instances) {
                instanceData.push_back({instance.worldMatrix});
            }

            glBindBuffer(GL_ARRAY_BUFFER, instanceVBO);
            glBufferData(GL_ARRAY_BUFFER, instanceData.size() * sizeof(InstanceData), instanceData.data(), GL_STREAM_DRAW);
        }

        prePassShader->set("isInstanced", useInstancing);

        for (const auto& subMesh : model->subMeshes) {
            if (!subMesh.mesh || !subMesh.mesh->isReady() || !subMesh.material) {
                continue;
            }

            // Material binding selects its own shader, so restore the pre-pass shader.
            subMesh.material->bind();
            prePassShader->use();
            prePassShader->set("material.albedoMap", 0);

            const auto pbrMaterial = std::dynamic_pointer_cast<PbrMaterial>(subMesh.material);
            prePassShader->set("materialOpacity", pbrMaterial ? pbrMaterial->getOpacity() : 1.0f);

            glActiveTexture(GL_TEXTURE1);
            glBindTexture(GL_TEXTURE_2D, pbrMaterial ? pbrMaterial->roughnessMap : 0);
            prePassShader->set("material.roughnessMap", 1);
            prePassShader->set("materialRoughness", pbrMaterial ? pbrMaterial->baseRoughness : 1.0f);
            prePassShader->set("hasRoughnessMap", pbrMaterial && pbrMaterial->hasRoughnessMap());

            const bool cullWasEnabled = setMaterialCullState(subMesh.material);

            if (useInstancing) {
                subMesh.mesh->setupInstanceAttributes(instanceVBO);

                glBindVertexArray(subMesh.mesh->vao);
                glDrawElementsInstanced(GL_TRIANGLES, subMesh.mesh->indexCount, GL_UNSIGNED_INT, nullptr, static_cast<GLsizei>(instances.size()));
            } else {
                for (const auto& instance : instances) {
                    prePassShader->set("model", instance.worldMatrix);

                    glBindVertexArray(subMesh.mesh->vao);
                    glDrawElements(GL_TRIANGLES, subMesh.mesh->indexCount, GL_UNSIGNED_INT, nullptr);
                }
            }

            restoreCullState(cullWasEnabled);
        }
    }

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
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_DEPTH_TEST);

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
    ssgiShader->set("radius", sanitizeAtLeast(runtime_settings.ssgi_radius, 0.01f, 2.0f));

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

VoidResult Renderer::renderScene(Scene& scene, float aspectRatio) {
    if (!initialized) {
        return std::unexpected(make_error(ErrorCode::NotInitialized, "Renderer is not initialized"));
    }

    resizeSSAOTargets(framebufferWidth, framebufferHeight);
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

    if (!resizePostProcessTargets(framebufferWidth, framebufferHeight)) {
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
    glViewport(0, 0, framebufferWidth, framebufferHeight);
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
    const int resizeWidth = postProcessTargetsReady ? postProcessWidth : framebufferWidth;
    const int resizeHeight = postProcessTargetsReady ? postProcessHeight : framebufferHeight;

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
    glViewport(0, 0, framebufferWidth, framebufferHeight);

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

    for (const DirLight* light : scene.getLightManager().getDirLights()) {
        if (light && glm::length(light->getDirection()) > 0.0001f) {
            sunDirection = glm::normalize(-light->getDirection());
            break;
        }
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

    const glm::ivec2 resolution(framebufferWidth, framebufferHeight);
    const glm::vec2 texelSize(1.0f / static_cast<float>(std::max(1, framebufferWidth)), 1.0f / static_cast<float>(std::max(1, framebufferHeight)));

    // Snapshot active camera and primary directional-light data for passes that
    // need scene-space information, such as screen-space god rays.
    glm::mat4 passViewMatrix(1.0f);
    glm::mat4 passProjectionMatrix(1.0f);
    glm::vec3 passCameraPosition(0.0f);
    glm::vec3 passSunDirection(0.0f, 1.0f, 0.0f);
    glm::vec3 passSunColor(1.0f, 0.9f, 0.7f);
    float passFarPlane = 100.0f;

    if (activeScene) {
        const Camera& camera = activeScene->getCamera();
        const float aspectRatio = framebufferHeight > 0 ? static_cast<float>(framebufferWidth) / static_cast<float>(framebufferHeight) : 1.0f;

        passViewMatrix = camera.getViewMatrix();
        passProjectionMatrix = camera.getProjectionMatrix(aspectRatio);
        passCameraPosition = camera.position;
        passFarPlane = camera.farPlane;

        for (const DirLight* light : activeScene->getLightManager().getDirLights()) {
            if (!light || light->intensity <= 0.0f) {
                continue;
            }

            const glm::vec3 direction = light->getDirection();
            if (glm::length(direction) <= 0.0001f) {
                continue;
            }

            passSunDirection = glm::normalize(-direction);
            passSunColor = glm::clamp(light->diffuse, glm::vec3(0.0f), glm::vec3(1.0f));
            break;
        }
    }

    // Every full-screen pass starts and ends from this known baseline so passes
    // cannot leak their viewport, blend, depth, cull, or sRGB state.
    const auto prepareFullscreenPass = [&](GLuint targetFramebuffer) {
        glBindFramebuffer(GL_FRAMEBUFFER, targetFramebuffer);
        glViewport(0, 0, framebufferWidth, framebufferHeight);

        glDisable(GL_DEPTH_TEST);
        glDepthMask(GL_FALSE);
        glDisable(GL_BLEND);
        glDisable(GL_CULL_FACE);
        glDisable(GL_FRAMEBUFFER_SRGB);

        glBindVertexArray(0);
        glActiveTexture(GL_TEXTURE0);
    };

    const auto drawShaderPass = [&](const PostProcessPass& pass, GLuint targetFramebuffer, GLuint sourceTexture) {
        prepareFullscreenPass(targetFramebuffer);

        const std::shared_ptr<Shader>& shader = pass.shader;
        shader->use();

        // Allow custom setup to populate pass-specific uniforms and textures.
        if (pass.setup) {
            pass.setup(*shader, sceneColorTexture, sceneDepthTexture, resolution);
        }

        // Supply the common input, scene, and resolution uniforms.
        shader->set("u_InputTex", EngineConfig::post_process_input_texture_unit);
        shader->set("u_SceneColorTex", EngineConfig::post_process_scene_color_texture_unit);
        shader->set("u_SceneDepthTex", EngineConfig::post_process_scene_depth_texture_unit);
        shader->set("u_Resolution", glm::vec2(static_cast<float>(framebufferWidth), static_cast<float>(framebufferHeight)));
        shader->set("u_TexelSize", texelSize);

        // Bind the source color, scene buffers, and draw the pass.
        glActiveTexture(GL_TEXTURE0 + EngineConfig::post_process_input_texture_unit);
        glBindTexture(GL_TEXTURE_2D, sourceTexture);

        glActiveTexture(GL_TEXTURE0 + EngineConfig::post_process_scene_color_texture_unit);
        glBindTexture(GL_TEXTURE_2D, sceneColorTexture);

        glActiveTexture(GL_TEXTURE0 + EngineConfig::post_process_scene_depth_texture_unit);
        glBindTexture(GL_TEXTURE_2D, sceneDepthTexture);

        glActiveTexture(GL_TEXTURE0);
        renderQuad();

        prepareFullscreenPass(targetFramebuffer);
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

    const auto executeCustomPass = [&](const PostProcessPass& pass, GLuint targetFramebuffer, GLuint sourceTexture) -> VoidResult {
        prepareFullscreenPass(targetFramebuffer);
        ensureQuad();

        PostProcessContext ctx;

        ctx.inputColorTex = sourceTexture;
        ctx.sceneColorTex = sceneColorTexture;
        ctx.sceneDepthTex = sceneDepthTexture;
        ctx.gNormalDepthTex = prePassTexture;
        ctx.gAlbedoTex = 0;

        ctx.resolution = resolution;
        ctx.texelSize = texelSize;

        ctx.viewMatrix = passViewMatrix;
        ctx.projectionMatrix = passProjectionMatrix;
        ctx.cameraPosition = passCameraPosition;
        ctx.sunDirection = passSunDirection;
        ctx.sunColor = passSunColor;
        ctx.farPlane = passFarPlane;

        ctx.targetFBO = targetFramebuffer;
        ctx.quadVAO = quadVAO;
        ctx.drawFullscreenQuad = [this]() { renderQuad(); };

        auto result = pass.customPass->execute(ctx);

        // Isolate the next pass from whatever state the custom pass left behind.
        prepareFullscreenPass(targetFramebuffer);
        return result;
    };

    const auto runPass = [&](const PostProcessPass& pass, GLuint targetFramebuffer, GLuint sourceTexture) -> VoidResult {
        if (pass.customPass) {
            return executeCustomPass(pass, targetFramebuffer, sourceTexture);
        }

        drawShaderPass(pass, targetFramebuffer, sourceTexture);
        return {};
    };

    for (const PostProcessPass& pass : postProcessPasses) {
        const GLuint targetFramebuffer = postProcessFBOs[nextTarget];

        if (auto passResult = runPass(pass, targetFramebuffer, currentInputTexture); !passResult) {
            restoreState();
            return passResult;
        }

        currentInputTexture = postProcessTextures[nextTarget];
        nextTarget = 1 - nextTarget;
    }

    const bool useAutoExposure = runtime_settings.auto_exposure && autoExposureReady;

    if (useAutoExposure) {
        if (!capturingScreenshot) {
            runAutoExposure(currentInputTexture);
        }
    } else {
        autoExposureWasEnabled = false;

        const float manualExp = sanitizeNonNegative(runtime_settings.exposure, 1.0f);
        autoExposureDebug.adaptedExposure = manualExp;
        autoExposureDebug.targetExposure = manualExp;
    }

    const auto drawToneMap = [&](GLuint targetFramebuffer) {
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, targetFramebuffer);
        glViewport(0, 0, framebufferWidth, framebufferHeight);

        if (autoExposureReady) {
            glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, autoExposureStateSSBO);
        }

        toneMapShader->use();
        toneMapShader->set("u_InputTex", EngineConfig::post_process_input_texture_unit);
        toneMapShader->set("u_Exposure", sanitizeNonNegative(runtime_settings.exposure, 1.0f));
        toneMapShader->set("u_AutoExposure", useAutoExposure ? 1 : 0);
        toneMapShader->set("u_TonemapMode", static_cast<int>(runtime_settings.tonemap_mode));

        glActiveTexture(GL_TEXTURE0 + EngineConfig::post_process_input_texture_unit);
        glBindTexture(GL_TEXTURE_2D, currentInputTexture);

        glActiveTexture(GL_TEXTURE0);
        renderQuad();
    };

    if (postTonemapPasses.empty()) {
        drawToneMap(outputFramebuffer);
    } else {
        drawToneMap(postProcessFBOs[nextTarget]);

        currentInputTexture = postProcessTextures[nextTarget];
        nextTarget = 1 - nextTarget;

        for (std::size_t i = 0; i < postTonemapPasses.size(); ++i) {
            const bool isLastPass = i + 1 == postTonemapPasses.size();
            const GLuint targetFramebuffer = isLastPass ? outputFramebuffer : postProcessFBOs[nextTarget];

            if (auto passResult = runPass(postTonemapPasses[i], targetFramebuffer, currentInputTexture); !passResult) {
                restoreState();
                return passResult;
            }

            if (!isLastPass) {
                currentInputTexture = postProcessTextures[nextTarget];
                nextTarget = 1 - nextTarget;
            }
        }
    }

    restoreState();
    return {};
}

VoidResult Renderer::captureReflectionProbe(Scene& scene) {
    if (!initialized) {
        return std::unexpected(make_error(ErrorCode::NotInitialized, "Renderer is not initialized"));
    }

    if (glfwGetCurrentContext() == nullptr) {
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

void Renderer::renderDirShadow(Scene& scene, const std::unordered_map<const Model*, std::vector<VisibleInstance>>& instanceGroups) {
    if (!dirShadowShader || !dirShadowShader->isValid() || dirShadowRes == 0 || dirShadowCascadeCount == 0)
        return;

    const auto dirLights = scene.getLightManager().getDirLights();
    glm::vec3 lightDir(0.0f, -1.0f, 0.0f);

    // Use the first directional light, or a stable default when none is present.
    if (!dirLights.empty()) {
        lightDir = dirLights.front()->getDirection();
    }

    // Normalize the direction and choose a non-parallel up vector.
    if (glm::length(lightDir) < 0.0001f) { // is 0 vector?
        lightDir = glm::vec3(0.0f, -1.0f, 0.0f);
    } else {
        lightDir = glm::normalize(lightDir);
    }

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
                const glm::mat3 linear(instance.worldMatrix);
                const glm::mat3 gram = glm::transpose(linear) * linear;

                float maxRowSum = 0.0f;

                for (int row = 0; row < 3; ++row) {
                    float rowSum = 0.0f;

                    for (int col = 0; col < 3; ++col) {
                        rowSum += std::abs(gram[col][row]);
                    }

                    maxRowSum = std::max(maxRowSum, rowSum);
                }

                const float radius = model->boundsRadius * std::sqrt(maxRowSum);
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

        glViewport(0, 0, static_cast<GLsizei>(dirShadowRes), static_cast<GLsizei>(dirShadowRes));
        glBindFramebuffer(GL_FRAMEBUFFER, depthMapFBO);
        glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, depthMap, 0, 0);
        glClear(GL_DEPTH_BUFFER_BIT);
        glEnable(GL_DEPTH_CLAMP);

        dirShadowShader->use();
        dirShadowShader->set("lightSpaceMatrix", dirLightSpaceMatrices[0]);

        glEnable(GL_POLYGON_OFFSET_FILL);
        glPolygonOffset(1.1f, 1.0f);

        renderShadowObjects(instanceGroups, dirShadowShader);

        glDisable(GL_POLYGON_OFFSET_FILL);
        glDisable(GL_DEPTH_CLAMP);

        glBindVertexArray(0);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glViewport(0, 0, framebufferWidth, framebufferHeight);
        return;
    }

    const Camera& camera = scene.getCamera();
    const float nearPlane = std::max(camera.nearPlane, 0.0001f);
    const float farPlane = std::max(camera.farPlane, nearPlane + 0.0001f);
    const float splitLambda = std::clamp(runtime_settings.dir_shadow_cascade_split_lambda, 0.0f, 1.0f);
    const unsigned int cascadeCount = std::min(runtime_settings.csm ? dirShadowCascadeCount : 1u, EngineConfig::renderer_max_dir_shadow_cascades);

    dirShadowCascadeSplits.fill(farPlane);
    dirShadowCascadeSplits[cascadeCount - 1] = farPlane;

    for (unsigned int i = 1; i < cascadeCount; ++i) {
        const float fraction = static_cast<float>(i) / static_cast<float>(cascadeCount);
        const float uniformSplit = nearPlane + (farPlane - nearPlane) * fraction;
        const float logarithmicSplit = nearPlane * std::pow(farPlane / nearPlane, fraction);
        dirShadowCascadeSplits[i - 1] = std::clamp(splitLambda * logarithmicSplit + (1.0f - splitLambda) * uniformSplit, nearPlane, farPlane);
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
    // The eye is pulled back by the camera far distance; the ortho range itself stays on the slice
    // so depth precision is not spent on that empty gap. GL_DEPTH_CLAMP keeps the nearer casters.
    const float casterReach = std::max(farPlane, 1.0f);

    glViewport(0, 0, static_cast<GLsizei>(dirShadowRes), static_cast<GLsizei>(dirShadowRes));
    glBindFramebuffer(GL_FRAMEBUFFER, depthMapFBO);
    glEnable(GL_DEPTH_CLAMP);

    dirShadowShader->use();

    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(1.1f, 1.0f);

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
        float centerX = std::floor(((minX + maxX) * 0.5f) / texelWorld) * texelWorld;
        float centerY = std::floor(((minY + maxY) * 0.5f) / texelWorld) * texelWorld;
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

        glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, depthMap, 0, static_cast<GLint>(cascade));
        glClear(GL_DEPTH_BUFFER_BIT);

        dirShadowShader->set("lightSpaceMatrix", dirLightSpaceMatrices[cascade]);
        renderShadowObjects(instanceGroups, dirShadowShader);

        previousSplit = farSplit;
    }

    for (unsigned int cascade = cascadeCount; cascade < EngineConfig::renderer_max_dir_shadow_cascades; ++cascade) {
        dirLightSpaceMatrices[cascade] = dirLightSpaceMatrices[cascadeCount - 1];
        dirShadowCascadeNear[cascade] = dirShadowCascadeNear[cascadeCount - 1];
        dirShadowCascadeFar[cascade] = dirShadowCascadeFar[cascadeCount - 1];
        dirShadowCascadeWidth[cascade] = dirShadowCascadeWidth[cascadeCount - 1];
    }

    glDisable(GL_POLYGON_OFFSET_FILL);
    glDisable(GL_DEPTH_CLAMP);

    glBindVertexArray(0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, framebufferWidth, framebufferHeight);
}

void Renderer::renderShadowObjects(const std::unordered_map<const Model*, std::vector<VisibleInstance>>& instanceGroups,
                                   const std::shared_ptr<Shader>& shader) {
    for (const auto& [model, instances] : instanceGroups) {
        if (instances.empty() || !model || model->subMeshes.empty())
            continue;

        const bool useInstancing = instances.size() >= getEngineConfig().renderer_instance_threshold;

        if (useInstancing) {
            // Upload model transforms once for the instanced shadow draw.
            std::vector<InstanceData> instanceData;
            instanceData.reserve(instances.size());

            for (const auto& inst : instances) {
                instanceData.push_back({inst.worldMatrix});
            }

            glBindBuffer(GL_ARRAY_BUFFER, instanceVBO);
            glBufferData(GL_ARRAY_BUFFER, instanceData.size() * sizeof(InstanceData), instanceData.data(), GL_STREAM_DRAW);

            shader->set("isInstanced", true);

            // Draw all submeshes with the shared instance transform buffer.
            for (const auto& subMesh : model->subMeshes) {
                if (!subMesh.mesh || !subMesh.mesh->isReady())
                    continue;

                subMesh.mesh->setupInstanceAttributes(instanceVBO);

                glBindVertexArray(subMesh.mesh->vao);
                glDrawElementsInstanced(GL_TRIANGLES, subMesh.mesh->indexCount, GL_UNSIGNED_INT, nullptr, static_cast<GLsizei>(instanceData.size()));
            }
        } else {
            shader->set("isInstanced", false);

            // Draw each instance with its own model matrix.
            for (const auto& instance : instances) {
                shader->set("model", instance.worldMatrix);

                for (const auto& subMesh : model->subMeshes) {
                    if (!subMesh.mesh || !subMesh.mesh->isReady())
                        continue;

                    glBindVertexArray(subMesh.mesh->vao);
                    glDrawElements(GL_TRIANGLES, subMesh.mesh->indexCount, GL_UNSIGNED_INT, nullptr);
                }
            }
        }
    }

    glBindVertexArray(0);
}

void Renderer::renderShadow(Scene& scene, const std::unordered_map<const Model*, std::vector<VisibleInstance>>& instanceGroups) {
    if (!runtime_settings.shadow) {
        shadowedPointLights.clear();
        pointShadowCount = 0;

        if (depthMapFBO != 0) {
            glBindFramebuffer(GL_FRAMEBUFFER, depthMapFBO);

            for (unsigned int cascade = 0; cascade < dirShadowCascadeCount; ++cascade) {
                glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, depthMap, 0, static_cast<GLint>(cascade));
                glClear(GL_DEPTH_BUFFER_BIT);
            }

            glBindFramebuffer(GL_FRAMEBUFFER, 0);
        }

        return;
    }

    glEnable(GL_CULL_FACE);
    glCullFace(GL_BACK);

    renderDirShadow(scene, instanceGroups);
    renderPointShadow(scene, instanceGroups);
}

void Renderer::renderPointShadow(Scene& scene, const std::unordered_map<const Model*, std::vector<VisibleInstance>>& instanceGroups) {
    shadowedPointLights.clear();

    if (!pointShadowShader || !pointShadowShader->isValid()) {
        pointShadowCount = 0;
        return;
    }

    const auto lights = scene.getLightManager().getPointLights();

    GLint maxLayers = 0;
    glGetIntegerv(GL_MAX_ARRAY_TEXTURE_LAYERS, &maxLayers);

    for (const auto* light : lights) {
        if (light->castsShadow && shadowedPointLights.size() < static_cast<std::size_t>(maxLayers / 6)) {
            shadowedPointLights.push_back(light);
        }
    }

    const int count = static_cast<int>(shadowedPointLights.size());

    glActiveTexture(GL_TEXTURE12);
    glBindTexture(GL_TEXTURE_CUBE_MAP_ARRAY, pointDepthMap);

    // Grow cube-array storage only when the number of shadowed lights increases.
    if (count > pointShadowCapacity) {
        pointShadowCapacity = std::max(count, std::max(1, pointShadowCapacity * 2));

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
    }

    pointShadowCount = count;

    if (count == 0)
        return;

    const glm::vec3 directions[] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    const glm::vec3 up[] = {{0, -1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}, {0, -1, 0}, {0, -1, 0}};

    // Prepare the layered framebuffer and point-shadow shader.
    glViewport(0, 0, static_cast<GLsizei>(pointShadowRes), static_cast<GLsizei>(pointShadowRes));
    glBindFramebuffer(GL_FRAMEBUFFER, pointDepthFBO);
    glDrawBuffer(GL_NONE);
    glReadBuffer(GL_NONE);

    pointShadowShader->use();

    const float pointShadowNear = std::max(getEngineConfig().camera_near_plane, 0.15f);

    // Model keys belong to this shadow pass. Reuse the groups only across its lights.
    std::unordered_map<const Model*, std::vector<VisibleInstance>> culledPointShadowGroups;

    // Render all six cube faces for each shadow-casting light.
    for (int light = 0; light < count; ++light) {
        const auto& position = shadowedPointLights[light]->position;
        const auto* pointLight = shadowedPointLights[light];
        const float farPlane = std::max(pointShadowNear * 2.0f,
                                        pointLight->radius > 0.0f ? pointLight->radius : 5.0f * std::sqrt(std::max(0.0f, pointLight->intensity)));

        const auto projection = glm::perspective(glm::radians(90.0f), 1.0f, pointShadowNear, farPlane);

        // Reuse the same grouping storage while culling for each light.
        for (auto& [model, groupedInstances] : culledPointShadowGroups) {
            (void)model;
            groupedInstances.clear();
        }

        for (const auto& [model, instances] : instanceGroups) {
            for (const auto& inst : instances) {
                glm::vec3 objPos = glm::vec3(inst.worldMatrix[3]);

                const float dist = glm::distance(position, objPos);
                if (dist <= farPlane + 2.0f) {
                    culledPointShadowGroups[model].push_back(inst);
                }
            }
        }

        // Clear all six layers when this light has no nearby geometry.
        bool hasVisibleInstances = false;

        for (const auto& [model, groupedInstances] : culledPointShadowGroups) {
            (void)model;
            hasVisibleInstances |= !groupedInstances.empty();
        }

        if (!hasVisibleInstances) {
            for (int face = 0; face < 6; ++face) {
                glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, pointDepthMap, 0, light * 6 + face);
                glClear(GL_DEPTH_BUFFER_BIT);
            }

            continue;
        }

        pointShadowShader->set("lightPos", position);
        pointShadowShader->set("farPlane", farPlane);

        // Attach and render each cubemap face in turn.
        for (int face = 0; face < 6; ++face) {
            glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, pointDepthMap, 0, light * 6 + face);
            glClear(GL_DEPTH_BUFFER_BIT);

            pointShadowShader->set("lightSpaceMatrix", projection * glm::lookAt(position, position + directions[face], up[face]));

            renderShadowObjects(culledPointShadowGroups, pointShadowShader);
        }
    }

    glBindVertexArray(0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, framebufferWidth, framebufferHeight);
}
} // namespace knot
