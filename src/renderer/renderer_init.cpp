#include <knot/renderer.h>
#include <glad/gl.h>
#include <GLFW/glfw3.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <iostream>
#include <random>
#include <string>

#include <knot/manager.h>
#include <knot/mesh.h>
#include <knot/state.h>

#include "renderer_internal.h"

namespace knot {

namespace renderer_detail {
namespace {
std::atomic<bool> g_rendererContextAlive{false};
}

bool isRendererContextAlive() {
    return g_rendererContextAlive.load(std::memory_order_acquire);
}

void setRendererContextAlive(bool alive) {
    g_rendererContextAlive.store(alive, std::memory_order_release);
}
} // namespace renderer_detail

VoidResult Renderer::init(GLADloadfunc loadProc) {
    if (initialized) {
        return {};
    }

    if (auto result = initGLContext(loadProc); !result) {
        return result;
    }
    renderer_detail::setRendererContextAlive(true);

    if (auto result = initGeometry(); !result) {
        shutdown();
        return result;
    }

    if (auto result = initShaders(); !result) {
        shutdown();
        return result;
    }

    if (auto result = initShadowTargets(); !result) {
        shutdown();
        return result;
    }

    if (auto result = initScreenSpaceTargets(); !result) {
        shutdown();
        return result;
    }

    if (auto result = initPostProcessTargets(); !result) {
        shutdown();
        return result;
    }

    initialized = true;

    return {};
}

VoidResult Renderer::initGLContext(GLADloadfunc loadProc) {
    const EngineConfig& config = getEngineConfig();
    std::string configError;

    if (!validateEngineConfig(config, &configError)) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Invalid EngineConfig for Renderer::init(): " + configError));
    }

    // Load GL
    if (!gladLoadGL(loadProc)) {
        return std::unexpected(make_error(ErrorCode::OpenGLError, "Failed to load OpenGL functions"));
    }

    if (config.gl_debug_context && glDebugMessageCallback != nullptr) {
        glEnable(GL_DEBUG_OUTPUT);
        glEnable(GL_DEBUG_OUTPUT_SYNCHRONOUS);
        glDebugMessageCallback(renderer_detail::glDebugCallback, nullptr);
        if (glDebugMessageControl != nullptr) {
            glDebugMessageControl(GL_DONT_CARE, GL_DONT_CARE, GL_DEBUG_SEVERITY_NOTIFICATION, 0, nullptr, GL_FALSE);
        }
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
    maxTextureSizeLimit = maxTextureSize;
    renderScale = config.render_scale;
    updateRenderResolution();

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

    // Set the baseline OpenGL state for scene rendering.
    glEnable(GL_DEPTH_TEST);
    glDisable(GL_MULTISAMPLE);
    glEnable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glCullFace(GL_BACK);

    return {};
}

VoidResult Renderer::initGeometry() {
    glGenBuffers(1, &lightSSBO);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, lightSSBO);
    const GPUMovingPointLight emptyLight{};
    glBufferData(GL_SHADER_STORAGE_BUFFER, static_cast<GLsizeiptr>(sizeof(GPUMovingPointLight)), &emptyLight, GL_DYNAMIC_DRAW);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
    renderer_detail::setObjectLabel(GL_BUFFER, lightSSBO, "PointLightSSBO");

    glGenBuffers(1, &instanceVBO);
    glBindBuffer(GL_ARRAY_BUFFER, instanceVBO);
    renderer_detail::setObjectLabel(GL_BUFFER, instanceVBO, "InstanceVBO");
    glBindBuffer(GL_ARRAY_BUFFER, 0);

    skyboxMesh = createCube();

    if (!generateBRDFLUT()) {
        return std::unexpected(make_error(ErrorCode::OpenGLError, "Failed to generate BRDF LUT"));
    }

    if (!initParticlePass()) {
        return std::unexpected(make_error(ErrorCode::OpenGLError, "Failed to initialize particle pass"));
    }

    return {};
}

VoidResult Renderer::initShaders() {
    const auto loadShader = [](const std::string& vertPath, const std::string& fragPath, const char* name,
                               std::shared_ptr<Shader>& outShader) -> VoidResult {
        auto source = std::make_shared<ShaderSource>(getEngineRoot() + vertPath, getEngineRoot() + fragPath);
        auto result = ShaderManager::get().createInternalShader(source, name);

        if (!result) {
            return std::unexpected(result.error());
        }

        outShader = *result;
        return {};
    };

    if (auto result = loadShader("shaders/skybox.vert", "shaders/skybox.frag", "internal.skybox", skyboxShader); !result) {
        return result;
    }

    if (auto result = loadShader("shaders/dir_shadow.vert", "shaders/dir_shadow.frag", "internal.dirShadow", dirShadowShader); !result) {
        return result;
    }

    if (auto result = loadShader("shaders/point_shadow.vert", "shaders/point_shadow.frag", "internal.pointShadow", pointShadowShader); !result) {
        return result;
    }

    if (auto result = loadShader("shaders/prepass.vert", "shaders/prepass.frag", "internal.prePass", prePassShader); !result) {
        return result;
    }

    if (auto result = loadShader("shaders/ssao.vert", "shaders/ssao.frag", "internal.ssao", ssaoShader); !result) {
        return result;
    }

    if (auto result = loadShader("shaders/ssao.vert", "shaders/ssao_blur.frag", "internal.ssaoBlur", ssaoBlurShader); !result) {
        return result;
    }

    if (auto result = loadShader("shaders/ssao.vert", "shaders/ssgi.frag", "internal.ssgi", ssgiShader); !result) {
        return result;
    }

    if (auto result = loadShader("shaders/ssao.vert", "shaders/ssgi_blur.frag", "internal.ssgiBlur", ssgiBlurShader); !result) {
        return result;
    }

    if (auto result = loadShader("shaders/postprocess.vert", "shaders/ssgi_debug.frag", "internal.ssgiDebug", ssgiDebugShader); !result) {
        return result;
    }

    if (auto result = loadShader("shaders/ssr.vert", "shaders/ssr.frag", "internal.ssr", ssrShader); !result) {
        return result;
    }

    if (auto result = loadShader("shaders/ssr.vert", "shaders/ssr_blur.frag", "internal.ssrBlur", ssrBlurShader); !result) {
        return result;
    }

    if (auto result = loadShader("shaders/postprocess.vert", "shaders/ssr_debug.frag", "internal.ssrDebug", ssrDebugShader); !result) {
        return result;
    }

    if (auto result = loadShader("shaders/postprocess.vert", "shaders/height_fog.frag", "internal.heightFog", heightFogShader); !result) {
        return result;
    }

    if (auto result = loadShader("shaders/skybox.vert", "shaders/atmospheric_sky.frag", "internal.atmosphericSky", atmosphericSkyShader); !result) {
        return result;
    }

    if (auto result = loadShader("shaders/postprocess.vert", "shaders/volumetric_fog.frag", "internal.volumetricFog", volumetricFogShader); !result) {
        return result;
    }

    if (auto result = loadShader("shaders/postprocess.vert", "shaders/volumetric_fog_composite.frag", "internal.volumetricComposite",
                                 volumetricCompositeShader);
        !result) {
        return result;
    }

    if (auto result = loadShader("shaders/refraction.vert", "shaders/refraction.frag", "internal.refraction", refractionShader); !result) {
        return result;
    }

    if (auto result = loadShader("shaders/postprocess.vert", "shaders/tonemap.frag", "internal.toneMap", toneMapShader); !result) {
        return result;
    }

    return {};
}

VoidResult Renderer::initShadowTargets() {
    // Shadow Map
    glGenFramebuffers(1, &depthMapFBO);

    // Directional shadow cascades are stored in a depth texture array.
    glGenTextures(1, &depthMap);
    glBindTexture(GL_TEXTURE_2D_ARRAY, depthMap);
    renderer_detail::setObjectLabel(GL_TEXTURE, depthMap, "DirShadowDepthArray");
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
    renderer_detail::setObjectLabel(GL_TEXTURE, legacyDepthMap, "DirShadowLegacyView");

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
    renderer_detail::setObjectLabel(GL_TEXTURE, legacyDepthMapRaw, "DirShadowLegacyRawView");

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
    renderer_detail::setObjectLabel(GL_TEXTURE, depthMapRaw, "DirShadowRawArrayView");

    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_BORDER);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_COMPARE_MODE, GL_NONE);
    glTexParameterfv(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_BORDER_COLOR, borderColor);

    // Attach the depth array and validate the shadow framebuffer.
    glBindFramebuffer(GL_FRAMEBUFFER, depthMapFBO);
    renderer_detail::setObjectLabel(GL_FRAMEBUFFER, depthMapFBO, "DirShadowFBO");

    glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, depthMap, 0, 0);

    glDrawBuffer(GL_NONE);
    glReadBuffer(GL_NONE);

    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        return std::unexpected(make_error(ErrorCode::OpenGLError, "Shadow framebuffer is not complete"));
    } else {
        glClear(GL_DEPTH_BUFFER_BIT);
    }

    glBindFramebuffer(GL_FRAMEBUFFER, 0);

    glGenFramebuffers(1, &pointDepthFBO);
    glGenTextures(1, &pointDepthMap);
    glBindFramebuffer(GL_FRAMEBUFFER, pointDepthFBO);
    renderer_detail::setObjectLabel(GL_FRAMEBUFFER, pointDepthFBO, "PointShadowFBO");
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glBindTexture(GL_TEXTURE_CUBE_MAP_ARRAY, pointDepthMap);
    renderer_detail::setObjectLabel(GL_TEXTURE, pointDepthMap, "PointShadowCubeArray");
    glBindTexture(GL_TEXTURE_CUBE_MAP_ARRAY, 0);
    glGetIntegerv(GL_MAX_ARRAY_TEXTURE_LAYERS, &maxArrayTextureLayers);

    return {};
}

VoidResult Renderer::initScreenSpaceTargets() {
    // Create the view-space normal and depth target.
    glGenFramebuffers(1, &prePassFBO);
    glGenTextures(1, &prePassTexture);
    glGenTextures(1, &prePassRoughnessTexture);
    glGenTextures(1, &prePassDepth);

    glBindFramebuffer(GL_FRAMEBUFFER, prePassFBO);
    renderer_detail::setObjectLabel(GL_FRAMEBUFFER, prePassFBO, "PrePassFBO");

    glBindTexture(GL_TEXTURE_2D, prePassTexture);
    renderer_detail::setObjectLabel(GL_TEXTURE, prePassTexture, "PrePassNormalDepth");
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, 1, 1, 0, GL_RGBA, GL_FLOAT, nullptr);

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, prePassTexture, 0);

    glBindTexture(GL_TEXTURE_2D, prePassRoughnessTexture);
    renderer_detail::setObjectLabel(GL_TEXTURE, prePassRoughnessTexture, "PrePassRoughness");
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R16F, 1, 1, 0, GL_RED, GL_FLOAT, nullptr);

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, prePassRoughnessTexture, 0);

    glBindTexture(GL_TEXTURE_2D, prePassDepth);
    renderer_detail::setObjectLabel(GL_TEXTURE, prePassDepth, "PrePassDepth");
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, 1, 1, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);

    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, prePassDepth, 0);

    const GLenum prePassDrawBuffers[] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1};
    glDrawBuffers(2, prePassDrawBuffers);

    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        return std::unexpected(make_error(ErrorCode::OpenGLError, "SSAO pre-pass framebuffer is not complete"));
    }

    const GLenum ssaoDrawBuffer = GL_COLOR_ATTACHMENT0;

    // Create the raw and blurred ambient-occlusion targets.
    glGenFramebuffers(1, &ssaoFBO);
    glGenTextures(1, &ssaoTexture);

    glBindFramebuffer(GL_FRAMEBUFFER, ssaoFBO);
    renderer_detail::setObjectLabel(GL_FRAMEBUFFER, ssaoFBO, "SSAOFBO");

    glBindTexture(GL_TEXTURE_2D, ssaoTexture);
    renderer_detail::setObjectLabel(GL_TEXTURE, ssaoTexture, "SSAOTexture");
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R16F, 1, 1, 0, GL_RED, GL_FLOAT, nullptr);

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);

    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, ssaoTexture, 0);
    glDrawBuffers(1, &ssaoDrawBuffer);

    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        return std::unexpected(make_error(ErrorCode::OpenGLError, "SSAO framebuffer is not complete"));
    }

    glGenFramebuffers(1, &ssaoBlurFBO);
    glGenTextures(1, &ssaoBlurTexture);

    glBindFramebuffer(GL_FRAMEBUFFER, ssaoBlurFBO);
    renderer_detail::setObjectLabel(GL_FRAMEBUFFER, ssaoBlurFBO, "SSAOBlurFBO");

    glBindTexture(GL_TEXTURE_2D, ssaoBlurTexture);
    renderer_detail::setObjectLabel(GL_TEXTURE, ssaoBlurTexture, "SSAOBlurTexture");
    const float fullyLit = 1.0f;
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R16F, 1, 1, 0, GL_RED, GL_FLOAT, &fullyLit);

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);

    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, ssaoBlurTexture, 0);
    glDrawBuffers(1, &ssaoDrawBuffer);

    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        return std::unexpected(make_error(ErrorCode::OpenGLError, "SSAO blur framebuffer is not complete"));
    }

    // Allocate the scene radiance color and depth targets for SSGI.
    glGenFramebuffers(1, &ssgiRadianceFBO);
    glBindFramebuffer(GL_FRAMEBUFFER, ssgiRadianceFBO);
    glGenTextures(1, &ssgiRadianceTexture);
    glGenTextures(1, &ssgiRadianceDepth);
    renderer_detail::setObjectLabel(GL_FRAMEBUFFER, ssgiRadianceFBO, "SSGIRadianceFBO");

    glBindTexture(GL_TEXTURE_2D, ssgiRadianceTexture);
    renderer_detail::setObjectLabel(GL_TEXTURE, ssgiRadianceTexture, "SSGIRadianceColor");
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, 1, 1, 0, GL_RGBA, GL_FLOAT, nullptr);

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, ssgiRadianceTexture, 0);

    glBindTexture(GL_TEXTURE_2D, ssgiRadianceDepth);
    renderer_detail::setObjectLabel(GL_TEXTURE, ssgiRadianceDepth, "SSGIRadianceDepth");
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, 1, 1, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);

    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, ssgiRadianceDepth, 0);
    glDrawBuffers(1, &ssaoDrawBuffer);

    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        return std::unexpected(make_error(ErrorCode::OpenGLError, "SSGI radiance framebuffer is not complete"));
    }

    // Allocate the raw SSGI output target.
    glGenFramebuffers(1, &ssgiFBO);
    glBindFramebuffer(GL_FRAMEBUFFER, ssgiFBO);
    glGenTextures(1, &ssgiTexture);
    renderer_detail::setObjectLabel(GL_FRAMEBUFFER, ssgiFBO, "SSGIFBO");

    glBindTexture(GL_TEXTURE_2D, ssgiTexture);
    renderer_detail::setObjectLabel(GL_TEXTURE, ssgiTexture, "SSGITexture");
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, 1, 1, 0, GL_RGBA, GL_FLOAT, nullptr);

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, ssgiTexture, 0);
    glDrawBuffers(1, &ssaoDrawBuffer);

    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        return std::unexpected(make_error(ErrorCode::OpenGLError, "SSGI framebuffer is not complete"));
    }

    // Allocate the filtered SSGI output target.
    glGenFramebuffers(1, &ssgiBlurFBO);
    glBindFramebuffer(GL_FRAMEBUFFER, ssgiBlurFBO);
    glGenTextures(1, &ssgiBlurTexture);
    renderer_detail::setObjectLabel(GL_FRAMEBUFFER, ssgiBlurFBO, "SSGIBlurFBO");

    glBindTexture(GL_TEXTURE_2D, ssgiBlurTexture);
    renderer_detail::setObjectLabel(GL_TEXTURE, ssgiBlurTexture, "SSGIBlurTexture");
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, 1, 1, 0, GL_RGBA, GL_FLOAT, nullptr);

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, ssgiBlurTexture, 0);
    glDrawBuffers(1, &ssaoDrawBuffer);

    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        return std::unexpected(make_error(ErrorCode::OpenGLError, "SSGI blur framebuffer is not complete"));
    }

    // Allocate half-resolution raw and blurred screen-space reflection targets.
    glGenFramebuffers(1, &ssrFBO);
    glBindFramebuffer(GL_FRAMEBUFFER, ssrFBO);
    glGenTextures(1, &ssrTexture);
    renderer_detail::setObjectLabel(GL_FRAMEBUFFER, ssrFBO, "SSRFBO");

    glBindTexture(GL_TEXTURE_2D, ssrTexture);
    renderer_detail::setObjectLabel(GL_TEXTURE, ssrTexture, "SSRTexture");
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, 1, 1, 0, GL_RGBA, GL_FLOAT, nullptr);

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, ssrTexture, 0);
    glDrawBuffers(1, &ssaoDrawBuffer);

    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        return std::unexpected(make_error(ErrorCode::OpenGLError, "SSR framebuffer is not complete"));
    }

    glGenFramebuffers(1, &ssrBlurFBO);
    glBindFramebuffer(GL_FRAMEBUFFER, ssrBlurFBO);
    glGenTextures(1, &ssrBlurTexture);
    renderer_detail::setObjectLabel(GL_FRAMEBUFFER, ssrBlurFBO, "SSRBlurFBO");

    glBindTexture(GL_TEXTURE_2D, ssrBlurTexture);
    renderer_detail::setObjectLabel(GL_TEXTURE, ssrBlurTexture, "SSRBlurTexture");
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, 1, 1, 0, GL_RGBA, GL_FLOAT, nullptr);

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, ssrBlurTexture, 0);
    glDrawBuffers(1, &ssaoDrawBuffer);

    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        return std::unexpected(make_error(ErrorCode::OpenGLError, "SSR blur framebuffer is not complete"));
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

    resizeSSAOTargets(renderWidth, renderHeight);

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

    return {};
}

VoidResult Renderer::initPostProcessTargets() {
    // Allocate the scene color and depth targets used by post-processing.
    glGenFramebuffers(1, &sceneColorFBO);
    glGenTextures(1, &sceneColorTexture);
    glGenTextures(1, &sceneDepthTexture);

    glBindFramebuffer(GL_FRAMEBUFFER, sceneColorFBO);
    renderer_detail::setObjectLabel(GL_FRAMEBUFFER, sceneColorFBO, "SceneColorFBO");

    glBindTexture(GL_TEXTURE_2D, sceneColorTexture);
    renderer_detail::setObjectLabel(GL_TEXTURE, sceneColorTexture, "SceneColorTexture");
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, 1, 1, 0, GL_RGBA, GL_FLOAT, nullptr);

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, sceneColorTexture, 0);

    glBindTexture(GL_TEXTURE_2D, sceneDepthTexture);
    renderer_detail::setObjectLabel(GL_TEXTURE, sceneDepthTexture, "SceneDepthTexture");
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, 1, 1, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, sceneDepthTexture, 0);

    glGenFramebuffers(1, &heightFogFBO);
    glGenTextures(1, &heightFogTexture);
    glBindFramebuffer(GL_FRAMEBUFFER, heightFogFBO);
    renderer_detail::setObjectLabel(GL_FRAMEBUFFER, heightFogFBO, "HeightFogFBO");

    glBindTexture(GL_TEXTURE_2D, heightFogTexture);
    renderer_detail::setObjectLabel(GL_TEXTURE, heightFogTexture, "HeightFogTexture");
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, 1, 1, 0, GL_RGBA, GL_FLOAT, nullptr);

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, heightFogTexture, 0);

    glGenFramebuffers(1, &volumetricFogFBO);
    glGenTextures(1, &volumetricFogTexture);
    glBindFramebuffer(GL_FRAMEBUFFER, volumetricFogFBO);
    renderer_detail::setObjectLabel(GL_FRAMEBUFFER, volumetricFogFBO, "VolumetricFogFBO");

    glBindTexture(GL_TEXTURE_2D, volumetricFogTexture);
    renderer_detail::setObjectLabel(GL_TEXTURE, volumetricFogTexture, "VolumetricFogTexture");
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, 1, 1, 0, GL_RGBA, GL_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, volumetricFogTexture, 0);

    glGenFramebuffers(1, &volumetricCompositeFBO);
    glGenTextures(1, &volumetricCompositeTexture);
    glBindFramebuffer(GL_FRAMEBUFFER, volumetricCompositeFBO);
    renderer_detail::setObjectLabel(GL_FRAMEBUFFER, volumetricCompositeFBO, "VolumetricCompositeFBO");

    glBindTexture(GL_TEXTURE_2D, volumetricCompositeTexture);
    renderer_detail::setObjectLabel(GL_TEXTURE, volumetricCompositeTexture, "VolumetricCompositeTexture");
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, 1, 1, 0, GL_RGBA, GL_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, volumetricCompositeTexture, 0);

    glGenFramebuffers(1, &refractionFBO);
    glGenTextures(1, &refractionColorTexture);
    glGenTextures(1, &refractionDepthTexture);
    glBindFramebuffer(GL_FRAMEBUFFER, refractionFBO);
    renderer_detail::setObjectLabel(GL_FRAMEBUFFER, refractionFBO, "RefractionFBO");

    glBindTexture(GL_TEXTURE_2D, refractionColorTexture);
    renderer_detail::setObjectLabel(GL_TEXTURE, refractionColorTexture, "RefractionColorTexture");
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, 1, 1, 0, GL_RGBA, GL_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenerateMipmap(GL_TEXTURE_2D);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, refractionColorTexture, 0);

    glBindTexture(GL_TEXTURE_2D, refractionDepthTexture);
    renderer_detail::setObjectLabel(GL_TEXTURE, refractionDepthTexture, "RefractionDepthTexture");
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, 1, 1, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, refractionDepthTexture, 0);

    glGenFramebuffers(static_cast<GLsizei>(postProcessFBOs.size()), postProcessFBOs.data());
    glGenTextures(static_cast<GLsizei>(postProcessTextures.size()), postProcessTextures.data());

    // Create ping-pong targets for the ordered post-process chain.
    for (std::size_t i = 0; i < postProcessFBOs.size(); ++i) {
        glBindFramebuffer(GL_FRAMEBUFFER, postProcessFBOs[i]);
        glBindTexture(GL_TEXTURE_2D, postProcessTextures[i]);
        const std::string fboLabel = "PostProcessFBO_" + std::to_string(i);
        const std::string texLabel = "PostProcessTexture_" + std::to_string(i);
        renderer_detail::setObjectLabel(GL_FRAMEBUFFER, postProcessFBOs[i], fboLabel.c_str());
        renderer_detail::setObjectLabel(GL_TEXTURE, postProcessTextures[i], texLabel.c_str());
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, 1, 1, 0, GL_RGBA, GL_FLOAT, nullptr);

        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, postProcessTextures[i], 0);
    }

    glBindFramebuffer(GL_FRAMEBUFFER, 0);

    if (!resizePostProcessTargets(renderWidth, renderHeight)) {
        return std::unexpected(make_error(ErrorCode::OpenGLError, "Failed to create post-process targets"));
    }

    heightFogShader->use();
    heightFogShader->set("u_SceneColorTex", 0);
    heightFogShader->set("gNormalDepth", 1);

    toneMapShader->use();
    toneMapShader->set("u_InputTex", EngineConfig::post_process_input_texture_unit);

    initAutoExposure();

    return {};
}

void Renderer::shutdown() {
    // Custom passes may own GL resources, so release them even when the renderer
    // never finished initializing. onShutdown() is safe to call repeatedly.
    shutdownPostProcessPasses();
    shutdownAutoExposure();
    renderer_detail::clearDeformedShaderCache();
    TextureManager::get().shutdown();
    elapsedTime = 0.0;
    frameCount = 0;

    instanceGroups.clear();
    shadowGroups.clear();

    const bool hasContextForQueries = renderer_detail::hasActiveGLContext();
    profiler.shutdown(hasContextForQueries);

    const bool hasContext = hasContextForQueries;

    const auto deleteBuffer = [hasContext](GLuint& handle) {
        if (handle != 0) {
            if (hasContext && glDeleteBuffers != nullptr) {
                glDeleteBuffers(1, &handle);
            }

            handle = 0;
        }
    };

    const auto deleteTexture = [hasContext](GLuint& handle) {
        if (handle != 0) {
            if (hasContext && glDeleteTextures != nullptr) {
                glDeleteTextures(1, &handle);
            }

            handle = 0;
        }
    };

    const auto deleteFramebuffer = [hasContext](GLuint& handle) {
        if (handle != 0) {
            if (hasContext && glDeleteFramebuffers != nullptr) {
                glDeleteFramebuffers(1, &handle);
            }

            handle = 0;
        }
    };

    const auto deleteVertexArray = [hasContext](GLuint& handle) {
        if (handle != 0) {
            if (hasContext && glDeleteVertexArrays != nullptr) {
                glDeleteVertexArrays(1, &handle);
            }

            handle = 0;
        }
    };

    deleteBuffer(lightSSBO);
    deleteBuffer(instanceVBO);
    deleteTexture(brdfLUTTexture);

    deleteFramebuffer(prePassFBO);
    deleteFramebuffer(ssaoFBO);
    deleteFramebuffer(ssaoBlurFBO);
    deleteFramebuffer(ssgiRadianceFBO);
    deleteFramebuffer(ssgiFBO);
    deleteFramebuffer(ssgiBlurFBO);
    deleteFramebuffer(ssrFBO);
    deleteFramebuffer(ssrBlurFBO);
    deleteFramebuffer(sceneColorFBO);
    deleteFramebuffer(heightFogFBO);
    deleteFramebuffer(volumetricFogFBO);
    deleteFramebuffer(volumetricCompositeFBO);
    deleteFramebuffer(refractionFBO);

    for (GLuint& framebuffer : postProcessFBOs) {
        deleteFramebuffer(framebuffer);
    }

    deleteTexture(prePassTexture);
    deleteTexture(prePassRoughnessTexture);
    deleteTexture(prePassDepth);
    deleteTexture(ssaoTexture);
    deleteTexture(ssaoBlurTexture);
    deleteTexture(ssaoNoiseTexture);
    deleteTexture(ssgiRadianceTexture);
    deleteTexture(ssgiRadianceDepth);
    deleteTexture(ssgiTexture);
    deleteTexture(ssgiBlurTexture);
    deleteTexture(ssrTexture);
    deleteTexture(ssrBlurTexture);
    deleteTexture(sceneColorTexture);
    deleteTexture(sceneDepthTexture);
    deleteTexture(refractionColorTexture);
    deleteTexture(refractionDepthTexture);
    refractionTargetsReady = false;
    deleteTexture(heightFogTexture);
    deleteTexture(volumetricFogTexture);
    deleteTexture(volumetricCompositeTexture);

    for (GLuint& texture : postProcessTextures) {
        deleteTexture(texture);
    }

    ssaoWidth = ssaoHeight = 0;
    ssgiWidth = ssgiHeight = 0;
    ssrWidth = ssrHeight = 0;
    ssrFullResolutionTargets = false;
    postProcessWidth = postProcessHeight = 0;
    volumetricWidth = volumetricHeight = 0;
    postProcessTargetsReady = false;
    heightFogTargetsReady = false;
    volumetricFogTargetsReady = false;
    ssgiTargetsReady = false;
    ssrTargetsReady = false;
    sceneColorHistoryValid = false;

    deleteVertexArray(quadVAO);
    deleteBuffer(quadVBO);

    deleteFramebuffer(depthMapFBO);
    deleteFramebuffer(pointDepthFBO);

    deleteTexture(legacyDepthMapRaw);
    deleteTexture(legacyDepthMap);
    deleteTexture(depthMapRaw);
    deleteTexture(depthMap);
    deleteTexture(pointDepthMap);

    dirShadowRes = 0;
    dirShadowCascadeCount = 0;
    dirLightSpaceMatrices.fill(glm::mat4(1.0f));
    dirShadowCascadeSplits.fill(0.0f);
    dirShadowCascadeNear.fill(0.0f);
    dirShadowCascadeFar.fill(0.0f);
    dirShadowCascadeWidth.fill(0.0f);
    pointShadowRes = 0;
    pointShadowCount = 0;
    pointShadowCapacity = 0;
    maxArrayTextureLayers = 0;

    pointShadowCache.clear();
    scratchPointShadowCasters.clear();
    shadowInstanceData.clear();
    culledPointShadowGroups.clear();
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
    volumetricFogShader.reset();
    volumetricCompositeShader.reset();
    refractionShader.reset();
    toneMapShader.reset();
    // Custom passes were already shut down at the start of shutdown().

    skyboxMesh.reset();
    skyboxShader.reset();
    atmosphericSkyShader.reset();

    deleteVertexArray(particleVAO);
    deleteBuffer(particleQuadVBO);
    deleteBuffer(particleInstanceVBO);

    particleShader.reset();
    particleInstances.clear();

    ShaderManager::get().shutdown();
    activeScene = nullptr;
    framebufferWidth = 1;
    framebufferHeight = 1;
    renderWidth = 1;
    renderHeight = 1;
    renderScale = 1.0f;
    maxTextureSizeLimit = 0;
    initialized = false;
    renderer_detail::setRendererContextAlive(false);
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

} // namespace knot
