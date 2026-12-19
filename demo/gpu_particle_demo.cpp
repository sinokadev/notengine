// SPDX-License-Identifier: CC0 or Unlicense
// Copyright 2026 SinokaDev

#include <algorithm>
#include <array>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include <glm/gtc/constants.hpp>
#include <glm/gtc/quaternion.hpp>
#include <stb/stb_image.h>

#include <knot/engine.h>
#include <knot/gpu_particle.h>
#include <knot/post.h>
#include <knot/resources.h>
#include <knot/scene.h>
#include <knot/state.h>
#include <knot/utility.h>

#include <GLFW/glfw3.h>

namespace {

enum UserEventType : uint32_t { PRINT_FPS };

struct WindPreset {
    const char* name;
    glm::vec3 force;
};

struct EmitterEntry {
    std::shared_ptr<knot::GpuParticleSystem> system;
    knot::GpuParticleSystemSettings baseSettings;
    GLuint textureId = 0;
};

struct ScopedTexture {
    GLuint id = 0;

    ScopedTexture() = default;
    explicit ScopedTexture(GLuint textureId) : id(textureId) {
    }

    ~ScopedTexture() {
        if (id != 0 && glfwGetCurrentContext() != nullptr) {
            glDeleteTextures(1, &id);
        }
    }

    ScopedTexture(const ScopedTexture&) = delete;
    ScopedTexture& operator=(const ScopedTexture&) = delete;
};

GLuint loadParticleMaskTexture(const std::string& filename) {
    const std::string relative = "assets/kenney_particle-pack/png/" + filename;
    std::filesystem::path resolved = knot::getSourceRoot() + relative;

    if (!std::filesystem::exists(resolved)) {
        resolved = knot::getEngineRoot() + relative;
    }

    if (!std::filesystem::exists(resolved)) {
        std::cerr << "[Warning] Kenney particle texture not found: " << resolved.string() << '\n';
        return 0;
    }

    int width = 0;
    int height = 0;
    int channels = 0;
    stbi_set_flip_vertically_on_load(true);
    unsigned char* pixels = stbi_load(resolved.string().c_str(), &width, &height, &channels, 4);

    if (!pixels || width <= 0 || height <= 0) {
        std::cerr << "[Warning] Failed to load Kenney particle texture: " << resolved.string() << '\n';
        if (pixels) {
            stbi_image_free(pixels);
        }
        return 0;
    }

    const std::size_t pixelCount = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    unsigned char minAlpha = 255;

    for (std::size_t i = 0; i < pixelCount; ++i) {
        minAlpha = std::min(minAlpha, pixels[i * 4 + 3]);
    }

    // Kenney particle PNGs are white shapes on an opaque black background.
    // Convert luminance to alpha so both Alpha and Additive blending have clean edges.
    if (minAlpha == 255) {
        for (std::size_t i = 0; i < pixelCount; ++i) {
            const unsigned char r = pixels[i * 4 + 0];
            const unsigned char g = pixels[i * 4 + 1];
            const unsigned char b = pixels[i * 4 + 2];
            const unsigned char mask = std::max(r, std::max(g, b));

            pixels[i * 4 + 0] = 255;
            pixels[i * 4 + 1] = 255;
            pixels[i * 4 + 2] = 255;
            pixels[i * 4 + 3] = mask;
        }
    }

    GLuint textureId = 0;
    glGenTextures(1, &textureId);
    glBindTexture(GL_TEXTURE_2D, textureId);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    glGenerateMipmap(GL_TEXTURE_2D);

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

    glBindTexture(GL_TEXTURE_2D, 0);
    stbi_image_free(pixels);

    return textureId;
}

void addMarkerPedestal(knot::Scene& scene, const std::shared_ptr<knot::Mesh>& cubeMesh, const std::shared_ptr<knot::Shader>& shader,
                       const glm::vec3& position) {
    auto material = std::make_shared<knot::PbrMaterial>(shader, glm::vec3(0.08f, 0.09f, 0.12f), 0.25f, 0.65f);
    auto pedestal = std::make_shared<knot::Object>(cubeMesh, material);
    pedestal->position = position;
    pedestal->scale = glm::vec3(1.4f, 0.25f, 1.4f);
    scene.getObjectManager().registerObject(pedestal);
}

} // namespace

int main() {
    knot::Engine engine;

    if (!engine.init(1280, 720, "Knot GPU Particle Demo")) {
        std::cerr << "[Error] Failed to initialize engine\n";
        return 1;
    }

    knot::post::enableFxaa();

    glfwSetInputMode(engine.getWindow().getHandle(), GLFW_CURSOR, GLFW_CURSOR_DISABLED);

    engine.setClearColor(0.015f, 0.02f, 0.035f, 1.0f);
    knot::runtime_settings.skymap = false;
    knot::runtime_settings.auto_exposure = false;
    knot::runtime_settings.exposure = 1.0f;
    knot::runtime_settings.ambient = 0.25f;

    knot::Scene scene;

    auto pbrShader = knot::ShaderManager::get().getShader("pbrShader");
    if (!pbrShader) {
        std::cerr << "[Error] Failed to load the PBR shader\n";
        return 1;
    }

    // Dark matte floor and three pedestals to anchor each emitter column.
    auto floorMesh = knot::createPlane(32.0f, 32.0f);
    auto floorMaterial = std::make_shared<knot::PbrMaterial>(pbrShader, glm::vec3(0.05f, 0.06f, 0.08f), 0.0f, 0.88f);
    auto floorObject = std::make_shared<knot::Object>(floorMesh, floorMaterial);
    floorObject->position = glm::vec3(0.0f, 0.0f, 0.0f);
    floorObject->rotation = glm::angleAxis(-glm::half_pi<float>(), glm::vec3(1.0f, 0.0f, 0.0f));
    scene.getObjectManager().registerObject(floorObject);

    auto pedestalMesh = knot::createCube();
    addMarkerPedestal(scene, pedestalMesh, pbrShader, glm::vec3(-6.0f, 0.125f, 0.0f));
    addMarkerPedestal(scene, pedestalMesh, pbrShader, glm::vec3(0.0f, 0.125f, 0.0f));
    addMarkerPedestal(scene, pedestalMesh, pbrShader, glm::vec3(6.0f, 0.125f, 0.0f));

    // Subtle key light and colored accent point lights near the emitters.
    auto dirLight = std::make_shared<knot::DirLight>();
    dirLight->rotation = glm::quat(glm::vec3(glm::radians(50.0f), glm::radians(-25.0f), 0.0f));
    dirLight->ambient = glm::vec3(0.06f);
    dirLight->diffuse = glm::vec3(0.35f, 0.4f, 0.5f);
    dirLight->specular = glm::vec3(0.4f);
    scene.getLightManager().registerLight(dirLight);

    auto warmLight = std::make_shared<knot::PbrPointLight>(glm::vec3(-6.0f, 2.2f, 0.0f), glm::vec3(1.0f, 0.45f, 0.15f), 8.0f);
    auto coolLight = std::make_shared<knot::PbrPointLight>(glm::vec3(6.0f, 2.2f, 0.0f), glm::vec3(0.2f, 0.75f, 1.0f), 8.0f);
    scene.getLightManager().registerLight(warmLight);
    scene.getLightManager().registerLight(coolLight);

    ScopedTexture fireTexture(loadParticleMaskTexture("star_06.png"));
    ScopedTexture smokeTexture(loadParticleMaskTexture("smoke_07.png"));
    ScopedTexture starTexture(loadParticleMaskTexture("star_07.png"));

    // 1. Rising fire / sparks (Additive, left pedestal)
    knot::GpuParticleSystemSettings sparkSettings;
    sparkSettings.maxParticles = 20000;
    sparkSettings.emissionRate = 8000.0f;
    sparkSettings.spawnHalfExtents = glm::vec3(0.45f, 0.15f, 0.45f);
    sparkSettings.direction = glm::vec3(0.0f, 1.0f, 0.0f);
    sparkSettings.directionJitter = 0.45f;
    sparkSettings.speedRange = glm::vec2(2.5f, 6.5f);
    sparkSettings.lifetimeRange = glm::vec2(0.9f, 2.2f);
    sparkSettings.gravity = glm::vec3(0.0f, -1.5f, 0.0f);
    sparkSettings.wind = glm::vec3(0.0f);
    sparkSettings.drag = 0.4f;
    sparkSettings.sizeRange = glm::vec2(0.06f, 0.16f);
    sparkSettings.color = glm::vec4(2.2f, 0.35f, 0.06f, 0.90f);
    sparkSettings.blendMode = knot::ParticleBlendMode::Additive;

    auto sparkSystem = std::make_shared<knot::GpuParticleSystem>(sparkSettings);
    sparkSystem->seed(101u);
    sparkSystem->setOrigin(glm::vec3(-6.0f, 0.4f, 0.0f));
    sparkSystem->setTexture(fireTexture.id);
    scene.addGpuParticleSystem(sparkSystem);

    // 2. Slow drifting smoke (Alpha, center pedestal)
    knot::GpuParticleSystemSettings smokeSettings;
    smokeSettings.maxParticles = 12000;
    smokeSettings.emissionRate = 2500.0f;
    smokeSettings.spawnHalfExtents = glm::vec3(0.55f, 0.15f, 0.55f);
    smokeSettings.direction = glm::vec3(0.0f, 1.0f, 0.0f);
    smokeSettings.directionJitter = 0.35f;
    smokeSettings.speedRange = glm::vec2(0.7f, 1.8f);
    smokeSettings.lifetimeRange = glm::vec2(3.0f, 5.5f);
    smokeSettings.gravity = glm::vec3(0.0f, 0.25f, 0.0f);
    smokeSettings.wind = glm::vec3(0.0f);
    smokeSettings.drag = 0.35f;
    smokeSettings.sizeRange = glm::vec2(0.45f, 0.95f);
    smokeSettings.color = glm::vec4(0.62f, 0.66f, 0.74f, 0.28f);
    smokeSettings.blendMode = knot::ParticleBlendMode::Alpha;

    auto smokeSystem = std::make_shared<knot::GpuParticleSystem>(smokeSettings);
    smokeSystem->seed(202u);
    smokeSystem->setOrigin(glm::vec3(0.0f, 0.5f, 0.0f));
    smokeSystem->setTexture(smokeTexture.id);
    scene.addGpuParticleSystem(smokeSystem);

    // 3. High-density gravity + wind cascade (Additive, right pedestal, 40,000 particles)
    knot::GpuParticleSystemSettings cascadeSettings;
    cascadeSettings.maxParticles = 40000;
    cascadeSettings.emissionRate = 18000.0f;
    cascadeSettings.spawnHalfExtents = glm::vec3(2.2f, 0.4f, 2.2f);
    cascadeSettings.direction = glm::vec3(0.0f, -0.4f, 0.0f);
    cascadeSettings.directionJitter = 0.9f;
    cascadeSettings.speedRange = glm::vec2(1.0f, 3.5f);
    cascadeSettings.lifetimeRange = glm::vec2(1.5f, 2.5f);
    cascadeSettings.gravity = glm::vec3(0.0f, -6.5f, 0.0f);
    cascadeSettings.wind = glm::vec3(2.5f, 0.0f, 0.0f);
    cascadeSettings.drag = 0.15f;
    cascadeSettings.sizeRange = glm::vec2(0.08f, 0.18f);
    cascadeSettings.color = glm::vec4(0.25f, 0.85f, 1.6f, 0.80f);
    cascadeSettings.blendMode = knot::ParticleBlendMode::Additive;

    auto cascadeSystem = std::make_shared<knot::GpuParticleSystem>(cascadeSettings);
    cascadeSystem->seed(303u);
    cascadeSystem->setOrigin(glm::vec3(6.0f, 4.5f, 0.0f));
    cascadeSystem->setTexture(starTexture.id);
    scene.addGpuParticleSystem(cascadeSystem);

    std::vector<EmitterEntry> emitters = {
        {sparkSystem, sparkSettings, fireTexture.id},
        {smokeSystem, smokeSettings, smokeTexture.id},
        {cascadeSystem, cascadeSettings, starTexture.id},
    };

    const std::array<WindPreset, 3> windPresets = {{
        {"Off", glm::vec3(0.0f, 0.0f, 0.0f)},
        {"Breeze", glm::vec3(2.5f, 0.0f, 0.0f)},
        {"Gale", glm::vec3(7.0f, 0.0f, 2.0f)},
    }};
    const std::array<float, 3> rateScales = {0.5f, 1.0f, 2.0f};

    std::size_t windIndex = 1;
    std::size_t rateIndex = 1;
    bool paused = false;
    bool texturesEnabled = true;

    const auto applyDynamicSettings = [&]() {
        const glm::vec3 wind = windPresets[windIndex].force;
        const float rateScale = rateScales[rateIndex];

        for (auto& emitter : emitters) {
            // Preserve maxParticles so interactive toggles never reallocate SSBOs.
            knot::GpuParticleSystemSettings updated = emitter.baseSettings;
            updated.wind = wind;
            updated.emissionRate = emitter.baseSettings.emissionRate * rateScale;
            emitter.system->setSettings(updated);
        }
    };

    applyDynamicSettings();

    auto camera = std::make_shared<knot::MovingCamera>(glm::vec3(0.0f, 2.2f, 14.0f));
    scene.setCamera(camera);

    std::cout << "[Info] GPU Particle Demo loaded (72,000 total capacity: 20k fire + 12k smoke + 40k stars)\n";
    std::cout << "[Info] Controls: WASD=move, Mouse=look, ESC=cursor lock, SPACE=pause/resume, R=reset, "
              << "T=toggle textures, 1=cycle wind, 2=cycle emission rate, 3=burst emit\n";

    std::unordered_map<knot::ScanCode, bool> keyStates;

    bool firstMouse = true;
    float lastX = 1280.0f / 2.0f;
    float lastY = 720.0f / 2.0f;
    bool stop = false;
    int frameCount = 0;

    engine.repeat(1000, PRINT_FPS);

    engine.setEventCallback([&](knot::Event& event) {
        if (event.type == knot::KeyInput) {
            if (event.action == knot::KeyState::PRESS) {
                if (event.key == knot::ScanCode::ESCAPE) {
                    if (!stop) {
                        glfwSetInputMode(engine.getWindow().getHandle(), GLFW_CURSOR, GLFW_CURSOR_NORMAL);
                    } else {
                        glfwSetInputMode(engine.getWindow().getHandle(), GLFW_CURSOR, GLFW_CURSOR_DISABLED);
                        firstMouse = true;
                    }

                    stop = !stop;
                    event.handled = true;
                }

                if (event.key == knot::ScanCode::SPACE) {
                    paused = !paused;

                    for (auto& emitter : emitters) {
                        emitter.system->setPaused(paused);
                    }

                    std::cout << "[Info] GPU particles " << (paused ? "paused" : "resumed") << '\n';
                    event.handled = true;
                }

                if (event.key == knot::ScanCode::R) {
                    for (auto& emitter : emitters) {
                        emitter.system->clear();
                    }

                    std::cout << "[Info] GPU particles reset\n";
                    event.handled = true;
                }

                if (event.key == knot::ScanCode::T) {
                    texturesEnabled = !texturesEnabled;

                    for (auto& emitter : emitters) {
                        emitter.system->setTexture(texturesEnabled ? emitter.textureId : 0);
                    }

                    std::cout << "[Info] Particle textures: " << (texturesEnabled ? "ON (Kenney)" : "OFF (Procedural)") << '\n';
                    event.handled = true;
                }

                if (event.key == knot::ScanCode::NUM_1) {
                    windIndex = (windIndex + 1) % windPresets.size();
                    applyDynamicSettings();
                    std::cout << "[Info] Wind preset: " << windPresets[windIndex].name << '\n';
                    event.handled = true;
                }

                if (event.key == knot::ScanCode::NUM_2) {
                    rateIndex = (rateIndex + 1) % rateScales.size();
                    applyDynamicSettings();
                    std::cout << "[Info] Emission rate scale: " << rateScales[rateIndex] << "x\n";
                    event.handled = true;
                }

                if (event.key == knot::ScanCode::NUM_3) {
                    sparkSystem->emit(4000u);
                    cascadeSystem->emit(4000u);
                    std::cout << "[Info] Emitted 4,000 burst particles to sparks and cascade\n";
                    event.handled = true;
                }

                keyStates[event.key] = true;
            } else if (event.action == knot::KeyState::RELEASE) {
                keyStates[event.key] = false;
            }
        }

        if (event.type == knot::MouseMoved) {
            if (stop) {
                return;
            }

            const float xpos = static_cast<float>(event.x);
            const float ypos = static_cast<float>(event.y);

            if (firstMouse) {
                lastX = xpos;
                lastY = ypos;
                firstMouse = false;
            }

            const float xOffset = xpos - lastX;
            const float yOffset = lastY - ypos;

            lastX = xpos;
            lastY = ypos;

            camera->rotate(xOffset, yOffset);
            event.handled = true;
        }

        if (event.type == knot::EventType::User) {
            switch (event.userCode) {
            case PRINT_FPS: {
                std::cout << "FPS: " << frameCount << "\n";
                frameCount = 0;
                event.handled = true;
                break;
            }
            }
        }
    });

    scene.setUpdateCallback([&](knot::Scene&, float deltaTime) {
        frameCount++;

        if (stop) {
            return;
        }

        glm::vec3 moveDir(0.0f);

        const glm::vec3 front = camera->getFront();
        const glm::vec3 right = camera->getRight();

        if (keyStates[knot::ScanCode::W]) {
            moveDir += front;
        }

        if (keyStates[knot::ScanCode::S]) {
            moveDir -= front;
        }

        if (keyStates[knot::ScanCode::A]) {
            moveDir -= right;
        }

        if (keyStates[knot::ScanCode::D]) {
            moveDir += right;
        }

        if (glm::length(moveDir) > 0.0f) {
            camera->move(glm::normalize(moveDir), deltaTime);
        }
    });

    engine.setScene(scene);

    return engine.run().exitCode();
}
