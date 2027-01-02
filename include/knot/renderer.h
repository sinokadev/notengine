#pragma once

#include <vector>
#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <string>
#include <chrono>
#include <cstdint>
#include <knot/camera.h>
#include <knot/error.h>
#include <knot/profiler.h>
#include <knot/resources.h>
#include <knot/scene.h>

namespace knot {
/** @brief Stage of the post-processing pipeline in which a custom pass runs.
 *
 * PreTonemap passes operate on linear HDR color before tone mapping, while
 * PostTonemap passes operate on gamma-encoded LDR color after tone mapping.
 */
enum class PostProcessStage {
    /** @brief Runs before tone mapping on linear HDR color. */
    PreTonemap,
    /** @brief Runs after tone mapping on gamma-encoded LDR color. */
    PostTonemap,
};

/** @brief Render targets and frame metadata supplied to a custom post-processing pass. */
struct PostProcessContext {
    /** @brief Output texture of the previous pass, or the original linear HDR scene color for the first pass. */
    GLuint inputColorTex = 0;
    /** @brief Original linear HDR scene color, unaffected by earlier post-processing passes. */
    GLuint sceneColorTex = 0;
    /** @brief Original scene depth texture. */
    GLuint sceneDepthTex = 0;
    /** @brief View-space normal and depth G-Buffer texture, or 0 when unavailable. */
    GLuint gNormalDepthTex = 0;
    /** @brief Albedo G-Buffer texture, or 0 when unavailable. */
    GLuint gAlbedoTex = 0;
    /** @brief Current output framebuffer resolution in pixels. */
    glm::ivec2 resolution{1, 1};
    /** @brief Reciprocal of @ref resolution, for texture sampling offsets. */
    glm::vec2 texelSize{1.0f, 1.0f};
    /** @brief World-space view matrix of the active camera. */
    glm::mat4 viewMatrix{1.0f};
    /** @brief Projection matrix of the active camera for the current framebuffer aspect ratio. */
    glm::mat4 projectionMatrix{1.0f};
    /** @brief World-space position of the active camera. */
    glm::vec3 cameraPosition{0.0f};
    /** @brief Normalized world-space direction pointing toward the primary directional light. */
    glm::vec3 sunDirection{0.0f, 1.0f, 0.0f};
    /** @brief Diffuse color of the primary directional light. */
    glm::vec3 sunColor{1.0f, 0.9f, 0.7f};
    /** @brief Far clipping plane distance of the active camera. */
    float farPlane = 100.0f;
    /** @brief Elapsed time in seconds accumulated across rendered frames. */
    float elapsedTime = 0.0f;
    /** @brief Delta time in seconds of the current frame. */
    float deltaTime = 0.016f;
    /** @brief Monotonically increasing frame counter. */
    int frameCount = 0;
    /** @brief Framebuffer the pass must render its final result into. */
    GLuint targetFBO = 0;
    /** @brief Engine-owned full-screen quad VAO, or 0 if unavailable. */
    GLuint quadVAO = 0;
    /** @brief Draws the engine-owned full-screen quad with the currently bound shader. */
    std::function<void()> drawFullscreenQuad;
};

/** @brief Interface for a custom post-processing pass that may own FBOs and issue multiple draws. */
class IPostProcessPass {
public:
    virtual ~IPostProcessPass() = default;
    /** @brief Rebuilds pass-owned render targets after a framebuffer resize. */
    virtual void onResize(int width, int height) {
        (void)width;
        (void)height;
    }
    /** @brief Releases pass-owned GPU resources. */
    virtual void onShutdown() {
    }
    /** @brief Renders the pass result into @ref PostProcessContext::targetFBO. */
    virtual VoidResult execute(const PostProcessContext& ctx) = 0;
};

/** @brief Per-instance data uploaded for instanced mesh rendering. */
struct InstanceData {
    /** @brief Model-to-world matrix for one instance. */
    glm::mat4 model;
};
/** @brief Per-instance data uploaded for the instanced particle billboard pass.
 *
 * The layout is packed so the attribute offsets are stable: position and
 * velocity are three floats each, size and normalized age are single floats
 * and the color is the only 16-byte aligned member.
 */
struct ParticleInstance {
    /** @brief World-space particle center (attribute location 4). */
    glm::vec3 position;
    /** @brief World-space billboard width (attribute location 6). */
    float size;
    /** @brief World-space velocity used to orient and stretch the quad (attribute location 5). */
    glm::vec3 velocity;
    /** @brief Age divided by lifetime, 0 at spawn and 1 at expiry (attribute location 8). */
    float normalizedAge;
    /** @brief Base color with opacity in w (attribute location 7). */
    glm::vec4 color;
};
/** @brief An object paired with the world transform used for rendering. */
struct VisibleInstance {
    /** @brief Object to render. */
    const Object* object = nullptr;
    /** @brief Precomputed object-to-world matrix. */
    glm::mat4 worldMatrix{1.0f};
};
/** @brief Cached world-space sphere used while culling CSM casters. */
struct ShadowBoundsInstance {
    const Model* model = nullptr;
    VisibleInstance instance{};
    glm::vec3 center{0.0f};
    float radius = 0.0f;
};
/** @brief GPU layout for a PBR point light stored in the light SSBO. */
struct GPUMovingPointLight {
    /** @brief Position in xyz; w is the shadow layer, or -1 when unshadowed. */
    glm::vec4 position;
    /** @brief RGB color and intensity in w. */
    glm::vec4 color; // [r, g, b, brightness]
    /** @brief Influence radius derived from light intensity. */
    float radius;
    /** @brief Constant attenuation coefficient. */
    float constant;
    /** @brief Linear attenuation coefficient. */
    float linear;
    /** @brief Quadratic attenuation coefficient. */
    float quadratic;
};
/** @brief OpenGL renderer for scenes, meshes, lights, and skyboxes. */
class Renderer {
public:
    /** @brief Configures additional uniforms and textures for a post-processing shader.
     *  @param shader Shader bound for the pass.
     *  @param sceneColorTexture Original scene color texture before post-processing.
     *  @param sceneDepthTexture Original scene depth texture before post-processing.
     *  @param resolution Active framebuffer dimensions. */
    using PostProcessSetup = std::function<void(const Shader&, GLuint sceneColorTexture, GLuint sceneDepthTexture, const glm::ivec2& resolution)>;

    /** @brief Get the singleton instance of the Renderer.
     * @return Reference to the single Renderer instance. */
    static Renderer& get();

    /**
     * @brief Destroys the renderer.
     *
     * Releases renderer-owned resources through shutdown().
     */
    ~Renderer();

    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    Renderer(Renderer&&) = delete;
    Renderer& operator=(Renderer&&) = delete;

    /** @brief Loads OpenGL functions and creates renderer-owned resources.
     *  @param loadProc GLAD-compatible OpenGL procedure loader.
     *  @return Success or an initialization error. */
    VoidResult init(GLADloadfunc loadProc);
    /** @brief Releases renderer-owned GPU resources. Safe to call repeatedly. */
    void shutdown();
    /** @brief Sets the OpenGL viewport for a new frame.
     *  Does nothing for non-positive framebuffer dimensions.
     *  @param deltaTime Optional frame delta time in seconds; negative measures wall-clock time. */
    void beginFrame(int framebufferWidth, int framebufferHeight, float deltaTime = -1.0f);

    /** @brief Readout snapshot of the histogram auto-exposure pass. */
    struct AutoExposureDebugInfo {
        float adaptedExposure = 1.0f;
        float targetExposure = 1.0f;
        float averageLuminance = 0.18f;
        uint32_t validPixelCount = 0;
    };

    /** @brief Returns the latest auto-exposure debug readout (previous completed frame). */
    AutoExposureDebugInfo getAutoExposureDebugInfo() const;
    /** @brief Returns the latest adapted exposure multiplier. */
    float getAdaptedExposure() const;
    /** @brief Returns the latest target exposure multiplier. */
    float getTargetExposure() const;
    /** @brief Reads the default framebuffer (GL_BACK) into a 2D color Texture matching its dimensions.
     *  @param target Valid 2D color Texture object whose dimensions match the current framebuffer.
     *  @return Success or an error describing why the readback failed. */
    VoidResult readFramebufferToTexture(const std::shared_ptr<Texture>& target);
    /** @brief Renders @p scene into a 2D color Texture target (matching the texture's dimensions).
     *  @details Temporarily binds an FBO backed by @p target and a depth renderbuffer, resizes internal
     *           offscreen targets if the resolution differs, renders the scene, regenerates mipmaps
     *           if enabled on @p target, and restores all previous OpenGL and renderer state.
     *  @param scene Scene to render.
     *  @param target Valid 2D color Texture object to render into.
     *  @param aspectRatio Viewport width-to-height ratio; values <= 0 use target width / height.
     *  @return Success or an error describing why rendering failed. */
    VoidResult renderToTexture(Scene& scene, const std::shared_ptr<Texture>& target, float aspectRatio = -1.0f);
    /** @brief Renders one model using an explicit world transform. */
    void renderSingle(const std::shared_ptr<Model>& model, const glm::mat4& worldMatrix, const Camera& camera, float aspectRatio,
                      bool captureRadiance = false);
    /** @brief Renders an object using its current transform.
     *  @return NotInitialized if the renderer is not ready, or InvalidArgument for an invalid object model. */
    VoidResult renderObject(const Object& object, const Camera& camera, float aspectRatio, bool captureRadiance = false);
    /** @brief Renders an object using a precomputed world transform.
     *  @return NotInitialized if the renderer is not ready, or InvalidArgument for an invalid object model. */
    VoidResult renderObject(const VisibleInstance& instance, const Camera& camera, float aspectRatio, bool captureRadiance = false);
    /** @brief Draws a cubemap skybox centered on the camera. */
    void renderSkybox(unsigned int cubemapID, const Camera& camera, float aspectRatio, bool captureRadiance = false);
    /** @brief Performs frustum culling, batching, and rendering for a scene.
     *  Built-in shaders draw opaque fragments first, then translucent fragments
     *  sorted by sub-mesh center with depth writes disabled. Intersecting surfaces
     *  and triangles within a single sub-mesh are not individually sorted.
     *  The translucent pass adds one draw per visible sub-mesh instance, including
     *  those whose fragments turn out to be opaque. Custom shaders can opt in by
     *  implementing alphaPass (0 = all, 1 = opaque, 2 = translucent).
     *  @return NotInitialized if the renderer is not ready, or OpenGLError if post-processing fails. */
    VoidResult renderScene(Scene& scene, float aspectRatio);
    /** @brief Adds a full-screen linear-HDR shader before tone mapping.
     *
     * Every shader receives linear-HDR u_InputTex, original linear-HDR u_SceneColorTex,
     * u_SceneDepthTex, u_Resolution, and u_TexelSize uniforms. The input textures are
     * bound to texture units 0, 1, and 2. ACES tone mapping and display encoding follow
     * these passes.
     * The optional setup callback can set custom uniforms and bind extra textures on units 3+.
     * @see removePostProcessShader()
     * @see clearPostProcessShaders()
     * @return InvalidArgument when the shader is null or invalid. */
    VoidResult addPostProcessShader(std::shared_ptr<Shader> shader, PostProcessSetup setup = {});
    /** @brief Adds a full-screen pass after tone mapping, operating on gamma-encoded LDR color.
     *  @see removePostProcessShader()
     *  @see clearPostProcessShaders()
     *  @return InvalidArgument when the shader is null or invalid. */
    VoidResult addPostTonemapShader(std::shared_ptr<Shader> shader, PostProcessSetup setup = {});
    /** @brief Adds a custom post-processing pass that may own FBOs and issue multiple draws.
     *
     * Custom passes run interleaved with the single-shader passes in registration
     * order within the selected stage. The renderer binds
     * @ref PostProcessContext::targetFBO, restores a full-resolution viewport, and
     * disables blending, depth testing, and framebuffer sRGB before every pass so a
     * pass cannot leak GL state into the next one. When the framebuffer is resized
     * or the pass is registered after the current size is known, onResize() is
     * invoked; shutdown() invokes onShutdown() before the pass is released.
     * @param pass Pass instance to take ownership of.
     * @param stage Pipeline stage at which the pass runs.
     * @param key Optional identifier used by findPostProcessPass() to look the pass up or avoid duplicates.
     * @see removePostProcessPass()
     * @see findPostProcessPass()
     * @see addPostProcessShader()
     * @return InvalidArgument when the pass is null. */
    VoidResult addPostProcessPass(std::unique_ptr<IPostProcessPass> pass, PostProcessStage stage = PostProcessStage::PreTonemap,
                                  const std::string& key = {});
    /** @brief Removes and shuts down a previously registered custom post-processing pass.
     *  @param pass Pass instance previously registered through addPostProcessPass().
     *  @return InvalidArgument if the pass is null, or NotFound if it is not registered.
     *  @see addPostProcessPass() */
    VoidResult removePostProcessPass(const IPostProcessPass* pass);
    /** @brief Finds a registered custom pass by its optional key.
     *  @param key Identifier supplied to addPostProcessPass().
     *  @return The pass instance, or nullptr when no keyed pass matches. */
    IPostProcessPass* findPostProcessPass(const std::string& key);
    /** @brief Removes the first matching registered post-processing shader.
     *  @return InvalidArgument if the shader is null, or NotFound if no matching shader is registered.
     *  @see addPostProcessShader()
     *  @see clearPostProcessShaders() */
    VoidResult removePostProcessShader(const std::shared_ptr<Shader>& shader);
    /** @brief Removes all registered post-processing shaders, keeping custom passes.
     *  @see addPostProcessShader()
     *  @see removePostProcessShader() */
    void clearPostProcessShaders();
    /** @brief Captures six views of the scene and bakes the configured probe's
     *  irradiance and specular maps.
     *
     *  Call with an active OpenGL context after configuring the probe and scene.
     *  @return NotInitialized if the renderer or context is unavailable, InvalidArgument
     *  if no probe is configured, or OpenGLError if capture or baking fails. */
    VoidResult captureReflectionProbe(Scene& scene);
    /** @brief Captures a 6-face HDR cubemap at each probe in @p grid, projects to L2 SH,
     *  repairs dead probes, and uploads the packed SSBO to the GPU.
     *
     *  Temporarily excludes any active SH probe grid and SSGI during capture to avoid feedback.
     *  Pass @p probeStart / @p probeCount to bake a slice incrementally (e.g., for loading screens)
     *  and set @p finalize to true only on the final slice.
     *  Call with an active OpenGL context after initializing @p grid.
     *  @return NotInitialized if the renderer or context is unavailable, InvalidArgument if
     *  @p grid is empty, or OpenGLError if the capture framebuffer is incomplete. */
    VoidResult bakeShProbeGrid(Scene& scene, ShProbeGrid& grid, std::size_t probeStart = 0, std::size_t probeCount = static_cast<std::size_t>(-1),
                               bool finalize = true);
    /** @brief Clears the cached active scene pointer if it matches @p scene. */
    void clearActiveScene(const Scene* scene) {
        if (activeScene == scene) {
            activeScene = nullptr;
        }
    }

    /** @brief Renders a Shadows. */
    void renderShadow(Scene& scene, const std::unordered_map<const Model*, std::vector<VisibleInstance>>& instanceGroups);

    /** @brief Writes the first directional light, or zero lighting, to a shader. */
    void processDirLights(const std::shared_ptr<Shader>& shader, const std::vector<const DirLight*>& dirLights);
    /** @brief Uploads point lights to shader-storage buffer binding 0. */
    void processPointLights(const std::vector<const PbrPointLight*>& pointLights);
    /** @brief Converts an HDR equirectangular texture to a cubemap. */
    unsigned int bakeHDRMapToCubemap(unsigned int hdrTexture2D, int size);
    /** @brief Renders several instances of one model in a single draw call. */
    void renderInstanced(const std::shared_ptr<Model>& model, const std::vector<VisibleInstance>& instances, const Camera& camera, float aspectRatio,
                         bool captureRadiance = false);

    /**
     * @brief Draws every live particle of the given systems as instanced billboards.
     *
     * All systems are uploaded into one dynamic instance buffer and drawn with a
     * single glDrawArraysInstanced call. The pass assumes the forward pass has
     * already written the scene: it keeps depth testing on, turns depth writes
     * off, disables back-face culling (billboards have no meaningful winding)
     * and blends with GL_SRC_ALPHA / GL_ONE_MINUS_SRC_ALPHA. Every piece of GL
     * state it changes is restored before it returns.
     *
     * @param systems Particle systems to draw; null entries are skipped.
     * @param camera View camera used to build the billboards.
     * @param aspectRatio Viewport width-to-height ratio.
     */
    void renderParticles(const std::vector<const ParticleSystem*>& systems, const Camera& camera, float aspectRatio);

    /** @brief Sets how strongly particle velocity lengthens the billboard (0 disables stretching). */
    void setParticleStretch(float stretch) {
        runtime_settings.particle_stretch = stretch > 0.0f ? stretch : 0.0f;
    }

    /** @brief Returns the current velocity-to-length factor of the particle pass. */
    float getParticleStretch() const {
        return runtime_settings.particle_stretch;
    }

    /** @brief Returns the directional shadow map resolution (width and height in pixels) allocated during init(). */
    unsigned int getDirShadowResolution() const {
        return dirShadowRes;
    }

    /** @brief Returns the point-light shadow cubemap face resolution (in pixels) allocated for shadow maps. */
    unsigned int getPointShadowResolution() const {
        return pointShadowRes;
    }

    /** @brief Sets the internal scene render resolution scale in [0.5, 2.0].
     *  @details Recomputes internal render dimensions (clamped to GL_MAX_TEXTURE_SIZE) and resizes offscreen targets when initialized.
     *  @return InvalidArgument for non-finite or out-of-range scales, or OpenGLError if target resizing fails. */
    VoidResult setRenderScale(float scale);

    /** @brief Returns the active internal render resolution scale multiplier. */
    float getRenderScale() const {
        return renderScale;
    }

    /** @brief Returns the active internal offscreen render width in pixels. */
    int getRenderWidth() const {
        return renderWidth;
    }

    /** @brief Returns the active internal offscreen render height in pixels. */
    int getRenderHeight() const {
        return renderHeight;
    }

    /** @brief Returns the elapsed time in seconds accumulated across frames. */
    float getElapsedTime() const {
        return static_cast<float>(elapsedTime);
    }

    /** @brief Returns the delta time in seconds recorded for the current frame. */
    float getFrameDeltaTime() const {
        return frameDeltaTime;
    }

    /** @brief Identifies a timed rendering pass in the built-in frame profiler. */
    using ProfilePass = knot::ProfilePass;

    /** @brief Number of timed passes tracked by the renderer profiler. */
    static constexpr std::size_t kProfilePassCount = knot::kProfilePassCount;

    /** @brief Averaged CPU and GPU timings for a single rendering pass. */
    using ProfilePassSnapshot = knot::ProfilePassSnapshot;

    /** @brief Snapshot of accumulated per-pass CPU/GPU timings since the last reset or auto-log. */
    using ProfileSnapshot = knot::ProfileSnapshot;

    /** @brief Returns the underlying frame profiler instance owned by this renderer. */
    FrameProfiler& getProfiler() {
        return profiler;
    }

    /** @brief Returns the underlying frame profiler instance owned by this renderer. */
    const FrameProfiler& getProfiler() const {
        return profiler;
    }

    /** @brief Returns averaged per-pass CPU/GPU timings accumulated so far. */
    ProfileSnapshot getProfileSnapshot() const {
        return profiler.getSnapshot();
    }

    /** @brief Clears accumulated per-pass profiler counters and drains pending GPU query state markers. */
    void resetProfileStats() {
        profiler.reset();
    }

    /** @brief Enables or disables automatic periodic logging of profile averages to stdout. */
    void setProfileAutoLog(bool enabled) {
        runtime_settings.profiling_auto_log = enabled;
        profiler.setAutoLog(enabled);
    }

    /** @brief Returns the number of frames begun since renderer initialization. */
    int getFrameCount() const {
        return static_cast<int>(frameCount);
    }

private:
    Renderer() = default;

    struct PostProcessPass {
        /** @brief Shader used by a built-in single-pass entry; null for custom passes. */
        std::shared_ptr<Shader> shader;
        /** @brief Optional setup callback for a single-pass shader entry. */
        PostProcessSetup setup;
        /** @brief Custom pass instance; null for single-pass shader entries. */
        std::unique_ptr<IPostProcessPass> customPass;
        /** @brief Optional identifier used to find or de-duplicate custom passes. */
        std::string key;
    };

    void renderObjects(Scene& scene, const std::unordered_map<const Model*, std::vector<VisibleInstance>>& instanceGroups, const Camera& camera,
                       float aspectRatio, bool useReflectionProbe, bool useSSAO, bool captureRadiance, bool ssgiRadiancePass = false,
                       bool useDepthPrePass = false);
    void uploadCameraAndFrameUniforms(const std::shared_ptr<Shader>& shader, const Camera& camera, float aspectRatio, bool isInstanced,
                                      bool captureRadiance, const glm::mat4* modelMatrix = nullptr) const;
    void renderShadowObjects(const std::unordered_map<const Model*, std::vector<VisibleInstance>>& instanceGroups,
                             const std::shared_ptr<Shader>& shader);
    void renderShadowModelInstances(const Model* model, const std::vector<VisibleInstance>& instances, const std::shared_ptr<Shader>& shader,
                                    bool& cullEnabled, unsigned int& boundProgram, int& isInstancedState, int modelLoc, int isInstancedLoc);
    void computeShadowCasterSignature(const std::unordered_map<const Model*, std::vector<VisibleInstance>>& instanceGroups,
                                      std::uint64_t& outSignatureA, std::uint64_t& outSignatureB, bool& outHasDynamicDeformer) const;
    void renderDirShadow(Scene& scene, const std::unordered_map<const Model*, std::vector<VisibleInstance>>& instanceGroups,
                         std::uint64_t casterSignatureA, std::uint64_t casterSignatureB, bool hasDynamicDeformer);
    void renderPointShadow(Scene& scene, const std::unordered_map<const Model*, std::vector<VisibleInstance>>& instanceGroups,
                           std::uint64_t casterSignatureA, std::uint64_t casterSignatureB, bool hasDynamicDeformer);
    void renderPrePass(Scene& scene, const std::unordered_map<const Model*, std::vector<VisibleInstance>>& instanceGroups, float aspectRatio);
    void renderSSAO(Scene& scene, float aspectRatio);
    void renderSSGI(Scene& scene, const std::unordered_map<const Model*, std::vector<VisibleInstance>>& instanceGroups, float aspectRatio);
    void renderSSR(Scene& scene, float aspectRatio, bool ssgiRadianceAvailable);
    void resizeSSAOTargets(int width, int height);
    bool resizePostProcessTargets(int width, int height);
    void updateRenderResolution();
    void renderHeightFog(Scene& scene, float aspectRatio);
    void renderVolumetricFog(Scene& scene, float aspectRatio, GLuint inputColorTexture);
    VoidResult renderPostProcessing(GLuint outputFramebuffer, GLuint inputTexture);

    bool initialized = false;

    GLuint lightSSBO = 0;

    unsigned int instanceVBO = 0;

    std::shared_ptr<Mesh> skyboxMesh;

    std::shared_ptr<Shader> skyboxShader;
    std::shared_ptr<Shader> atmosphericSkyShader;

    GLuint brdfLUTTexture = 0;

    GLuint prePassFBO = 0;
    GLuint prePassTexture = 0;
    GLuint prePassRoughnessTexture = 0;
    GLuint prePassDepth = 0;
    GLuint ssaoFBO = 0;
    GLuint ssaoTexture = 0;
    GLuint ssaoBlurFBO = 0;
    GLuint ssaoBlurTexture = 0;
    GLuint ssaoNoiseTexture = 0;
    GLuint ssgiRadianceFBO = 0;
    GLuint ssgiRadianceTexture = 0;
    GLuint ssgiRadianceDepth = 0;
    GLuint ssgiFBO = 0;
    GLuint ssgiTexture = 0;
    GLuint ssgiBlurFBO = 0;
    GLuint ssgiBlurTexture = 0;
    GLuint ssrFBO = 0;
    GLuint ssrTexture = 0;
    GLuint ssrBlurFBO = 0;
    GLuint ssrBlurTexture = 0;
    GLuint sceneColorFBO = 0;
    GLuint sceneColorTexture = 0;
    GLuint sceneDepthTexture = 0;
    GLuint heightFogFBO = 0;
    GLuint heightFogTexture = 0;
    GLuint volumetricFogFBO = 0;
    GLuint volumetricFogTexture = 0;
    GLuint volumetricCompositeFBO = 0;
    GLuint volumetricCompositeTexture = 0;
    GLuint refractionFBO = 0;
    GLuint refractionColorTexture = 0;
    GLuint refractionDepthTexture = 0;
    std::array<GLuint, 2> postProcessFBOs{};
    std::array<GLuint, 2> postProcessTextures{};
    int ssaoWidth = 0;
    int ssaoHeight = 0;
    int ssgiWidth = 0;
    int ssgiHeight = 0;
    int ssrWidth = 0;
    int ssrHeight = 0;
    int postProcessWidth = 0;
    int postProcessHeight = 0;
    int volumetricWidth = 0;
    int volumetricHeight = 0;
    bool postProcessTargetsReady = false;
    bool heightFogTargetsReady = false;
    bool volumetricFogTargetsReady = false;
    bool refractionTargetsReady = false;
    std::array<glm::vec3, 16> ssaoKernel{};
    std::shared_ptr<Shader> prePassShader;
    std::shared_ptr<Shader> ssaoShader;
    std::shared_ptr<Shader> ssaoBlurShader;
    std::shared_ptr<Shader> ssgiShader;
    std::shared_ptr<Shader> ssgiBlurShader;
    std::shared_ptr<Shader> ssgiDebugShader;
    std::shared_ptr<Shader> ssrShader;
    std::shared_ptr<Shader> ssrBlurShader;
    std::shared_ptr<Shader> ssrDebugShader;
    std::shared_ptr<Shader> heightFogShader;
    std::shared_ptr<Shader> volumetricFogShader;
    std::shared_ptr<Shader> volumetricCompositeShader;
    std::shared_ptr<Shader> refractionShader;
    std::shared_ptr<Shader> toneMapShader;
    std::vector<PostProcessPass> postProcessPasses;
    std::vector<PostProcessPass> postTonemapPasses;
    bool ssgiTargetsReady = false;
    bool ssrTargetsReady = false;
    bool ssrFullResolutionTargets = false;
    bool sceneColorHistoryValid = false;

    VoidResult initGLContext(GLADloadfunc loadProc);
    VoidResult initGeometry();
    VoidResult initShaders();
    VoidResult initShadowTargets();
    VoidResult initScreenSpaceTargets();
    VoidResult initPostProcessTargets();

    bool generateBRDFLUT();

    void ensureQuad();
    void renderQuad();
    void notifyPostProcessResize(int width, int height);
    void shutdownPostProcessPasses();

    GLuint quadVAO = 0;

    GLuint quadVBO = 0;

    unsigned int depthMapFBO = 0;
    unsigned int depthMap = 0;
    unsigned int depthMapRaw = 0;
    unsigned int legacyDepthMap = 0;
    unsigned int legacyDepthMapRaw = 0;
    unsigned int dirShadowRes = 0;
    unsigned int dirShadowCascadeCount = 0;
    std::array<glm::mat4, 4> dirLightSpaceMatrices{};
    std::array<float, 4> dirShadowCascadeSplits{};
    std::array<float, 4> dirShadowCascadeNear{};
    std::array<float, 4> dirShadowCascadeFar{};
    std::array<float, 4> dirShadowCascadeWidth{};
    float legacyDirShadowNearPlane = 0.1f;
    float legacyDirShadowFarPlane = 30.0f;
    float legacyDirShadowFrustumWidth = 30.0f;
    unsigned int pointDepthFBO = 0;
    unsigned int pointDepthMap = 0;
    unsigned int pointShadowRes = 0;
    int pointShadowCount = 0;
    int pointShadowCapacity = 0;
    int maxArrayTextureLayers = 0;
    struct PointShadowCasterKey {
        const Object* object = nullptr;
        const Model* model = nullptr;
        std::uint64_t worldVersion = 0;

        bool operator==(const PointShadowCasterKey& other) const = default;
    };
    struct PointShadowCacheEntry {
        const Scene* scene = nullptr;
        const PbrPointLight* light = nullptr;
        glm::vec3 position{0.0f};
        float farPlane = 0.0f;
        unsigned int resolution = 0;
        std::uint64_t casterSignatureA = 0;
        std::uint64_t casterSignatureB = 0;
        std::vector<PointShadowCasterKey> casters;
        bool valid = false;
    };
    struct DirShadowCascadeCacheEntry {
        const Scene* scene = nullptr;
        glm::mat4 lightSpaceMatrix{1.0f};
        unsigned int resolution = 0;
        unsigned int cascadeCount = 0;
        bool csmEnabled = false;
        std::uint64_t casterSignatureA = 0;
        std::uint64_t casterSignatureB = 0;
        bool valid = false;
    };
    std::array<DirShadowCascadeCacheEntry, 4> dirShadowCache{};
    bool dirShadowClearedWhenDisabled = false;
    std::vector<VisibleInstance> scratchCascadeInstances;
    std::vector<PointShadowCacheEntry> pointShadowCache;
    std::vector<PointShadowCasterKey> scratchPointShadowCasters;
    std::vector<InstanceData> instanceDataScratch;
    std::vector<InstanceData> shadowInstanceData;
    std::vector<const PbrPointLight*> shadowedPointLights;
    std::unordered_map<const PbrPointLight*, int> pointShadowLayerLookup;
    std::vector<GPUMovingPointLight> gpuPointLights;
    std::unordered_map<const Model*, std::vector<VisibleInstance>> instanceGroups;
    std::unordered_map<const Model*, std::vector<VisibleInstance>> shadowGroups;
    std::unordered_map<const Model*, std::vector<VisibleInstance>> cascadeShadowGroups;
    std::unordered_map<const Model*, std::vector<VisibleInstance>> culledPointShadowGroups;
    std::vector<ShadowBoundsInstance> cascadeShadowBounds;

    void clearInstanceGroups(std::unordered_map<const Model*, std::vector<VisibleInstance>>& groups);

    bool profilerEnabled() const;
    FrameProfiler profiler;

    std::shared_ptr<Shader> particleShader;

    GLuint particleVAO = 0;
    GLuint particleQuadVBO = 0;
    GLuint particleInstanceVBO = 0;

    /** @brief Scratch storage reused by renderParticles between frames. */
    std::vector<ParticleInstance> particleInstances;

    /**
     * @brief Upper bound on the billboard length multiplier.
     *
     * A rain streak wants a length-to-width ratio well above 8, so the cap is
     * high enough that stretch and speed choose the ratio; it still stops a
     * bogus velocity or stretch from drawing a billboard across the screen.
     */
    /** @brief Creates the billboard shader and the quad/instance buffers. */
    bool initParticlePass();

    std::shared_ptr<Shader> pointShadowShader;
    std::shared_ptr<Shader> dirShadowShader;

    bool initAutoExposure();
    void shutdownAutoExposure();
    void runAutoExposure(GLuint inputHdrTexture);

    struct AutoExposureReadbackSlot {
        GLuint buffer = 0;
        GLsync fence = nullptr;
        bool pending = false;
    };

    void pollAutoExposureReadback();

    GLuint autoExposureHistogramProgram = 0;
    GLuint autoExposureAdaptProgram = 0;
    GLuint autoExposureHistogramSSBO = 0;
    GLuint autoExposureStateSSBO = 0;
    std::array<AutoExposureReadbackSlot, 3> autoExposureReadbackSlots{};
    std::size_t autoExposureReadbackWriteIndex = 0;

    GLint autoExposureHistogramInputTexLoc = -1;
    GLint autoExposureHistogramResolutionLoc = -1;
    GLint autoExposureHistogramMinLogLumLoc = -1;
    GLint autoExposureHistogramInvLogLumRangeLoc = -1;

    GLint autoExposureAdaptMinLogLumLoc = -1;
    GLint autoExposureAdaptLogLumRangeLoc = -1;
    GLint autoExposureAdaptDeltaTimeLoc = -1;
    GLint autoExposureAdaptMinExposureLoc = -1;
    GLint autoExposureAdaptMaxExposureLoc = -1;
    GLint autoExposureAdaptAdaptSpeedLoc = -1;
    GLint autoExposureAdaptCompensationLoc = -1;
    GLint autoExposureAdaptLowPercentLoc = -1;
    GLint autoExposureAdaptHighPercentLoc = -1;
    GLint autoExposureAdaptResetAdaptationLoc = -1;

    bool autoExposureReady = false;
    bool autoExposureHasHistory = false;
    bool autoExposureWasEnabled = false;
    bool capturingScreenshot = false;
    float frameDeltaTime = 0.016f;
    double elapsedTime = 0.0;
    std::uint64_t frameCount = 0;
    std::chrono::steady_clock::time_point lastFrameTimestamp{};
    bool hasFrameTimestamp = false;
    AutoExposureDebugInfo autoExposureDebug{};

    // Camera transforms are identical for every draw in a frame. Cache the
    // expensive inverses so large scenes do not recompute them per submesh.
    mutable const Camera* cameraUniformCacheCamera = nullptr;
    mutable std::uint64_t cameraUniformCacheFrame = std::numeric_limits<std::uint64_t>::max();
    mutable std::uint64_t cameraUniformCacheTransformVersion = std::numeric_limits<std::uint64_t>::max();
    mutable float cameraUniformCacheAspect = 0.0f;
    mutable glm::mat4 cameraUniformView{1.0f};
    mutable glm::mat4 cameraUniformProjection{1.0f};
    mutable glm::mat4 cameraUniformViewProjection{1.0f};
    mutable glm::mat4 cameraUniformInverseView{1.0f};
    mutable glm::mat4 cameraUniformInverseProjection{1.0f};
    mutable glm::mat4 cameraUniformInverseViewProjection{1.0f};

    int framebufferWidth = 1;
    int framebufferHeight = 1;
    int renderWidth = 1;
    int renderHeight = 1;
    float renderScale = 1.0f;
    int maxTextureSizeLimit = 0;
    Scene* activeScene = nullptr;
};
} // namespace knot
