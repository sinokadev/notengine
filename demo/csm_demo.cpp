// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 SinokaDev

#include <knot/engine.h>
#include <knot/post.h>
#include <knot/resources.h>
#include <knot/scene.h>
#include <knot/state.h>
#include <knot/utility.h>
#include <GLFW/glfw3.h>

#include <iomanip>
#include <cmath>
#include <iostream>
#include <memory>
#include <sstream>
#include <unordered_map>

namespace {

enum UserEventType : uint32_t { PRINT_FPS };

void addBox(knot::Scene& scene, const std::shared_ptr<knot::Mesh>& mesh, const std::shared_ptr<knot::Shader>& shader, const glm::vec3& position,
            const glm::vec3& scale, const glm::vec3& color) {
    auto material = std::make_shared<knot::PbrMaterial>(shader, color, 0.15f, 0.7f);
    auto object = std::make_shared<knot::Object>(mesh, material);
    object->position = position;
    object->scale = scale;
    scene.getObjectManager().registerObject(object);
}

void addSphere(knot::Scene& scene, const std::shared_ptr<knot::Mesh>& mesh, const std::shared_ptr<knot::Shader>& shader, const glm::vec3& position,
               float radius, const glm::vec3& color) {
    auto material = std::make_shared<knot::PbrMaterial>(shader, color, 0.2f, 0.55f);
    auto object = std::make_shared<knot::Object>(mesh, material);
    object->position = position;
    object->scale = glm::vec3(radius);
    scene.getObjectManager().registerObject(object);
}

} // namespace

int main() {
    knot::EngineConfig config;
    config.dir_shadow_res = 2048;
    config.dir_shadow_cascade_count = 4;

    knot::Engine engine;
    if (!engine.init(1280, 720, "Not Engine | CSM Cascade Demo", config))
        return 1;
    knot::post::enableFxaa();

    glfwSetInputMode(engine.getWindow().getHandle(), GLFW_CURSOR, GLFW_CURSOR_DISABLED);

    engine.getWindow().disableVsync();
    engine.setClearColor(0.08f, 0.10f, 0.14f, 1.0f);

    knot::runtime_settings.shadow = true;
    knot::runtime_settings.csm = true;
    knot::runtime_settings.pcss = false;
    knot::runtime_settings.dir_shadow_cascade_split_lambda = 0.65f;

    knot::Scene scene;
    scene.loadHDRMap(knot::getSourceRoot() + "assets/DaySkyHDRI015A_2K_HDR.hdr");

    auto shader = knot::ShaderManager::get().getShader("pbrShader");
    if (!shader)
        return 1;

    auto groundMesh = knot::createPlane(180.0f, 180.0f);
    auto groundMaterial = std::make_shared<knot::PbrMaterial>(shader, glm::vec3(0.72f, 0.76f, 0.82f), 0.1f, 0.85f);
    auto ground = std::make_shared<knot::Object>(groundMesh, groundMaterial);
    ground->position = glm::vec3(0.0f, 0.0f, 0.0f);
    ground->rotation = glm::angleAxis(-glm::half_pi<float>(), glm::vec3(1.0f, 0.0f, 0.0f));
    scene.getObjectManager().registerObject(ground);

    auto cubeMesh = knot::createCube();
    auto sphereMesh = knot::createSphere(32, 24);
    for (int zIndex = -5; zIndex <= 5; ++zIndex) {
        for (int xIndex = -8; xIndex <= 8; ++xIndex) {
            const float x = static_cast<float>(xIndex) * 4.0f;
            const float z = static_cast<float>(zIndex) * 8.0f;
            const float height = 1.2f + std::fmod(static_cast<float>(std::abs(xIndex * 7 + zIndex * 13)), 5.0f) * 0.55f;
            addBox(scene, cubeMesh, shader, glm::vec3(x, height * 0.5f, z), glm::vec3(1.2f, height, 1.2f),
                   glm::vec3(0.35f + (xIndex + 8) * 0.015f, 0.42f, 0.58f));

            if ((std::abs(xIndex) + std::abs(zIndex)) % 2 == 0) {
                addSphere(scene, sphereMesh, shader, glm::vec3(x + 2.0f, height + 0.8f, z),
                          0.55f + 0.08f * std::fmod(static_cast<float>(std::abs(zIndex)), 3.0f), glm::vec3(0.85f, 0.55f, 0.25f));
            }
        }
    }

    addBox(scene, cubeMesh, shader, glm::vec3(39.0f, 1.2f, -10.0f), glm::vec3(1.2f, 0.5f, 140.0f), glm::vec3(0.82f, 0.32f, 0.18f));

    auto dirLight = std::make_shared<knot::DirLight>(glm::vec3(0.7f, -0.25f, 0.7f), glm::vec3(0.08f), glm::vec3(1.0f, 0.98f, 0.92f), glm::vec3(1.0f));
    scene.getLightManager().registerLight(dirLight);

    auto camera = std::make_shared<knot::MovingCamera>(glm::vec3(34.0f, 4.5f, 60.0f), 55.0f);
    camera->rotate(0.0f, -12.0f);
    scene.setCamera(camera);

    std::unordered_map<knot::ScanCode, bool> keys;
    bool cursorCaptured = true;
    int frameCount = 0;
    int fps = 0;
    double lastX = static_cast<double>(engine.getWindow().getFramebufferWidth()) * 0.5;
    double lastY = static_cast<double>(engine.getWindow().getFramebufferHeight()) * 0.5;

    const auto updateTitle = [&] {
        std::ostringstream ss;
        ss << "Not Engine | CSM Demo | FPS " << fps << " | CSM " << (knot::runtime_settings.csm ? "ON (C)" : "OFF (C)") << " | PCSS "
           << (knot::runtime_settings.pcss ? "ON (P)" : "OFF (P)") << " | Split Lambda " << std::fixed << std::setprecision(2)
           << knot::runtime_settings.dir_shadow_cascade_split_lambda << " ([/])";
        glfwSetWindowTitle(engine.getWindow().getHandle(), ss.str().c_str());
    };
    updateTitle();
    engine.repeat(1000, PRINT_FPS);

    std::cout << "=== CSM Demo ===\n"
              << "C: Toggle CSM (4 cascades vs cascade 0)\n"
              << "P: Toggle PCSS\n"
              << "[/]: Decrease / increase cascade split lambda\n"
              << "WASD: Move | Q/E: Down/Up | Mouse: Look | ESC: Toggle cursor\n";

    engine.setEventCallback([&](knot::Event& event) {
        if (event.type == knot::EventType::User && event.userCode == PRINT_FPS) {
            fps = frameCount;
            frameCount = 0;
            updateTitle();
            std::cout << "FPS: " << fps << " | CSM: " << (knot::runtime_settings.csm ? "ON" : "OFF")
                      << " | Objects: " << scene.getObjectManager().getObjects().size() << "\n";
            event.handled = true;
        } else if (event.type == knot::KeyInput) {
            if (event.action == knot::KeyState::PRESS) {
                if (event.key == knot::ScanCode::ESCAPE) {
                    cursorCaptured = !cursorCaptured;
                    glfwSetInputMode(engine.getWindow().getHandle(), GLFW_CURSOR, cursorCaptured ? GLFW_CURSOR_DISABLED : GLFW_CURSOR_NORMAL);
                    event.handled = true;
                } else if (event.key == knot::ScanCode::C) {
                    knot::runtime_settings.csm = !knot::runtime_settings.csm;
                    updateTitle();
                } else if (event.key == knot::ScanCode::P) {
                    knot::runtime_settings.pcss = !knot::runtime_settings.pcss;
                    updateTitle();
                } else if (event.key == knot::ScanCode::LEFTBRACKET) {
                    knot::runtime_settings.dir_shadow_cascade_split_lambda =
                        std::max(0.0f, knot::runtime_settings.dir_shadow_cascade_split_lambda - 0.05f);
                    updateTitle();
                } else if (event.key == knot::ScanCode::RIGHTBRACKET) {
                    knot::runtime_settings.dir_shadow_cascade_split_lambda =
                        std::min(1.0f, knot::runtime_settings.dir_shadow_cascade_split_lambda + 0.05f);
                    updateTitle();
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
        ++frameCount;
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
            moveDirection += camera->getUp();
        if (keys[knot::ScanCode::Q])
            moveDirection -= camera->getUp();

        if (glm::length(moveDirection) > 0.0001f)
            camera->move(glm::normalize(moveDirection), 8.0f * deltaTime);
    });

    engine.setRenderLoopCallback([&](float) {
        knot::utility::drawText(12, 12, "FPS: " + std::to_string(fps));
        knot::utility::drawText(12, 32,
                                "CSM: " + std::string(knot::runtime_settings.csm ? "ON (C)" : "OFF (C)") +
                                    "  PCSS: " + std::string(knot::runtime_settings.pcss ? "ON (P)" : "OFF (P)") +
                                    "  Objects: " + std::to_string(scene.getObjectManager().getObjects().size()));
        knot::utility::drawText(12, 52, "Split Lambda: " + std::to_string(knot::runtime_settings.dir_shadow_cascade_split_lambda));
    });

    engine.setScene(scene);
    auto _runResult = engine.run();
    return _runResult ? 0 : 1;
}
