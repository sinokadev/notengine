#include <knot/post.h>

#include <glad/gl.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <knot/logger.h>
#include <knot/manager.h>
#include <knot/resources.h>

namespace knot {
namespace post {
namespace {

constexpr const char* bloomPassKey = "knot.post.bloom";
constexpr const char* fxaaPassKey = "knot.post.fxaa";
constexpr const char* smaaPassKey = "knot.post.smaa";
constexpr const char* godRaysPassKey = "knot.post.godrays";
constexpr const char* vignettePassKey = "knot.post.vignette";
constexpr const char* dofPassKey = "knot.post.dof";
constexpr const char* motionBlurPassKey = "knot.post.motionblur";
constexpr const char* lensFlarePassKey = "knot.post.lensflare";

constexpr int maxBloomMipLevels = 6;

float sanitizeNonNegative(float value, float fallback) {
    return std::isfinite(value) ? std::max(value, 0.0f) : fallback;
}

float sanitizeUnitRange(float value, float fallback) {
    return std::isfinite(value) ? std::clamp(value, 0.0f, 1.0f) : fallback;
}

BloomOptions sanitizeBloomOptions(const BloomOptions& options) {
    BloomOptions sanitized = options;
    sanitized.threshold = sanitizeNonNegative(options.threshold, 1.0f);
    sanitized.knee = sanitizeUnitRange(options.knee, 0.5f);
    sanitized.intensity = sanitizeUnitRange(options.intensity, 0.05f);
    sanitized.filterRadius = sanitizeNonNegative(options.filterRadius, 0.005f);
    sanitized.mipCount = std::clamp(options.mipCount, 1, maxBloomMipLevels);
    return sanitized;
}

FxaaOptions sanitizeFxaaOptions(const FxaaOptions& options) {
    FxaaOptions sanitized = options;
    sanitized.lumaThreshold = sanitizeNonNegative(options.lumaThreshold, 0.03125f);
    sanitized.relativeThreshold = sanitizeNonNegative(options.relativeThreshold, 0.0078125f);
    sanitized.edgeThreshold = sanitizeNonNegative(options.edgeThreshold, 8.0f);
    return sanitized;
}

SmaaOptions sanitizeSmaaOptions(const SmaaOptions& options) {
    SmaaOptions sanitized = options;
    sanitized.edgeThreshold = std::isfinite(options.edgeThreshold) && options.edgeThreshold > 0.0f ? options.edgeThreshold : 0.08f;
    sanitized.maxSearchSteps = std::clamp(options.maxSearchSteps, 1, 32);
    sanitized.localContrastAdaptation =
        std::isfinite(options.localContrastAdaptation) && options.localContrastAdaptation > 0.0f ? options.localContrastAdaptation : 2.0f;
    return sanitized;
}

GodRaysOptions sanitizeGodRaysOptions(const GodRaysOptions& options) {
    GodRaysOptions sanitized = options;
    sanitized.density = sanitizeNonNegative(options.density, 0.9f);
    sanitized.decay = sanitizeUnitRange(options.decay, 0.96f);
    sanitized.weight = sanitizeNonNegative(options.weight, 0.35f);
    sanitized.exposure = sanitizeNonNegative(options.exposure, 0.6f);
    sanitized.threshold = sanitizeNonNegative(options.threshold, 0.8f);
    return sanitized;
}

VignetteOptions sanitizeVignetteOptions(const VignetteOptions& options) {
    VignetteOptions sanitized = options;
    sanitized.intensity = sanitizeUnitRange(options.intensity, 1.0f);
    sanitized.radius = sanitizeNonNegative(options.radius, 0.75f);
    sanitized.softness = sanitizeNonNegative(options.softness, 0.45f);
    sanitized.color = glm::clamp(options.color, glm::vec3(0.0f), glm::vec3(1.0f));
    return sanitized;
}

DepthOfFieldOptions sanitizeDepthOfFieldOptions(const DepthOfFieldOptions& options) {
    DepthOfFieldOptions sanitized = options;
    sanitized.autoFocusSpeed = std::isfinite(options.autoFocusSpeed) && options.autoFocusSpeed > 0.0f ? options.autoFocusSpeed : 6.0f;
    sanitized.focusDistance = std::isfinite(options.focusDistance) && options.focusDistance > 0.0f ? options.focusDistance : 12.0f;
    sanitized.focusRange = std::isfinite(options.focusRange) && options.focusRange > 0.0f ? options.focusRange : 8.0f;
    sanitized.maxBlur = sanitizeNonNegative(options.maxBlur, 6.0f);
    return sanitized;
}

MotionBlurOptions sanitizeMotionBlurOptions(const MotionBlurOptions& options) {
    MotionBlurOptions sanitized = options;
    sanitized.strength = sanitizeNonNegative(options.strength, 0.6f);
    sanitized.samples = std::clamp(options.samples, 4, 24);
    return sanitized;
}

LensFlareOptions sanitizeLensFlareOptions(const LensFlareOptions& options) {
    LensFlareOptions sanitized = options;
    sanitized.intensity = sanitizeNonNegative(options.intensity, 0.25f);
    sanitized.threshold = sanitizeNonNegative(options.threshold, 1.4f);
    sanitized.ghosts = std::clamp(options.ghosts, 1, 8);
    sanitized.ghostDispersal = std::isfinite(options.ghostDispersal) ? options.ghostDispersal : 0.35f;
    sanitized.haloWidth = sanitizeNonNegative(options.haloWidth, 0.45f);
    return sanitized;
}

Result<std::shared_ptr<Shader>> loadInternalShader(const char* fragmentPath, const char* name) {
    auto source = std::make_shared<ShaderSource>(getEngineRoot() + "shaders/postprocess.vert", getEngineRoot() + fragmentPath);
    return ShaderManager::get().createInternalShader(source, name);
}

template <typename PassType, typename OptionsType> VoidResult enablePass(const char* key, const OptionsType& options, PostProcessStage stage) {
    Renderer& renderer = Renderer::get();
    if (IPostProcessPass* existing = renderer.findPostProcessPass(key)) {
        if (auto* typedPass = dynamic_cast<PassType*>(existing)) {
            typedPass->setOptions(options);
            return {};
        }
        auto removeResult = renderer.removePostProcessPass(existing);
        if (!removeResult) {
            return removeResult;
        }
    }

    return renderer.addPostProcessPass(std::make_unique<PassType>(options), stage, key);
}

template <typename PassType> VoidResult disablePass(const char* key) {
    Renderer& renderer = Renderer::get();
    IPostProcessPass* existing = renderer.findPostProcessPass(key);
    if (!existing || !dynamic_cast<PassType*>(existing)) {
        return std::unexpected(make_error(ErrorCode::NotFound, "Post-process pass is not registered"));
    }
    return renderer.removePostProcessPass(existing);
}

class FxaaPass final : public IPostProcessPass {
public:
    explicit FxaaPass(const FxaaOptions& options = {}) : options(sanitizeFxaaOptions(options)) {
    }

    void setOptions(const FxaaOptions& newOptions) {
        options = sanitizeFxaaOptions(newOptions);
    }

    void onShutdown() override {
        shader.reset();
        loadError.reset();
    }

    VoidResult execute(const PostProcessContext& ctx) override {
        auto ready = ensureShader();
        if (!ready) {
            return ready;
        }
        if (!ctx.inputColorTex || !ctx.drawFullscreenQuad) {
            return {};
        }

        shader->use();
        shader->set("u_InputTex", 0);
        shader->set("u_TexelSize", ctx.texelSize);
        shader->set("u_LumaThreshold", options.lumaThreshold);
        shader->set("u_RelativeThreshold", options.relativeThreshold);
        shader->set("u_EdgeThreshold", options.edgeThreshold);

        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, ctx.inputColorTex);
        ctx.drawFullscreenQuad();
        return {};
    }

private:
    VoidResult ensureShader() {
        if (shader) {
            return {};
        }
        if (loadError) {
            return std::unexpected(*loadError);
        }
        auto result = loadInternalShader("shaders/post/fxaa.frag", "internal.post.fxaa");
        if (!result || !*result || !(*result)->isValid()) {
            loadError = result ? make_error(ErrorCode::ShaderCompileFailed, "Failed to initialize FXAA shader") : result.error();
            return std::unexpected(*loadError);
        }
        shader = std::move(*result);
        return {};
    }

    FxaaOptions options;
    std::shared_ptr<Shader> shader;
    std::optional<Error> loadError;
};

class SmaaPass final : public IPostProcessPass {
public:
    explicit SmaaPass(const SmaaOptions& options = {}) : options(sanitizeSmaaOptions(options)) {
    }

    void setOptions(const SmaaOptions& newOptions) {
        options = sanitizeSmaaOptions(newOptions);
    }

    void onShutdown() override {
        shader.reset();
        loadError.reset();
    }

    VoidResult execute(const PostProcessContext& ctx) override {
        auto ready = ensureShader();
        if (!ready) {
            return ready;
        }
        if (!ctx.inputColorTex || !ctx.drawFullscreenQuad) {
            return {};
        }

        shader->use();
        shader->set("u_InputTex", 0);
        shader->set("u_TexelSize", ctx.texelSize);
        shader->set("u_EdgeThreshold", options.edgeThreshold);
        shader->set("u_MaxSearchSteps", static_cast<float>(options.maxSearchSteps));
        shader->set("u_LocalContrastAdaptation", options.localContrastAdaptation);

        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, ctx.inputColorTex);
        ctx.drawFullscreenQuad();
        return {};
    }

private:
    VoidResult ensureShader() {
        if (shader) {
            return {};
        }
        if (loadError) {
            return std::unexpected(*loadError);
        }
        auto result = loadInternalShader("shaders/post/smaa.frag", "internal.post.smaa");
        if (!result || !*result || !(*result)->isValid()) {
            loadError = result ? make_error(ErrorCode::ShaderCompileFailed, "Failed to initialize SMAA shader") : result.error();
            return std::unexpected(*loadError);
        }
        shader = std::move(*result);
        return {};
    }

    SmaaOptions options;
    std::shared_ptr<Shader> shader;
    std::optional<Error> loadError;
};

class GodRaysPass final : public IPostProcessPass {
public:
    explicit GodRaysPass(const GodRaysOptions& options = {}) : options(sanitizeGodRaysOptions(options)) {
    }

    void setOptions(const GodRaysOptions& newOptions) {
        options = sanitizeGodRaysOptions(newOptions);
    }

    void onShutdown() override {
        shader.reset();
        loadError.reset();
    }

    VoidResult execute(const PostProcessContext& ctx) override {
        auto ready = ensureShader();
        if (!ready) {
            return ready;
        }
        if (!ctx.inputColorTex || !ctx.sceneDepthTex || !ctx.drawFullscreenQuad) {
            return {};
        }

        glm::vec3 sunDirection = ctx.sunDirection;
        if (glm::length(sunDirection) <= 0.0001f) {
            sunDirection = glm::vec3(0.0f, 1.0f, 0.0f);
        }
        sunDirection = glm::normalize(sunDirection);

        glm::vec3 cameraForward = -glm::vec3(ctx.viewMatrix[0][2], ctx.viewMatrix[1][2], ctx.viewMatrix[2][2]);
        if (glm::length(cameraForward) <= 0.0001f) {
            cameraForward = glm::vec3(0.0f, 0.0f, -1.0f);
        }
        cameraForward = glm::normalize(cameraForward);

        const float facing = glm::dot(cameraForward, sunDirection);
        const glm::vec4 clip =
            ctx.projectionMatrix * ctx.viewMatrix * glm::vec4(ctx.cameraPosition + sunDirection * std::max(ctx.farPlane, 1.0f), 1.0f);

        glm::vec2 sunScreenPos(0.5f, 0.5f);
        float visibility = 0.0f;
        // Suppress screen-space god rays when experimental volumetric fog is active to avoid overlapping shafts.
        if (!runtime_settings.volumetric_fog && clip.w > 0.0001f) {
            const glm::vec3 ndc = glm::vec3(clip) / clip.w;
            sunScreenPos = glm::vec2(ndc.x * 0.5f + 0.5f, ndc.y * 0.5f + 0.5f);
            const float edge = std::max(std::abs(ndc.x), std::abs(ndc.y));
            const float edgeFade = 1.0f - glm::smoothstep(1.0f, 1.35f, edge);
            const float facingFade = glm::smoothstep(0.0f, 0.25f, facing);
            visibility = edgeFade * facingFade;
        }

        shader->use();
        shader->set("u_InputTex", 0);
        shader->set("u_DepthTex", 1);
        shader->set("u_SunScreenPos", sunScreenPos);
        shader->set("u_SunColor", ctx.sunColor);
        shader->set("u_SunVisibility", visibility);
        shader->set("u_Density", options.density);
        shader->set("u_Decay", options.decay);
        shader->set("u_Weight", options.weight);
        shader->set("u_Exposure", options.exposure);
        shader->set("u_Threshold", options.threshold);

        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, ctx.inputColorTex);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, ctx.sceneDepthTex);
        glActiveTexture(GL_TEXTURE0);
        ctx.drawFullscreenQuad();
        return {};
    }

private:
    VoidResult ensureShader() {
        if (shader) {
            return {};
        }
        if (loadError) {
            return std::unexpected(*loadError);
        }
        auto result = loadInternalShader("shaders/post/godrays.frag", "internal.post.godrays");
        if (!result || !*result || !(*result)->isValid()) {
            loadError = result ? make_error(ErrorCode::ShaderCompileFailed, "Failed to initialize god rays shader") : result.error();
            return std::unexpected(*loadError);
        }
        shader = std::move(*result);
        return {};
    }

    GodRaysOptions options;
    std::shared_ptr<Shader> shader;
    std::optional<Error> loadError;
};

class VignettePass final : public IPostProcessPass {
public:
    explicit VignettePass(const VignetteOptions& options = {}) : options(sanitizeVignetteOptions(options)) {
    }

    void setOptions(const VignetteOptions& newOptions) {
        options = sanitizeVignetteOptions(newOptions);
    }

    void onShutdown() override {
        shader.reset();
        loadError.reset();
    }

    VoidResult execute(const PostProcessContext& ctx) override {
        auto ready = ensureShader();
        if (!ready) {
            return ready;
        }
        if (!ctx.inputColorTex || !ctx.drawFullscreenQuad) {
            return {};
        }

        const float aspectRatio = ctx.resolution.y > 0 ? static_cast<float>(ctx.resolution.x) / static_cast<float>(ctx.resolution.y) : 1.0f;

        shader->use();
        shader->set("u_InputTex", 0);
        shader->set("u_Intensity", options.intensity);
        shader->set("u_Radius", options.radius);
        shader->set("u_Softness", options.softness);
        shader->set("u_Color", options.color);
        shader->set("u_AspectRatio", aspectRatio);

        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, ctx.inputColorTex);
        ctx.drawFullscreenQuad();
        return {};
    }

private:
    VoidResult ensureShader() {
        if (shader) {
            return {};
        }
        if (loadError) {
            return std::unexpected(*loadError);
        }
        auto result = loadInternalShader("shaders/post/vignette.frag", "internal.post.vignette");
        if (!result || !*result || !(*result)->isValid()) {
            loadError = result ? make_error(ErrorCode::ShaderCompileFailed, "Failed to initialize vignette shader") : result.error();
            return std::unexpected(*loadError);
        }
        shader = std::move(*result);
        return {};
    }

    VignetteOptions options;
    std::shared_ptr<Shader> shader;
    std::optional<Error> loadError;
};

} // namespace

struct BloomPass::Impl {
    struct Mip {
        GLuint fbo = 0;
        GLuint texture = 0;
        glm::ivec2 size{0, 0};
    };

    BloomOptions options;
    std::vector<Mip> mips;
    std::shared_ptr<Shader> extractShader;
    std::shared_ptr<Shader> downsampleShader;
    std::shared_ptr<Shader> upsampleShader;
    std::shared_ptr<Shader> compositeShader;
    std::shared_ptr<Shader> copyShader;
    int width = 0;
    int height = 0;
    bool shadersReady = false;
    std::optional<Error> shaderLoadError;
    bool targetsDirty = true;

    void destroyTargets() {
        const bool hasContext = glfwGetCurrentContext() != nullptr;
        for (const Mip& mip : mips) {
            if (hasContext) {
                if (mip.fbo != 0) {
                    glDeleteFramebuffers(1, &mip.fbo);
                }
                if (mip.texture != 0) {
                    glDeleteTextures(1, &mip.texture);
                }
            }
        }
        mips.clear();
        targetsDirty = true;
    }

    VoidResult ensureShaders() {
        if (shadersReady) {
            return {};
        }
        if (shaderLoadError) {
            return std::unexpected(*shaderLoadError);
        }

        auto loadInto = [this](std::shared_ptr<Shader>& target, const char* path, const char* name) -> VoidResult {
            auto result = loadInternalShader(path, name);
            if (!result || !*result || !(*result)->isValid()) {
                shaderLoadError =
                    result ? make_error(ErrorCode::ShaderCompileFailed, std::string("Failed to initialize shader: ") + name) : result.error();
                return std::unexpected(*shaderLoadError);
            }
            target = std::move(*result);
            return {};
        };

        if (auto r = loadInto(extractShader, "shaders/bloom_extract.frag", "internal.post.bloomExtract"); !r)
            return r;
        if (auto r = loadInto(downsampleShader, "shaders/bloom_downsample.frag", "internal.post.bloomDownsample"); !r)
            return r;
        if (auto r = loadInto(upsampleShader, "shaders/bloom_upsample.frag", "internal.post.bloomUpsample"); !r)
            return r;
        if (auto r = loadInto(compositeShader, "shaders/bloom_composite.frag", "internal.post.bloomComposite"); !r)
            return r;
        if (auto r = loadInto(copyShader, "shaders/postprocess_passthrough.frag", "internal.post.copy"); !r)
            return r;

        shadersReady = true;
        return {};
    }

    void rebuildTargets(int targetWidth, int targetHeight) {
        destroyTargets();
        width = targetWidth;
        height = targetHeight;

        if (targetWidth <= 0 || targetHeight <= 0) {
            return;
        }

        GLint previousDrawFramebuffer = 0;
        GLint previousReadFramebuffer = 0;
        GLint previousActiveTexture = GL_TEXTURE0;
        GLint previousTexture = 0;
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &previousDrawFramebuffer);
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &previousReadFramebuffer);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &previousActiveTexture);
        glActiveTexture(GL_TEXTURE0);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &previousTexture);

        mips.reserve(static_cast<std::size_t>(options.mipCount));
        int mipWidth = targetWidth / 2;
        int mipHeight = targetHeight / 2;
        for (int level = 0; level < options.mipCount && mipWidth >= 8 && mipHeight >= 8; ++level) {
            Mip mip;
            glGenFramebuffers(1, &mip.fbo);
            glGenTextures(1, &mip.texture);

            glBindTexture(GL_TEXTURE_2D, mip.texture);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_R11F_G11F_B10F, mipWidth, mipHeight, 0, GL_RGB, GL_FLOAT, nullptr);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

            glBindFramebuffer(GL_FRAMEBUFFER, mip.fbo);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, mip.texture, 0);
            if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
                log::renderer("Post").error("Bloom mip-chain framebuffer is incomplete at " + std::to_string(targetWidth) + "x" +
                                            std::to_string(targetHeight) + ".");
                glDeleteFramebuffers(1, &mip.fbo);
                glDeleteTextures(1, &mip.texture);
                break;
            }

            mip.size = glm::ivec2(mipWidth, mipHeight);
            mips.push_back(mip);

            mipWidth /= 2;
            mipHeight /= 2;
        }

        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(previousDrawFramebuffer));
        glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(previousReadFramebuffer));
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(previousTexture));
        glActiveTexture(static_cast<GLenum>(previousActiveTexture));

        targetsDirty = false;
    }

    void copyInputToTarget(const PostProcessContext& ctx) {
        if (!copyShader || !copyShader->isValid() || !ctx.drawFullscreenQuad) {
            return;
        }
        glDisable(GL_BLEND);
        copyShader->use();
        copyShader->set("u_InputTex", 0);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, ctx.inputColorTex);
        ctx.drawFullscreenQuad();
    }
};

BloomPass::BloomPass(const BloomOptions& options) : impl(std::make_unique<Impl>()) {
    impl->options = sanitizeBloomOptions(options);
}

BloomPass::~BloomPass() = default;

void BloomPass::onResize(int width, int height) {
    if (width <= 0 || height <= 0) {
        return;
    }
    (void)impl->ensureShaders();
    impl->rebuildTargets(width, height);
}

void BloomPass::onShutdown() {
    if (!impl) {
        return;
    }
    impl->destroyTargets();
    impl->extractShader.reset();
    impl->downsampleShader.reset();
    impl->upsampleShader.reset();
    impl->compositeShader.reset();
    impl->copyShader.reset();
    impl->shadersReady = false;
    impl->shaderLoadError.reset();
    impl->width = 0;
    impl->height = 0;
}

VoidResult BloomPass::execute(const PostProcessContext& ctx) {
    if (!impl || !ctx.inputColorTex || !ctx.drawFullscreenQuad || ctx.resolution.x <= 0 || ctx.resolution.y <= 0) {
        return {};
    }

    if (auto ready = impl->ensureShaders(); !ready) {
        return ready;
    }
    if (impl->width != ctx.resolution.x || impl->height != ctx.resolution.y) {
        impl->width = ctx.resolution.x;
        impl->height = ctx.resolution.y;
        impl->targetsDirty = true;
    }
    if (impl->targetsDirty || impl->mips.empty()) {
        impl->rebuildTargets(impl->width, impl->height);
    }

    if (impl->mips.empty()) {
        impl->copyInputToTarget(ctx);
        return {};
    }

    GLint previousActiveTexture = GL_TEXTURE0;
    GLint previousTexture0 = 0;
    GLint previousTexture1 = 0;
    GLint previousBlendSrcRgb = GL_ONE;
    GLint previousBlendDstRgb = GL_ZERO;
    GLint previousBlendSrcAlpha = GL_ONE;
    GLint previousBlendDstAlpha = GL_ZERO;
    GLint previousBlendEqRgb = GL_FUNC_ADD;
    GLint previousBlendEqAlpha = GL_FUNC_ADD;
    const GLboolean blendEnabled = glIsEnabled(GL_BLEND);

    glGetIntegerv(GL_ACTIVE_TEXTURE, &previousActiveTexture);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &previousTexture0);
    glActiveTexture(GL_TEXTURE1);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &previousTexture1);
    glGetIntegerv(GL_BLEND_SRC_RGB, &previousBlendSrcRgb);
    glGetIntegerv(GL_BLEND_DST_RGB, &previousBlendDstRgb);
    glGetIntegerv(GL_BLEND_SRC_ALPHA, &previousBlendSrcAlpha);
    glGetIntegerv(GL_BLEND_DST_ALPHA, &previousBlendDstAlpha);
    glGetIntegerv(GL_BLEND_EQUATION_RGB, &previousBlendEqRgb);
    glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &previousBlendEqAlpha);

    const float aspectRatio = ctx.resolution.y > 0 ? static_cast<float>(ctx.resolution.x) / static_cast<float>(ctx.resolution.y) : 1.0f;

    // 1. Prefilter / extract highlights into mip 0 with soft-knee and Karis averaging.
    glDisable(GL_BLEND);
    glBindFramebuffer(GL_FRAMEBUFFER, impl->mips[0].fbo);
    glViewport(0, 0, impl->mips[0].size.x, impl->mips[0].size.y);
    impl->extractShader->use();
    impl->extractShader->set("u_InputTex", 0);
    impl->extractShader->set("u_TexelSize", ctx.texelSize);
    impl->extractShader->set("u_Threshold", impl->options.threshold);
    impl->extractShader->set("u_SoftKnee", impl->options.knee);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, ctx.inputColorTex);
    ctx.drawFullscreenQuad();

    // 2. 13-tap downsampling chain.
    impl->downsampleShader->use();
    impl->downsampleShader->set("u_InputTex", 0);
    for (std::size_t i = 1; i < impl->mips.size(); ++i) {
        const Impl::Mip& source = impl->mips[i - 1];
        const Impl::Mip& target = impl->mips[i];
        glBindFramebuffer(GL_FRAMEBUFFER, target.fbo);
        glViewport(0, 0, target.size.x, target.size.y);
        impl->downsampleShader->set("u_SrcResolution", glm::vec2(static_cast<float>(source.size.x), static_cast<float>(source.size.y)));
        impl->downsampleShader->set("u_UseKarisAverage", i == 1);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, source.texture);
        ctx.drawFullscreenQuad();
    }

    // 3. 3x3 tent upsampling chain with additive accumulation.
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    glBlendEquation(GL_FUNC_ADD);
    impl->upsampleShader->use();
    impl->upsampleShader->set("u_InputTex", 0);
    impl->upsampleShader->set("u_FilterRadius", impl->options.filterRadius);
    impl->upsampleShader->set("u_AspectRatio", aspectRatio);
    for (std::size_t i = impl->mips.size() - 1; i > 0; --i) {
        const Impl::Mip& source = impl->mips[i];
        const Impl::Mip& target = impl->mips[i - 1];
        glBindFramebuffer(GL_FRAMEBUFFER, target.fbo);
        glViewport(0, 0, target.size.x, target.size.y);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, source.texture);
        ctx.drawFullscreenQuad();
    }

    // 4. Composite the accumulated mip 0 bloom onto the linear HDR scene color.
    glDisable(GL_BLEND);
    glBindFramebuffer(GL_FRAMEBUFFER, ctx.targetFBO);
    glViewport(0, 0, ctx.resolution.x, ctx.resolution.y);
    impl->compositeShader->use();
    impl->compositeShader->set("u_InputTex", 0);
    impl->compositeShader->set("u_SceneColorTex", 1);
    impl->compositeShader->set("u_BloomIntensity", impl->options.intensity);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, impl->mips[0].texture);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, ctx.inputColorTex);
    ctx.drawFullscreenQuad();

    if (blendEnabled) {
        glEnable(GL_BLEND);
    } else {
        glDisable(GL_BLEND);
    }
    glBlendFuncSeparate(static_cast<GLenum>(previousBlendSrcRgb), static_cast<GLenum>(previousBlendDstRgb),
                        static_cast<GLenum>(previousBlendSrcAlpha), static_cast<GLenum>(previousBlendDstAlpha));
    glBlendEquationSeparate(static_cast<GLenum>(previousBlendEqRgb), static_cast<GLenum>(previousBlendEqAlpha));

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(previousTexture0));
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(previousTexture1));
    glActiveTexture(static_cast<GLenum>(previousActiveTexture));
    return {};
}

void BloomPass::setOptions(const BloomOptions& options) {
    if (!impl) {
        return;
    }
    BloomOptions sanitized = sanitizeBloomOptions(options);
    if (sanitized.mipCount != impl->options.mipCount) {
        impl->targetsDirty = true;
    }
    impl->options = sanitized;
}

const BloomOptions& BloomPass::getOptions() const {
    return impl->options;
}

class DepthOfFieldPass final : public IPostProcessPass {
public:
    explicit DepthOfFieldPass(const DepthOfFieldOptions& options = {})
        : options(sanitizeDepthOfFieldOptions(options)), currentFocusDistance(this->options.focusDistance) {
    }

    void setOptions(const DepthOfFieldOptions& newOptions) {
        options = sanitizeDepthOfFieldOptions(newOptions);
        if (!options.autoFocus) {
            currentFocusDistance = options.focusDistance;
        }
    }

    void onShutdown() override {
        for (DepthReadSlot& slot : depthReadSlots) {
            if (slot.fence != nullptr) {
                glDeleteSync(slot.fence);
                slot.fence = nullptr;
            }
            if (slot.pbo != 0) {
                glDeleteBuffers(1, &slot.pbo);
                slot.pbo = 0;
            }
            slot.pending = false;
        }
        depthReadWriteIndex = 0;
        hasDepthReadHistory = false;
        if (depthReadFBO != 0) {
            glDeleteFramebuffers(1, &depthReadFBO);
            depthReadFBO = 0;
        }
        shader.reset();
        loadError.reset();
    }

    VoidResult execute(const PostProcessContext& ctx) override {
        auto ready = ensureShader();
        if (!ready) {
            return ready;
        }
        if (!ctx.inputColorTex || !ctx.sceneDepthTex || !ctx.drawFullscreenQuad) {
            return {};
        }

        const bool orthographic = std::abs(ctx.projectionMatrix[3][3]) > 0.5f;
        float nearPlane = 0.1f;
        if (orthographic) {
            if (std::abs(ctx.projectionMatrix[2][2]) > 1e-6f) {
                nearPlane = (ctx.projectionMatrix[3][2] + 1.0f) / ctx.projectionMatrix[2][2];
            }
        } else {
            const float denom = ctx.projectionMatrix[2][2] - 1.0f;
            if (std::abs(denom) > 1e-6f) {
                nearPlane = ctx.projectionMatrix[3][2] / denom;
            }
        }
        nearPlane = std::max(nearPlane, 0.001f);
        const float farPlane = std::max(ctx.farPlane, nearPlane + 0.1f);

        float activeFocusDistance = options.focusDistance;
        if (options.autoFocus) {
            if (depthReadFBO == 0) {
                glGenFramebuffers(1, &depthReadFBO);
            }
            if (depthReadSlots[0].pbo == 0) {
                for (DepthReadSlot& slot : depthReadSlots) {
                    glGenBuffers(1, &slot.pbo);
                    glBindBuffer(GL_PIXEL_PACK_BUFFER, slot.pbo);
                    const float initialDepth = 1.0f;
                    glBufferData(GL_PIXEL_PACK_BUFFER, static_cast<GLsizeiptr>(sizeof(float)), &initialDepth, GL_STREAM_READ);
                    slot.fence = nullptr;
                    slot.pending = false;
                }
                glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
            }

            // 1. Poll any previously completed async PBO readbacks (non-blocking, timeout = 0).
            GLuint latestSignaledPbo = 0;
            for (std::size_t i = 0; i < depthReadSlots.size(); ++i) {
                DepthReadSlot& slot = depthReadSlots[(depthReadWriteIndex + i) % depthReadSlots.size()];
                if (!slot.pending || slot.fence == nullptr || slot.pbo == 0) {
                    continue;
                }
                const GLenum waitResult = glClientWaitSync(slot.fence, 0, 0);
                if (waitResult == GL_ALREADY_SIGNALED || waitResult == GL_CONDITION_SATISFIED) {
                    latestSignaledPbo = slot.pbo;
                    glDeleteSync(slot.fence);
                    slot.fence = nullptr;
                    slot.pending = false;
                } else if (waitResult == GL_WAIT_FAILED) {
                    glDeleteSync(slot.fence);
                    slot.fence = nullptr;
                    slot.pending = false;
                }
            }

            if (latestSignaledPbo != 0) {
                float centerRawDepth = 1.0f;
                glBindBuffer(GL_PIXEL_PACK_BUFFER, latestSignaledPbo);
                glGetBufferSubData(GL_PIXEL_PACK_BUFFER, 0, static_cast<GLsizeiptr>(sizeof(float)), &centerRawDepth);
                glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);

                float targetFocus = farPlane;
                if (centerRawDepth < 0.9999f) {
                    if (orthographic) {
                        targetFocus = nearPlane + (farPlane - nearPlane) * centerRawDepth;
                    } else {
                        const float z = centerRawDepth * 2.0f - 1.0f;
                        targetFocus = (2.0f * nearPlane * farPlane) / std::max(farPlane + nearPlane - z * (farPlane - nearPlane), 1e-5f);
                    }
                }
                targetFocus = std::clamp(targetFocus, nearPlane, farPlane);

                const float dt = std::clamp(ctx.deltaTime, 0.0f, 0.1f);
                const float blend = (hasDepthReadHistory && dt > 0.0f) ? (1.0f - std::exp(-options.autoFocusSpeed * dt)) : 1.0f;
                currentFocusDistance = glm::mix(currentFocusDistance, targetFocus, blend);
                hasDepthReadHistory = true;
            }

            // 2. Issue non-blocking async 1x1 depth readback into the next PBO ring slot.
            DepthReadSlot& writeSlot = depthReadSlots[depthReadWriteIndex % depthReadSlots.size()];
            if (writeSlot.pbo != 0) {
                if (writeSlot.fence != nullptr) {
                    glDeleteSync(writeSlot.fence);
                    writeSlot.fence = nullptr;
                    writeSlot.pending = false;
                }
                GLint prevRead = 0;
                GLint prevPackBuffer = 0;
                glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &prevRead);
                glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &prevPackBuffer);

                glBindFramebuffer(GL_READ_FRAMEBUFFER, depthReadFBO);
                glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, ctx.sceneDepthTex, 0);
                glBindBuffer(GL_PIXEL_PACK_BUFFER, writeSlot.pbo);
                glReadPixels(std::max(ctx.resolution.x / 2, 0), std::max(ctx.resolution.y / 2, 0), 1, 1, GL_DEPTH_COMPONENT, GL_FLOAT, nullptr);
                writeSlot.fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
                writeSlot.pending = (writeSlot.fence != nullptr);

                glBindBuffer(GL_PIXEL_PACK_BUFFER, static_cast<GLuint>(prevPackBuffer));
                glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(prevRead));
                depthReadWriteIndex = (depthReadWriteIndex + 1) % depthReadSlots.size();
            }

            activeFocusDistance = currentFocusDistance;
        }

        shader->use();
        shader->set("u_InputTex", 0);
        shader->set("u_DepthTex", 1);
        shader->set("u_TexelSize", ctx.texelSize);
        shader->set("u_NearPlane", nearPlane);
        shader->set("u_FarPlane", farPlane);
        shader->set("u_Orthographic", orthographic);
        shader->set("u_FocusDistance", activeFocusDistance);
        shader->set("u_FocusRange", options.focusRange);
        shader->set("u_MaxBlur", options.maxBlur);

        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, ctx.inputColorTex);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, ctx.sceneDepthTex);
        glActiveTexture(GL_TEXTURE0);
        ctx.drawFullscreenQuad();
        return {};
    }

private:
    VoidResult ensureShader() {
        if (shader && shader->isValid()) {
            return {};
        }
        if (loadError) {
            return std::unexpected(*loadError);
        }
        auto loaded = loadInternalShader("shaders/post/dof.frag", "internal.post.dof");
        if (!loaded) {
            loadError = loaded.error();
            return std::unexpected(*loadError);
        }
        shader = *loaded;
        return {};
    }

    struct DepthReadSlot {
        GLuint pbo = 0;
        GLsync fence = nullptr;
        bool pending = false;
    };

    DepthOfFieldOptions options;
    float currentFocusDistance = 12.0f;
    GLuint depthReadFBO = 0;
    std::array<DepthReadSlot, 3> depthReadSlots{};
    std::size_t depthReadWriteIndex = 0;
    bool hasDepthReadHistory = false;
    std::shared_ptr<Shader> shader;
    std::optional<Error> loadError;
};

class MotionBlurPass final : public IPostProcessPass {
public:
    explicit MotionBlurPass(const MotionBlurOptions& options = {}) : options(sanitizeMotionBlurOptions(options)) {
    }

    void setOptions(const MotionBlurOptions& newOptions) {
        options = sanitizeMotionBlurOptions(newOptions);
    }

    void onShutdown() override {
        shader.reset();
        loadError.reset();
        hasPrevViewProjection = false;
    }

    VoidResult execute(const PostProcessContext& ctx) override {
        auto ready = ensureShader();
        if (!ready) {
            return ready;
        }
        if (!ctx.inputColorTex || !ctx.sceneDepthTex || !ctx.drawFullscreenQuad) {
            return {};
        }

        const glm::mat4 currentVP = ctx.projectionMatrix * ctx.viewMatrix;
        if (!hasPrevViewProjection) {
            prevViewProjection = currentVP;
            hasPrevViewProjection = true;
        }

        shader->use();
        shader->set("u_InputTex", 0);
        shader->set("u_DepthTex", 1);
        shader->set("u_InvViewProjection", glm::inverse(currentVP));
        shader->set("u_PrevViewProjection", prevViewProjection);
        shader->set("u_Strength", options.strength);
        shader->set("u_Samples", options.samples);

        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, ctx.inputColorTex);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, ctx.sceneDepthTex);
        glActiveTexture(GL_TEXTURE0);
        ctx.drawFullscreenQuad();

        prevViewProjection = currentVP;
        return {};
    }

private:
    VoidResult ensureShader() {
        if (shader && shader->isValid()) {
            return {};
        }
        if (loadError) {
            return std::unexpected(*loadError);
        }
        auto loaded = loadInternalShader("shaders/post/motion_blur.frag", "internal.post.motionblur");
        if (!loaded) {
            loadError = loaded.error();
            return std::unexpected(*loadError);
        }
        shader = *loaded;
        return {};
    }

    MotionBlurOptions options;
    glm::mat4 prevViewProjection{1.0f};
    bool hasPrevViewProjection = false;
    std::shared_ptr<Shader> shader;
    std::optional<Error> loadError;
};

class LensFlarePass final : public IPostProcessPass {
public:
    explicit LensFlarePass(const LensFlareOptions& options = {}) : options(sanitizeLensFlareOptions(options)) {
    }

    void setOptions(const LensFlareOptions& newOptions) {
        options = sanitizeLensFlareOptions(newOptions);
    }

    void onShutdown() override {
        shader.reset();
        loadError.reset();
    }

    VoidResult execute(const PostProcessContext& ctx) override {
        auto ready = ensureShader();
        if (!ready) {
            return ready;
        }
        if (!ctx.inputColorTex || !ctx.drawFullscreenQuad) {
            return {};
        }

        shader->use();
        shader->set("u_InputTex", 0);
        shader->set("u_TexelSize", ctx.texelSize);
        shader->set("u_Intensity", options.intensity);
        shader->set("u_Threshold", options.threshold);
        shader->set("u_Ghosts", options.ghosts);
        shader->set("u_GhostDispersal", options.ghostDispersal);
        shader->set("u_HaloWidth", options.haloWidth);

        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, ctx.inputColorTex);
        ctx.drawFullscreenQuad();
        return {};
    }

private:
    VoidResult ensureShader() {
        if (shader && shader->isValid()) {
            return {};
        }
        if (loadError) {
            return std::unexpected(*loadError);
        }
        auto loaded = loadInternalShader("shaders/post/lens_flare.frag", "internal.post.lensflare");
        if (!loaded) {
            loadError = loaded.error();
            return std::unexpected(*loadError);
        }
        shader = *loaded;
        return {};
    }

    LensFlareOptions options;
    std::shared_ptr<Shader> shader;
    std::optional<Error> loadError;
};

VoidResult enableDepthOfField(const DepthOfFieldOptions& options) {
    return enablePass<DepthOfFieldPass>(dofPassKey, options, PostProcessStage::PreTonemap);
}

VoidResult disableDepthOfField() {
    return disablePass<DepthOfFieldPass>(dofPassKey);
}

VoidResult enableMotionBlur(const MotionBlurOptions& options) {
    return enablePass<MotionBlurPass>(motionBlurPassKey, options, PostProcessStage::PreTonemap);
}

VoidResult disableMotionBlur() {
    return disablePass<MotionBlurPass>(motionBlurPassKey);
}

VoidResult enableLensFlare(const LensFlareOptions& options) {
    return enablePass<LensFlarePass>(lensFlarePassKey, options, PostProcessStage::PreTonemap);
}

VoidResult disableLensFlare() {
    return disablePass<LensFlarePass>(lensFlarePassKey);
}

VoidResult enableBloom(const BloomOptions& options) {
    return enablePass<BloomPass>(bloomPassKey, options, PostProcessStage::PreTonemap);
}

VoidResult disableBloom() {
    return disablePass<BloomPass>(bloomPassKey);
}

VoidResult enableFxaa(const FxaaOptions& options) {
    return enablePass<FxaaPass>(fxaaPassKey, options, PostProcessStage::PostTonemap);
}

VoidResult disableFxaa() {
    return disablePass<FxaaPass>(fxaaPassKey);
}

VoidResult enableSmaa(const SmaaOptions& options) {
    return enablePass<SmaaPass>(smaaPassKey, options, PostProcessStage::PostTonemap);
}

VoidResult disableSmaa() {
    return disablePass<SmaaPass>(smaaPassKey);
}

VoidResult enableGodRays(const GodRaysOptions& options) {
    return enablePass<GodRaysPass>(godRaysPassKey, options, PostProcessStage::PreTonemap);
}

VoidResult disableGodRays() {
    return disablePass<GodRaysPass>(godRaysPassKey);
}

VoidResult enableVignette(const VignetteOptions& options) {
    return enablePass<VignettePass>(vignettePassKey, options, PostProcessStage::PostTonemap);
}

VoidResult disableVignette() {
    return disablePass<VignettePass>(vignettePassKey);
}

} // namespace post
} // namespace knot
