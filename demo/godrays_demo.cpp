// SPDX-License-Identifier: CC0 or Unlicense
// Copyright 2026 SinokaDev

#include <glm/gtc/constants.hpp>
#include <glm/gtc/quaternion.hpp>
#include <knot/engine.h>
#include <knot/post.h>
#include <knot/renderer.h>
#include <knot/resources.h>
#include <knot/scene.h>
#include <knot/state.h>
#include <knot/utility.h>
#include <GLFW/glfw3.h>

#include <algorithm>
#include <cmath>
#include <iostream>
#include <memory>
#include <unordered_map>

namespace {

void addBox(knot::Scene& scene, const std::shared_ptr<knot::Mesh>& cube, const std::shared_ptr<knot::Material>& material, const glm::vec3& position,
            const glm::vec3& scale) {
    auto object = std::make_shared<knot::Object>(cube, material);
    object->position = position;
    object->scale = scale;
    scene.getObjectManager().registerObject(object);
}

} // namespace

int main() {
    knot::Engine engine;
    if (!engine.init(1280, 720, "Not Engine | God Rays Demo")) {
        return 1;
    }

    glfwSetInputMode(engine.getWindow().getHandle(), GLFW_CURSOR, GLFW_CURSOR_DISABLED);
    engine.setClearColor(0.02f, 0.03f, 0.05f, 1.0f);
    knot::runtime_settings.skymap = true;
    knot::runtime_settings.ssao = true;
    knot::runtime_settings.ssgi = false;
    knot::runtime_settings.ambient = 10.0f;

    knot::post::GodRaysOptions godRaysOptions;
    godRaysOptions.density = 0.96f;
    godRaysOptions.decay = 0.965f;
    godRaysOptions.weight = 0.09f;
    godRaysOptions.exposure = 0.72f;
    godRaysOptions.threshold = 0.16f;

    knot::post::BloomOptions bloomOptions;
    bloomOptions.threshold = 1.45f;
    bloomOptions.knee = 0.35f;
    bloomOptions.intensity = 0.018f;

    knot::post::VignetteOptions vignetteOptions;
    vignetteOptions.intensity = 0.55f;
    vignetteOptions.radius = 0.78f;
    vignetteOptions.softness = 0.45f;

    knot::post::enableGodRays(godRaysOptions);
    knot::post::enableBloom(bloomOptions);
    knot::post::enableVignette(vignetteOptions);
    knot::post::enableFxaa();

    bool godRaysEnabled = true;
    bool bloomEnabled = true;
    bool vignetteEnabled = true;
    bool fxaaEnabled = true;

    knot::Scene scene;
    scene.loadHDRMap(knot::getSourceRoot() + "assets/DaySkyHDRI015A_2K_HDR.hdr");

    float sunAzimuth = 0.0f;
    float sunElevation = 0.26f;
    const auto computeLightDirection = [](float azimuth, float elevation) {
        const glm::vec3 toSun(std::sin(azimuth) * std::cos(elevation), std::sin(elevation), -std::cos(azimuth) * std::cos(elevation));
        return glm::normalize(-toSun);
    };

    auto sunLight = std::make_shared<knot::DirLight>(computeLightDirection(sunAzimuth, sunElevation), glm::vec3(0.06f, 0.06f, 0.08f),
                                                     glm::vec3(1.0f, 0.86f, 0.58f), glm::vec3(1.0f, 0.92f, 0.78f));
    sunLight->intensity = 1.0f;
    scene.getLightManager().registerLight(sunLight);

    auto& shaderManager = knot::ShaderManager::get();
    auto pbrShader = shaderManager.getShader("pbrShader");
    if (!pbrShader) {
        std::cerr << "[Error] Failed to load the PBR shader.\n";
        return 1;
    }

    auto floorMaterial = std::make_shared<knot::PbrMaterial>(pbrShader, glm::vec3(0.08f, 0.085f, 0.095f), 0.1f, 0.85f);
    auto pillarMaterial = std::make_shared<knot::PbrMaterial>(pbrShader, glm::vec3(0.11f, 0.115f, 0.13f), 0.15f, 0.78f);
    auto accentMaterial = std::make_shared<knot::PbrMaterial>(pbrShader, glm::vec3(0.55f, 0.58f, 0.65f), 0.82f, 0.22f);

    auto plane = knot::createPlane(40.0f, 40.0f);
    auto floorObj = std::make_shared<knot::Object>(plane, floorMaterial);
    floorObj->rotation = glm::angleAxis(-glm::half_pi<float>(), glm::vec3(1.0f, 0.0f, 0.0f));
    scene.getObjectManager().registerObject(floorObj);

    auto cube = knot::createCube();

    // Colonnade pillars and crossbeams forming light shafts against the sky.
    for (int i = -4; i <= 4; ++i) {
        if (i == 0) {
            continue;
        }
        const float x = static_cast<float>(i) * 1.45f;
        addBox(scene, cube, pillarMaterial, {x, 3.2f, -3.5f}, {0.55f, 6.4f, 0.55f});
    }

    // Slotted pergola beams overhead.
    for (int i = 0; i < 6; ++i) {
        const float z = -1.0f - static_cast<float>(i) * 1.15f;
        addBox(scene, cube, pillarMaterial, {0.0f, 6.3f, z}, {13.5f, 0.35f, 0.35f});
    }

    // Distant arch / window frame to break up the central sun disc.
    addBox(scene, cube, pillarMaterial, {-1.6f, 2.8f, -8.5f}, {0.75f, 5.6f, 0.75f});
    addBox(scene, cube, pillarMaterial, {1.6f, 2.8f, -8.5f}, {0.75f, 5.6f, 0.75f});
    addBox(scene, cube, pillarMaterial, {0.0f, 5.4f, -8.5f}, {4.0f, 0.75f, 0.75f});
    addBox(scene, cube, pillarMaterial, {0.0f, 3.1f, -8.5f}, {0.32f, 4.2f, 0.32f});
    addBox(scene, cube, pillarMaterial, {0.0f, 3.2f, -8.5f}, {2.6f, 0.28f, 0.28f});

    // Metallic sphere in the foreground to catch rim light and ground reflections.
    auto sphere = knot::createSphere(32, 24);
    auto centerSphere = std::make_shared<knot::Object>(sphere, accentMaterial);
    centerSphere->position = glm::vec3(0.0f, 1.05f, -1.5f);
    centerSphere->scale = glm::vec3(1.05f);
    scene.getObjectManager().registerObject(centerSphere);

    auto camera = std::make_shared<knot::MovingCamera>(glm::vec3(0.0f, 1.85f, 7.5f), 55.0f);
    camera->rotate(0.0f, 45.0f);
    scene.setCamera(camera);

    std::unordered_map<knot::ScanCode, bool> keys;
    bool cursorCaptured = true;
    double lastX = static_cast<double>(engine.getWindow().getFramebufferWidth()) * 0.5;
    double lastY = static_cast<double>(engine.getWindow().getFramebufferHeight()) * 0.5;

    std::cout << "God Rays demo: colonnade & slotted arch occluding the sky.\n"
                 "WASD: move | Q/E: down/up | Arrow keys: move sun | G: God Rays | B: Bloom | V: Vignette | F: FXAA | ESC: cursor\n";

    engine.setEventCallback([&](knot::Event& event) {
        if (event.type == knot::KeyInput) {
            if (event.action == knot::KeyState::PRESS) {
                if (event.key == knot::ScanCode::ESCAPE) {
                    cursorCaptured = !cursorCaptured;
                    glfwSetInputMode(engine.getWindow().getHandle(), GLFW_CURSOR, cursorCaptured ? GLFW_CURSOR_DISABLED : GLFW_CURSOR_NORMAL);
                    event.handled = true;
                } else if (event.key == knot::ScanCode::G) {
                    godRaysEnabled = !godRaysEnabled;
                    if (godRaysEnabled) {
                        knot::post::enableGodRays(godRaysOptions);
                    } else {
                        knot::post::disableGodRays();
                    }
                    std::cout << "God Rays: " << (godRaysEnabled ? "ON" : "OFF") << '\n';
                    event.handled = true;
                } else if (event.key == knot::ScanCode::B) {
                    bloomEnabled = !bloomEnabled;
                    if (bloomEnabled) {
                        knot::post::enableBloom(bloomOptions);
                    } else {
                        knot::post::disableBloom();
                    }
                    std::cout << "Bloom: " << (bloomEnabled ? "ON" : "OFF") << '\n';
                    event.handled = true;
                } else if (event.key == knot::ScanCode::V) {
                    vignetteEnabled = !vignetteEnabled;
                    if (vignetteEnabled) {
                        knot::post::enableVignette(vignetteOptions);
                    } else {
                        knot::post::disableVignette();
                    }
                    std::cout << "Vignette: " << (vignetteEnabled ? "ON" : "OFF") << '\n';
                    event.handled = true;
                } else if (event.key == knot::ScanCode::F) {
                    fxaaEnabled = !fxaaEnabled;
                    if (fxaaEnabled) {
                        knot::post::enableFxaa();
                    } else {
                        knot::post::disableFxaa();
                    }
                    std::cout << "FXAA: " << (fxaaEnabled ? "ON" : "OFF") << '\n';
                    event.handled = true;
                }
                keys[event.key] = true;
            } else if (event.action == knot::KeyState::RELEASE) {
                keys[event.key] = false;
            }
        } else if (event.type == knot::MouseMoved && cursorCaptured) {
            const float xOffset = static_cast<float>(event.x - lastX);
            const float yOffset = static_cast<float>(lastY - event.y);
            lastX = event.x;
            lastY = event.y;
            camera->rotate(xOffset, yOffset);
            event.handled = true;
        }
    });

    scene.setUpdateCallback([&](knot::Scene&, float deltaTime) {
        glm::vec3 moveDirection(0.0f);
        if (keys[knot::ScanCode::W])
            moveDirection += camera->getFront();
        if (keys[knot::ScanCode::S])
            moveDirection -= camera->getFront();
        if (keys[knot::ScanCode::A])
            moveDirection -= camera->getRight();
        if (keys[knot::ScanCode::D])
            moveDirection += camera->getRight();
        if (keys[knot::ScanCode::E])
            moveDirection.y += 1.0f;
        if (keys[knot::ScanCode::Q])
            moveDirection.y -= 1.0f;
        if (glm::length(moveDirection) > 0.0f)
            camera->move(glm::normalize(moveDirection), deltaTime);

        const float sunSpeed = 0.0008f * deltaTime;
        bool sunMoved = false;
        if (keys[knot::ScanCode::LEFT]) {
            sunAzimuth -= sunSpeed;
            sunMoved = true;
        }
        if (keys[knot::ScanCode::RIGHT]) {
            sunAzimuth += sunSpeed;
            sunMoved = true;
        }
        if (keys[knot::ScanCode::UP]) {
            sunElevation = std::clamp(sunElevation + sunSpeed, 0.05f, 1.2f);
            sunMoved = true;
        }
        if (keys[knot::ScanCode::DOWN]) {
            sunElevation = std::clamp(sunElevation - sunSpeed, 0.05f, 1.2f);
            sunMoved = true;
        }
        if (sunMoved) {
            sunLight->rotation = knot::lookRotation(computeLightDirection(sunAzimuth, sunElevation));
        }
    });

    engine.setScene(scene);
    auto _runResult = engine.run();
    return _runResult ? 0 : 1;
}
