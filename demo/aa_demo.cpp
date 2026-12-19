// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 SinokaDev

#include <cmath>
#include <cstdint>
#include <iostream>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include <glad/gl.h>
#include <GLFW/glfw3.h>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/quaternion.hpp>

#include <knot/engine.h>
#include <knot/post.h>
#include <knot/renderer.h>
#include <knot/resources.h>
#include <knot/scene.h>
#include <knot/state.h>
#include <knot/utility.h>
#include <knot/utility/debug_ui.h>

enum UserEvent : uint32_t { PRINT_FPS };

namespace {

enum class AntiAliasingMode : int { SMAA = 0, FXAA = 1, SSAA = 2, Disabled = 3 };

const char* antiAliasingModeName(AntiAliasingMode mode) {
    switch (mode) {
    case AntiAliasingMode::SMAA:
        return "SMAA";
    case AntiAliasingMode::FXAA:
        return "FXAA";
    case AntiAliasingMode::SSAA:
        return "SSAA (2x)";
    case AntiAliasingMode::Disabled:
        return "Disabled";
    }
    return "Unknown";
}

void applyAntiAliasingMode(AntiAliasingMode mode) {
    (void)knot::post::disableSmaa();
    (void)knot::post::disableFxaa();

    const float scale = (mode == AntiAliasingMode::SSAA) ? 2.0f : 1.0f;
    if (const auto res = knot::Renderer::get().setRenderScale(scale); !res) {
        std::cerr << "[Error] Failed to set render scale: " << res.error().message << '\n';
    }

    if (mode == AntiAliasingMode::SMAA) {
        if (const auto res = knot::post::enableSmaa(); !res) {
            std::cerr << "[Error] Failed to enable SMAA: " << res.error().message << '\n';
        }
    } else if (mode == AntiAliasingMode::FXAA) {
        if (const auto res = knot::post::enableFxaa(); !res) {
            std::cerr << "[Error] Failed to enable FXAA: " << res.error().message << '\n';
        }
    }

    std::cout << "[Info] AA mode: " << antiAliasingModeName(mode) << " (" << knot::Renderer::get().getRenderWidth() << "x"
              << knot::Renderer::get().getRenderHeight() << ")\n";
}

struct OwnedTexture {
    GLuint id = 0;

    OwnedTexture() = default;
    explicit OwnedTexture(GLuint texId) : id(texId) {
    }
    OwnedTexture(const OwnedTexture&) = delete;
    OwnedTexture& operator=(const OwnedTexture&) = delete;
    OwnedTexture(OwnedTexture&& other) noexcept : id(other.id) {
        other.id = 0;
    }
    OwnedTexture& operator=(OwnedTexture&& other) noexcept {
        if (this != &other) {
            release();
            id = other.id;
            other.id = 0;
        }
        return *this;
    }
    ~OwnedTexture() {
        release();
    }

    void release() {
        if (id != 0 && glfwGetCurrentContext() != nullptr) {
            glDeleteTextures(1, &id);
        }
        id = 0;
    }
};

GLuint uploadRgbaTextureNoMip(int size, const std::vector<unsigned char>& pixels) {
    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, size, size, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    glBindTexture(GL_TEXTURE_2D, 0);
    return tex;
}

OwnedTexture createCheckerboardTexture(int size, int cellsPerSide) {
    std::vector<unsigned char> pixels(static_cast<size_t>(size) * static_cast<size_t>(size) * 4);
    const int cellSize = std::max(1, size / std::max(1, cellsPerSide));

    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            const bool light = (((x / cellSize) + (y / cellSize)) % 2) == 0;
            const size_t idx = (static_cast<size_t>(y) * static_cast<size_t>(size) + static_cast<size_t>(x)) * 4;
            pixels[idx + 0] = light ? 245 : 14;
            pixels[idx + 1] = light ? 245 : 14;
            pixels[idx + 2] = light ? 248 : 18;
            pixels[idx + 3] = 255;
        }
    }

    return OwnedTexture(uploadRgbaTextureNoMip(size, pixels));
}

OwnedTexture createDiagonalStripeTexture(int size, int stripePeriod) {
    std::vector<unsigned char> pixels(static_cast<size_t>(size) * static_cast<size_t>(size) * 4);
    const int period = std::max(2, stripePeriod);
    const int halfPeriod = period / 2;

    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            const int phase = (x + y * 2) % period;
            const bool light = phase < halfPeriod;
            const size_t idx = (static_cast<size_t>(y) * static_cast<size_t>(size) + static_cast<size_t>(x)) * 4;
            pixels[idx + 0] = light ? 245 : 16;
            pixels[idx + 1] = light ? 245 : 18;
            pixels[idx + 2] = light ? 248 : 22;
            pixels[idx + 3] = 255;
        }
    }

    return OwnedTexture(uploadRgbaTextureNoMip(size, pixels));
}

std::shared_ptr<knot::Mesh> createTiledPlane(float width, float height, float uvRepeatX, float uvRepeatY) {
    auto mesh = std::make_shared<knot::Mesh>();
    const float hw = width * 0.5f;
    const float hh = height * 0.5f;

    mesh->vertices = {
        {{-hw, -hh, 0.0f}, {0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f, 0.0f}},
        {{hw, -hh, 0.0f}, {uvRepeatX, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f, 0.0f}},
        {{hw, hh, 0.0f}, {uvRepeatX, uvRepeatY}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f, 0.0f}},
        {{-hw, hh, 0.0f}, {0.0f, uvRepeatY}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f, 0.0f}},
    };
    mesh->indices = {0, 1, 2, 2, 3, 0};
    mesh->setup();
    return mesh;
}

class EmissiveMaterial final : public knot::Material {
public:
    EmissiveMaterial(std::shared_ptr<knot::Shader> shader, glm::vec3 color) : Material(std::move(shader)), color(color) {
    }

    void bind() override {
        if (!shader) {
            return;
        }
        shader->use();
        shader->set("u_EmissionColor", color);
    }

private:
    glm::vec3 color;
};

std::shared_ptr<knot::Material> makeEmissiveOrFallback(const std::shared_ptr<knot::Shader>& emissiveShader,
                                                       const std::shared_ptr<knot::Shader>& pbrShader, const glm::vec3& color) {
    if (emissiveShader) {
        return std::make_shared<EmissiveMaterial>(emissiveShader, color);
    }
    return std::make_shared<knot::PbrMaterial>(pbrShader, glm::clamp(color, glm::vec3(0.0f), glm::vec3(1.0f)), 0.0f, 0.25f);
}

std::shared_ptr<knot::Object> addObject(knot::Scene& scene, const std::shared_ptr<knot::Mesh>& mesh, const std::shared_ptr<knot::Material>& material,
                                        const glm::vec3& position, const glm::vec3& scale,
                                        const glm::quat& rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f)) {
    auto obj = std::make_shared<knot::Object>(mesh, material);
    obj->position = position;
    obj->scale = scale;
    obj->rotation = rotation;
    scene.getObjectManager().registerObject(obj);
    return obj;
}

struct AnimatedSpoke {
    std::shared_ptr<knot::Object> object;
    float baseAngle = 0.0f;
};

struct AnimatedGroupItem {
    std::shared_ptr<knot::Object> object;
    glm::vec3 localOffset{0.0f};
    glm::quat localRotation{1.0f, 0.0f, 0.0f, 0.0f};
};

struct AnimatedFrame {
    glm::vec3 center{0.0f};
    float baseAngle = 0.0f;
    float speed = 0.0f;
    float amplitude = 0.0f;
    std::vector<AnimatedGroupItem> bars;
};

struct CameraPreset {
    const char* name;
    glm::vec3 position;
    glm::vec3 target;
};

} // namespace

int main() {
    knot::Engine engine;
    if (!engine.init(1280, 720, "Not Engine | AA Stress Test")) {
        return 1;
    }

    engine.setClearColor(0.03f, 0.035f, 0.05f, 1.0f);
    glfwSetInputMode(engine.getWindow().getHandle(), GLFW_CURSOR, GLFW_CURSOR_DISABLED);

    knot::runtime_settings.skymap = false;
    knot::runtime_settings.ssao = false;
    knot::runtime_settings.ssgi = false;
    knot::runtime_settings.ssr = false;
    knot::runtime_settings.reflection_probe = false;
    knot::runtime_settings.ambient = 0.85f;
    knot::runtime_settings.sky_ibl_intensity = 0.65f;
    knot::runtime_settings.auto_exposure = false;
    knot::runtime_settings.exposure = 1.15f;
    knot::runtime_settings.tonemap_mode = knot::ToneMapMode::Neutral;

    knot::Scene scene;
    scene.loadHDRMap(knot::getSourceRoot() + "assets/DaySkyHDRI001A_4K_HDR.exr");

    auto& shaderManager = knot::ShaderManager::get();
    auto pbrShader = shaderManager.getShader("pbrShader");
    if (!pbrShader) {
        std::cerr << "[Error] Failed to load pbrShader\n";
        return 1;
    }

    std::shared_ptr<knot::Shader> emissiveShader;
    if (auto res = shaderManager.createShader(std::make_shared<knot::ShaderSource>(knot::getEngineRoot() + "shaders/emissive_surface.vert",
                                                                                   knot::getEngineRoot() + "shaders/emissive_surface.frag"),
                                              "demo.aaEmissiveSurface");
        res) {
        emissiveShader = *res;
    } else {
        std::cerr << "[Warning] Emissive shader unavailable, falling back to PBR material: " << res.error().message << '\n';
    }

    // Procedural high-frequency textures without mipmaps to expose moire and texture aliasing.
    OwnedTexture checkerTex = createCheckerboardTexture(256, 8);
    OwnedTexture stripeTex = createDiagonalStripeTexture(256, 12);

    auto cube = knot::createCube();
    auto sphere = knot::createSphere(32, 24);
    auto floorPlane = createTiledPlane(60.0f, 60.0f, 48.0f, 48.0f);
    auto stripePlane = createTiledPlane(4.8f, 4.4f, 5.0f, 5.0f);
    auto backdropPlane = knot::createPlane(1.0f, 1.0f);

    auto floorMat = std::make_shared<knot::PbrMaterial>(pbrShader, glm::vec3(1.0f), 0.05f, 0.65f, 1.0f, checkerTex.id);
    auto stripeMat = std::make_shared<knot::PbrMaterial>(pbrShader, glm::vec3(1.0f), 0.05f, 0.55f, 1.0f, stripeTex.id);
    auto darkBackdropMat = std::make_shared<knot::PbrMaterial>(pbrShader, glm::vec3(0.025f, 0.028f, 0.035f), 0.0f, 0.95f);
    auto whiteWallMat = std::make_shared<knot::PbrMaterial>(pbrShader, glm::vec3(0.95f, 0.95f, 0.96f), 0.0f, 0.9f);
    auto darkBarMat = std::make_shared<knot::PbrMaterial>(pbrShader, glm::vec3(0.04f, 0.045f, 0.055f), 0.1f, 0.72f);
    auto beamMat = std::make_shared<knot::PbrMaterial>(pbrShader, glm::vec3(0.07f, 0.075f, 0.09f), 0.35f, 0.55f);
    auto fenceWireMat = std::make_shared<knot::PbrMaterial>(pbrShader, glm::vec3(0.86f, 0.89f, 0.94f), 0.8f, 0.25f);
    auto chromeMat = std::make_shared<knot::PbrMaterial>(pbrShader, glm::vec3(0.92f, 0.94f, 0.98f), 0.96f, 0.03f);

    auto brightWhiteMat = makeEmissiveOrFallback(emissiveShader, pbrShader, {2.4f, 2.4f, 2.5f});
    auto brightCyanMat = makeEmissiveOrFallback(emissiveShader, pbrShader, {0.25f, 2.0f, 2.6f});
    auto brightAmberMat = makeEmissiveOrFallback(emissiveShader, pbrShader, {2.6f, 1.25f, 0.25f});

    // Floor: high-contrast un-mipmapped checkerboard receding into the distance.
    addObject(scene, floorPlane, floorMat, {0.0f, 0.0f, -10.0f}, glm::vec3(1.0f),
              glm::angleAxis(-glm::half_pi<float>(), glm::vec3(1.0f, 0.0f, 0.0f)));

    // Zone 1 — Center: rotating starburst and nested tilted thin frames.
    const glm::vec3 centerAnchor(0.0f, 3.1f, -6.2f);
    addObject(scene, backdropPlane, darkBackdropMat, {0.0f, 3.1f, -7.1f}, {7.6f, 5.4f, 1.0f});

    std::vector<AnimatedSpoke> spokes;
    constexpr int kSpokeCount = 16;
    spokes.reserve(kSpokeCount);
    for (int i = 0; i < kSpokeCount; ++i) {
        const float angle = (glm::pi<float>() * static_cast<float>(i)) / static_cast<float>(kSpokeCount);
        auto spoke = addObject(scene, cube, (i % 4 == 0) ? brightCyanMat : brightWhiteMat, centerAnchor, {4.5f, 0.024f, 0.024f},
                               glm::angleAxis(angle, glm::vec3(0.0f, 0.0f, 1.0f)));
        spokes.push_back({spoke, angle});
    }

    std::vector<AnimatedFrame> frames;
    const float frameSizes[3] = {1.6f, 2.5f, 3.4f};
    const float frameAngles[3] = {glm::radians(6.0f), glm::radians(14.0f), glm::radians(24.0f)};
    const float frameSpeeds[3] = {0.42f, -0.31f, 0.22f};
    const float frameAmps[3] = {glm::radians(18.0f), glm::radians(14.0f), glm::radians(10.0f)};
    constexpr float kFrameThickness = 0.028f;
    const glm::vec3 frameCenter(0.0f, 3.1f, -5.55f);

    for (int f = 0; f < 3; ++f) {
        AnimatedFrame frame;
        frame.center = frameCenter + glm::vec3(0.0f, 0.0f, static_cast<float>(f) * 0.08f);
        frame.baseAngle = frameAngles[f];
        frame.speed = frameSpeeds[f];
        frame.amplitude = frameAmps[f];

        const float half = frameSizes[f] * 0.5f;
        const float len = frameSizes[f] + kFrameThickness;
        const auto& mat = (f == 1) ? brightAmberMat : brightWhiteMat;
        const glm::quat frameRot = glm::angleAxis(frame.baseAngle, glm::vec3(0.0f, 0.0f, 1.0f));

        const glm::vec3 offsets[4] = {
            {0.0f, half, 0.0f},
            {0.0f, -half, 0.0f},
            {-half, 0.0f, 0.0f},
            {half, 0.0f, 0.0f},
        };
        const glm::vec3 scales[4] = {
            {len, kFrameThickness, kFrameThickness},
            {len, kFrameThickness, kFrameThickness},
            {kFrameThickness, len, kFrameThickness},
            {kFrameThickness, len, kFrameThickness},
        };

        for (int b = 0; b < 4; ++b) {
            auto bar = addObject(scene, cube, mat, frame.center + frameRot * offsets[b], scales[b], frameRot);
            frame.bars.push_back({bar, offsets[b], glm::quat(1.0f, 0.0f, 0.0f, 0.0f)});
        }
        frames.push_back(std::move(frame));
    }

    // Zone 2 — Left: dark-on-white shallow-angle louver wall and receding sub-pixel wire fence.
    const glm::vec3 louverCenter(-6.4f, 2.8f, -5.2f);
    const glm::quat louverYaw = glm::angleAxis(glm::radians(26.0f), glm::vec3(0.0f, 1.0f, 0.0f));
    addObject(scene, backdropPlane, whiteWallMat, louverCenter, {4.8f, 4.4f, 1.0f}, louverYaw);

    constexpr int kLouverCount = 16;
    for (int i = 0; i < kLouverCount; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(kLouverCount - 1);
        const float localY = -1.85f + t * 3.7f;
        const float tilt = glm::radians(3.0f + t * 25.0f);
        const glm::quat rot = louverYaw * glm::angleAxis(tilt, glm::vec3(0.0f, 0.0f, 1.0f));
        const glm::vec3 pos = louverCenter + louverYaw * glm::vec3(0.0f, localY, 0.08f);
        addObject(scene, cube, darkBarMat, pos, {4.2f, 0.032f, 0.032f}, rot);
    }

    constexpr float kFenceX = -3.8f;
    constexpr float kFenceStartZ = 4.0f;
    constexpr float kFenceEndZ = -22.0f;
    constexpr float kFenceLength = kFenceStartZ - kFenceEndZ;
    constexpr float kFenceCenterZ = (kFenceStartZ + kFenceEndZ) * 0.5f;

    for (int i = 0; i < 8; ++i) {
        const float y = 0.35f + static_cast<float>(i) * 0.30f;
        addObject(scene, cube, fenceWireMat, {kFenceX, y, kFenceCenterZ}, {0.018f, 0.018f, kFenceLength});
    }

    constexpr float kPostStep = 0.65f;
    const float braceHeight = 2.1f;
    const float braceLength = std::sqrt(kPostStep * kPostStep + braceHeight * braceHeight);
    const float braceAngle = std::atan2(braceHeight, kPostStep);
    int bayIndex = 0;
    for (float z = kFenceStartZ; z >= kFenceEndZ - 0.001f; z -= kPostStep) {
        addObject(scene, cube, fenceWireMat, {kFenceX, 1.3f, z}, {0.024f, 2.6f, 0.024f});
        if (z - kPostStep >= kFenceEndZ - 0.001f) {
            const float sign = (bayIndex % 2 == 0) ? 1.0f : -1.0f;
            addObject(scene, cube, fenceWireMat, {kFenceX, 1.4f, z - kPostStep * 0.5f}, {0.018f, 0.018f, braceLength},
                      glm::angleAxis(sign * braceAngle, glm::vec3(1.0f, 0.0f, 0.0f)));
        }
        ++bayIndex;
    }

    // Zone 3 — Right: oblique pinstripe panel and glossy chrome specular aliasing rig.
    const glm::quat stripeYaw = glm::angleAxis(glm::radians(-28.0f), glm::vec3(0.0f, 1.0f, 0.0f));
    addObject(scene, stripePlane, stripeMat, {6.6f, 2.8f, -5.4f}, glm::vec3(1.0f), stripeYaw);

    const glm::vec3 chromeCenter(4.4f, 1.8f, -2.2f);
    std::vector<AnimatedGroupItem> chromeItems;
    constexpr int kChromeBarCount = 14;
    for (int i = 0; i < kChromeBarCount; ++i) {
        const float offset = (static_cast<float>(i) - static_cast<float>(kChromeBarCount - 1) * 0.5f) * 0.17f;
        const float tilt = glm::radians((i % 2 == 0) ? 11.0f : -11.0f);
        const glm::vec3 localOffset(offset, 0.0f, (i % 2 == 0) ? -0.14f : 0.14f);
        const glm::quat localRot = glm::angleAxis(tilt, glm::vec3(0.0f, 0.0f, 1.0f));
        auto bar = addObject(scene, cube, chromeMat, chromeCenter + localOffset, {0.03f, 2.75f, 0.03f}, localRot);
        chromeItems.push_back({bar, localOffset, localRot});
    }

    for (int row = 0; row < 3; ++row) {
        for (int col = 0; col < 3; ++col) {
            const glm::vec3 localOffset((static_cast<float>(col) - 1.0f) * 0.52f, (static_cast<float>(row) - 1.0f) * 0.52f, 0.48f);
            auto orb = addObject(scene, sphere, chromeMat, chromeCenter + localOffset, glm::vec3(0.16f));
            chromeItems.push_back({orb, localOffset, glm::quat(1.0f, 0.0f, 0.0f, 0.0f)});
        }
    }

    // Zone 4 — Overhead receding pergola with ultra-thin HDR emissive edge strips.
    const std::shared_ptr<knot::Material> stripMaterials[3] = {brightWhiteMat, brightCyanMat, brightAmberMat};
    int pergolaIndex = 0;
    for (float z = 4.0f; z >= -18.0f - 0.001f; z -= 0.85f) {
        addObject(scene, cube, beamMat, {0.0f, 5.38f, z}, {7.6f, 0.09f, 0.09f});
        addObject(scene, cube, stripMaterials[pergolaIndex % 3], {0.0f, 5.30f, z}, {7.6f, 0.024f, 0.024f});
        ++pergolaIndex;
    }

    // Lighting
    auto sunLight =
        std::make_shared<knot::DirLight>(glm::vec3(-0.35f, -1.0f, -0.45f), glm::vec3(0.08f), glm::vec3(1.0f, 0.98f, 0.95f), glm::vec3(1.0f));
    sunLight->intensity = 2.2f;
    scene.getLightManager().registerLight(sunLight);

    for (const auto& light : {
             std::make_shared<knot::PbrPointLight>(glm::vec3(0.0f, 5.0f, -2.5f), glm::vec3(1.0f, 0.96f, 0.90f), 26.0f),
             std::make_shared<knot::PbrPointLight>(glm::vec3(5.6f, 3.0f, -0.8f), glm::vec3(0.85f, 0.93f, 1.0f), 22.0f),
             std::make_shared<knot::PbrPointLight>(glm::vec3(-2.0f, 3.2f, 4.5f), glm::vec3(1.0f, 0.92f, 0.82f), 18.0f),
         }) {
        light->castsShadow = false;
        scene.getLightManager().registerLight(light);
    }

    const std::vector<CameraPreset> cameraPresets = {
        {"Overview", {0.0f, 2.35f, 6.2f}, {0.0f, 2.4f, -6.0f}},
        {"Slanted Spokes & Frames", {0.0f, 3.05f, 1.4f}, {0.0f, 3.1f, -6.0f}},
        {"Wire Fence & Checker Floor", {-1.6f, 1.55f, 4.5f}, {-4.2f, 1.15f, -10.0f}},
        {"Specular Chrome & Stripes", {2.1f, 2.15f, 1.9f}, {5.1f, 2.15f, -3.5f}},
    };

    auto camera = std::make_shared<knot::MovingCamera>(cameraPresets[0].position, 52.0f, 0.05f, 200.0f);
    camera->speed = 0.007f;
    scene.setCamera(camera);

    size_t presetIndex = 0;
    const auto applyCameraPreset = [&](size_t index) {
        presetIndex = index % cameraPresets.size();
        camera->position = cameraPresets[presetIndex].position;
        camera->lookAtTarget(cameraPresets[presetIndex].target);
        std::cout << "[Info] Camera view: " << cameraPresets[presetIndex].name << '\n';
    };
    applyCameraPreset(0);

    std::unordered_map<knot::ScanCode, bool> keys;
    float lastX = 640.0f;
    float lastY = 360.0f;
    bool firstMouse = true;
    bool paused = false;
    bool animate = true;
    float animTime = 0.0f;
    int frameCount = 0;
    int fps = 0;
    AntiAliasingMode aaMode = AntiAliasingMode::SMAA;

    const auto setAAMode = [&](AntiAliasingMode mode) {
        aaMode = mode;
        applyAntiAliasingMode(aaMode);
    };

    const auto cycleAAMode = [&]() {
        const int next = (static_cast<int>(aaMode) + 1) % 4;
        setAAMode(static_cast<AntiAliasingMode>(next));
    };

    engine.repeat(1000, PRINT_FPS);

    engine.setEventCallback([&](knot::Event& ev) {
        if (ev.type == knot::KeyInput) {
            if (ev.action == knot::KeyState::PRESS) {
                if (ev.key == knot::ScanCode::ESCAPE) {
                    paused = !paused;
                    firstMouse = true;
                    glfwSetInputMode(engine.getWindow().getHandle(), GLFW_CURSOR, paused ? GLFW_CURSOR_NORMAL : GLFW_CURSOR_DISABLED);
                    ev.handled = true;
                }

                if (ev.key == knot::ScanCode::M) {
                    cycleAAMode();
                    ev.handled = true;
                }

                if (ev.key == knot::ScanCode::NUM_1) {
                    setAAMode(AntiAliasingMode::SMAA);
                    ev.handled = true;
                }

                if (ev.key == knot::ScanCode::NUM_2) {
                    setAAMode(AntiAliasingMode::FXAA);
                    ev.handled = true;
                }

                if (ev.key == knot::ScanCode::NUM_3) {
                    setAAMode(AntiAliasingMode::SSAA);
                    ev.handled = true;
                }

                if (ev.key == knot::ScanCode::NUM_4) {
                    setAAMode(AntiAliasingMode::Disabled);
                    ev.handled = true;
                }

                if (ev.key == knot::ScanCode::SPACE) {
                    animate = !animate;
                    std::cout << "[Info] Motion: " << (animate ? "ON\n" : "OFF\n");
                    ev.handled = true;
                }

                if (ev.key == knot::ScanCode::C) {
                    applyCameraPreset(presetIndex + 1);
                    ev.handled = true;
                }

                if (ev.key == knot::ScanCode::R) {
                    applyCameraPreset(presetIndex);
                    ev.handled = true;
                }

                keys[ev.key] = true;
            } else if (ev.action == knot::KeyState::RELEASE) {
                keys[ev.key] = false;
            }
        }

        if (ev.type == knot::MouseMoved && !paused) {
            if (firstMouse) {
                lastX = static_cast<float>(ev.x);
                lastY = static_cast<float>(ev.y);
                firstMouse = false;
            }

            camera->rotate(static_cast<float>(ev.x) - lastX, lastY - static_cast<float>(ev.y));
            lastX = static_cast<float>(ev.x);
            lastY = static_cast<float>(ev.y);
            ev.handled = true;
        }

        if (ev.type == knot::EventType::User && ev.userCode == PRINT_FPS) {
            fps = frameCount;
            frameCount = 0;
            ev.handled = true;
        }
    });

    scene.setUpdateCallback([&](knot::Scene&, float dt) {
        ++frameCount;

        if (animate) {
            animTime += dt;

            for (auto& spoke : spokes) {
                spoke.object->rotation = glm::angleAxis(spoke.baseAngle + animTime * 0.14f, glm::vec3(0.0f, 0.0f, 1.0f));
            }

            for (auto& frame : frames) {
                const float angle = frame.baseAngle + std::sin(animTime * frame.speed) * frame.amplitude;
                const glm::quat frameRot = glm::angleAxis(angle, glm::vec3(0.0f, 0.0f, 1.0f));
                for (auto& bar : frame.bars) {
                    bar.object->position = frame.center + frameRot * bar.localOffset;
                    bar.object->rotation = frameRot * bar.localRotation;
                }
            }

            const glm::quat chromeYaw = glm::angleAxis(animTime * 0.25f, glm::vec3(0.0f, 1.0f, 0.0f));
            for (auto& item : chromeItems) {
                item.object->position = chromeCenter + chromeYaw * item.localOffset;
                item.object->rotation = chromeYaw * item.localRotation;
            }
        }

        if (paused) {
            return;
        }

        const float speedMul = keys[knot::ScanCode::LSHIFT] ? 4.0f : 1.0f;
        glm::vec3 moveDir(0.0f);

        if (keys[knot::ScanCode::W])
            moveDir += camera->getFront();
        if (keys[knot::ScanCode::S])
            moveDir -= camera->getFront();
        if (keys[knot::ScanCode::A])
            moveDir -= camera->getRight();
        if (keys[knot::ScanCode::D])
            moveDir += camera->getRight();
        if (keys[knot::ScanCode::E])
            moveDir += camera->getUp();
        if (keys[knot::ScanCode::Q])
            moveDir -= camera->getUp();

        if (glm::length(moveDir) > 0.0f) {
            camera->move(glm::normalize(moveDir) * speedMul, dt);
        }
    });

    engine.setRenderLoopCallback([&](float) {
        auto* windowHandle = engine.getWindow().getHandle();
        knot::utility::drawText(12, 12, "FPS: " + std::to_string(fps));
        knot::utility::drawText(12, 36,
                                std::string("AA: ") + antiAliasingModeName(aaMode) + " [" + std::to_string(knot::Renderer::get().getRenderWidth()) +
                                    "x" + std::to_string(knot::Renderer::get().getRenderHeight()) + "] (M / 1:SMAA 2:FXAA 3:SSAA 4:OFF)");
        if (knot::utility::drawButton(windowHandle, 12, 56, "Cycle AA (M)")) {
            cycleAAMode();
        }
        knot::utility::drawText(12, 88, std::string("Motion: ") + (animate ? "ON" : "OFF") + " (SPACE)");
        if (knot::utility::drawButton(windowHandle, 12, 108, "Toggle motion (SPACE)")) {
            animate = !animate;
            std::cout << "[Info] Motion: " << (animate ? "ON\n" : "OFF\n");
        }
        knot::utility::drawText(12, 140, std::string("View: ") + cameraPresets[presetIndex].name + " (C / R:Reset)");
        if (knot::utility::drawButton(windowHandle, 12, 160, "Next view (C)")) {
            applyCameraPreset(presetIndex + 1);
        }
        knot::utility::drawText(12, 192, "WASD/QE: Move | Shift: Fast | ESC: Cursor");
    });

    engine.setScene(scene);
    return engine.run().exitCode();
}
