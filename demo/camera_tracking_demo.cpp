// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 SinokaDev

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <glm/gtc/matrix_transform.hpp>
#include <knot/engine.h>
#include <knot/event.h>
#include <knot/key.h>
#include <knot/post.h>
#include <knot/resources.h>
#include <knot/scene.h>
#include <knot/utility.h>
#include <unordered_map>

int main() {
    knot::Engine engine;

    if (!engine.init(1280, 720, "Knot 3rd-Person Camera Tracking Demo")) {
        return 1;
    }
    knot::post::enableFxaa();
    engine.setClearColor(0.12f, 0.14f, 0.18f, 1.0f);

    knot::Scene scene;
    auto shader = knot::ShaderManager::get().getShader("pbrShader");

    scene.loadHDRMap(knot::getSourceRoot() + "assets/DaySkyHDRI001A_4K_HDR.exr");

    // Floor plane
    auto floorMesh = knot::createPlane(30.0f, 30.0f);
    auto floorMaterial = std::make_shared<knot::PbrMaterial>(shader, glm::vec3(0.28f, 0.30f, 0.34f), 0.05f, 0.85f);
    auto floorModel = std::make_shared<knot::Model>(floorMesh, floorMaterial);
    auto floorObj = std::make_shared<knot::Object>(floorModel);
    floorObj->rotation = glm::quat(glm::vec3(glm::radians(-90.0f), 0.0f, 0.0f));
    scene.getObjectManager().registerObject(floorObj);

    // Reference pillars so movement is clearly visible
    auto pillarMesh = knot::createCube();
    auto pillarMaterial = std::make_shared<knot::PbrMaterial>(shader, glm::vec3(0.45f, 0.50f, 0.58f), 0.1f, 0.6f);
    auto pillarModel = std::make_shared<knot::Model>(pillarMesh, pillarMaterial);

    const glm::vec3 pillarPositions[] = {
        glm::vec3(-5.0f, 1.0f, -5.0f),
        glm::vec3(5.0f, 1.0f, -5.0f),
        glm::vec3(-5.0f, 1.0f, 5.0f),
        glm::vec3(5.0f, 1.0f, 5.0f),
    };
    for (const auto& pos : pillarPositions) {
        auto pillar = std::make_shared<knot::Object>(pillarModel);
        pillar->position = pos;
        pillar->scale = glm::vec3(1.0f, 2.0f, 1.0f);
        scene.getObjectManager().registerObject(pillar);
    }

    // Player box
    auto playerMesh = knot::createCube();
    auto playerMaterial = std::make_shared<knot::PbrMaterial>(shader, glm::vec3(0.20f, 0.65f, 0.90f), 0.2f, 0.4f);
    auto playerModel = std::make_shared<knot::Model>(playerMesh, playerMaterial);
    auto player = std::make_shared<knot::Object>(playerModel);
    player->position = glm::vec3(0.0f, 0.5f, 0.0f);
    scene.getObjectManager().registerObject(player);

    // Lighting
    auto dirLight = std::make_shared<knot::DirLight>();
    dirLight->rotation = glm::quat(glm::vec3(glm::radians(50.0f), glm::radians(-30.0f), 0.0f));
    dirLight->ambient = glm::vec3(0.2f);
    dirLight->diffuse = glm::vec3(1.0f);
    dirLight->specular = glm::vec3(1.0f);
    scene.getLightManager().registerLight(dirLight);

    // 3rd-person camera
    auto camera = std::make_shared<knot::PerspectiveCamera>(glm::vec3(0.0f, 2.0f, 5.0f));
    scene.setCamera(camera);

    float yaw = 0.0f;
    float pitch = 20.0f;
    float distance = 6.0f;
    float lag = 0.15f;
    bool movingCameraMode = false;
    bool firstMouse = true;
    double lastMouseX = 0.0;
    double lastMouseY = 0.0;
    std::unordered_map<knot::ScanCode, bool> keys;

    GLFWwindow* windowHandle = engine.getWindow().getHandle();

    engine.setEventCallback([&](knot::Event& event) {
        if (event.type == knot::KeyInput) {
            if (event.action == knot::KeyState::PRESS) {
                if (event.key == knot::ScanCode::ESCAPE) {
                    movingCameraMode = !movingCameraMode;
                    firstMouse = true;
                    glfwSetInputMode(windowHandle, GLFW_CURSOR, movingCameraMode ? GLFW_CURSOR_DISABLED : GLFW_CURSOR_NORMAL);
                    event.handled = true;
                    return;
                }
                keys[event.key] = true;
            } else if (event.action == knot::KeyState::RELEASE) {
                keys[event.key] = false;
            }
        } else if (event.type == knot::MouseMoved && movingCameraMode) {
            if (firstMouse) {
                lastMouseX = event.x;
                lastMouseY = event.y;
                firstMouse = false;
            } else {
                const float sensitivity = 0.15f;
                const float dx = static_cast<float>(event.x - lastMouseX) * sensitivity;
                const float dy = static_cast<float>(event.y - lastMouseY) * sensitivity;
                lastMouseX = event.x;
                lastMouseY = event.y;

                yaw -= dx;
                pitch = std::clamp(pitch + dy, -80.0f, 80.0f);
            }
            event.handled = true;
        }
    });

    scene.setUpdateCallback([&](knot::Scene&, float deltaTime) {
        const float yawRad = glm::radians(yaw);
        const glm::vec3 forward(-std::sin(yawRad), 0.0f, -std::cos(yawRad));
        const glm::vec3 right(std::cos(yawRad), 0.0f, -std::sin(yawRad));

        glm::vec3 moveDir(0.0f);
        if (keys[knot::ScanCode::W]) {
            moveDir += forward;
        }
        if (keys[knot::ScanCode::S]) {
            moveDir -= forward;
        }
        if (keys[knot::ScanCode::D]) {
            moveDir += right;
        }
        if (keys[knot::ScanCode::A]) {
            moveDir -= right;
        }

        if (glm::length(moveDir) > 0.0f) {
            const float moveSpeed = 6.0f;
            player->position += glm::normalize(moveDir) * moveSpeed * deltaTime;
        }
        player->rotation = glm::quat(glm::vec3(0.0f, yawRad, 0.0f));

        const glm::vec3 camDir = knot::utility::getDirectionFromAngles(yaw, pitch);
        knot::utility::cameraObjectTracking(camera.get(), player.get(), distance, camDir, glm::vec3(0.0f, 0.5f, 0.0f), lag, deltaTime);
    });

    engine.setRenderLoopCallback([&](float) {
        char lagLabel[64];
        std::snprintf(lagLabel, sizeof(lagLabel), "Follow Lag: %.2f s | ESC: camera %s", lag, movingCameraMode ? "ON" : "OFF");
        knot::utility::drawText(16, 16, lagLabel);
        knot::utility::drawSlider(windowHandle, 16, 40, 220, lag, 0.0f, 2.0f);
    });

    engine.setScene(scene);
    auto runResult = engine.run();
    return runResult ? 0 : 1;
}
