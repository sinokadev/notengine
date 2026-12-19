// SPDX-License-Identifier: Apache-2.0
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

#include <iostream>
#include <memory>
#include <string>
#include <unordered_map>

namespace {

void addRoomPlane(knot::Scene& scene, const std::shared_ptr<knot::Mesh>& plane, const std::shared_ptr<knot::Shader>& shader,
                  const glm::vec3& position, const glm::quat& rotation, const glm::vec3& color) {
    auto material = std::make_shared<knot::PbrMaterial>(shader, color, 0.0f, 0.85f);
    auto object = std::make_shared<knot::Object>(plane, material);
    object->position = position;
    object->rotation = rotation;
    scene.getObjectManager().registerObject(object);
}

void addBlock(knot::Scene& scene, const std::shared_ptr<knot::Mesh>& cube, const std::shared_ptr<knot::Shader>& shader, const glm::vec3& position,
              const glm::vec3& scale, const glm::vec3& color) {
    auto material = std::make_shared<knot::PbrMaterial>(shader, color, 0.0f, 0.9f);
    auto object = std::make_shared<knot::Object>(cube, material);
    object->position = position;
    object->scale = scale;
    scene.getObjectManager().registerObject(object);
}

} // namespace

int main() {
    knot::Engine engine;
    if (!engine.init(1280, 720, "Not Engine | SSGI Color Bleed Demo"))
        return 1;
    knot::post::enableFxaa();

    glfwSetInputMode(engine.getWindow().getHandle(), GLFW_CURSOR, GLFW_CURSOR_DISABLED);
    engine.setClearColor(0.025f, 0.03f, 0.04f, 1.0f);

    knot::runtime_settings.ssgi = true;
    knot::runtime_settings.ssao = false;
    knot::runtime_settings.skymap = false;
    knot::runtime_settings.ambient = 0.08f;
    knot::runtime_settings.ssgi_intensity = 1.6f;
    knot::runtime_settings.ssgi_radius = 2.0f;

    knot::Scene scene;

    auto shader = knot::ShaderManager::get().getShader("pbrShader");
    if (!shader) {
        std::cerr << "[Error] Failed to create the PBR shader\n";
        return 1;
    }

    // Cornell-box layout: saturated side walls light the neutral floor and blocks via screen-space bounce.
    auto floorPlane = knot::createPlane(6.0f, 8.0f);
    auto wallPlane = knot::createPlane(8.0f, 4.0f);
    addRoomPlane(scene, floorPlane, shader, {0.0f, 0.0f, 0.0f}, glm::angleAxis(-glm::half_pi<float>(), glm::vec3(1, 0, 0)), {0.82f, 0.82f, 0.82f});
    addRoomPlane(scene, floorPlane, shader, {0.0f, 4.0f, 0.0f}, glm::angleAxis(glm::half_pi<float>(), glm::vec3(1, 0, 0)), {0.72f, 0.72f, 0.72f});
    addRoomPlane(scene, wallPlane, shader, {0.0f, 2.0f, -4.0f}, glm::quat(1, 0, 0, 0), {0.82f, 0.82f, 0.82f});
    addRoomPlane(scene, wallPlane, shader, {-3.0f, 2.0f, 0.0f}, glm::angleAxis(glm::half_pi<float>(), glm::vec3(0, 1, 0)), {0.95f, 0.025f, 0.008f});
    addRoomPlane(scene, wallPlane, shader, {3.0f, 2.0f, 0.0f}, glm::angleAxis(-glm::half_pi<float>(), glm::vec3(0, 1, 0)), {0.008f, 0.035f, 0.95f});

    auto cube = knot::createCube();
    addBlock(scene, cube, shader, {-1.05f, 0.65f, -1.0f}, {1.2f, 1.3f, 1.2f}, {0.9f, 0.9f, 0.9f});
    addBlock(scene, cube, shader, {1.05f, 0.48f, -2.2f}, {0.9f, 0.96f, 0.9f}, {0.92f, 0.92f, 0.92f});
    addBlock(scene, cube, shader, {0.0f, 0.12f, -0.3f}, {0.42f, 0.24f, 0.42f}, {0.85f, 0.85f, 0.85f});

    auto light = std::make_shared<knot::PbrPointLight>(glm::vec3(0.0f, 3.25f, 1.0f), glm::vec3(1.0f, 0.94f, 0.82f), 24.0f);
    light->castsShadow = false;
    scene.getLightManager().registerLight(light);

    auto camera = std::make_shared<knot::MovingCamera>(glm::vec3(0.0f, 2.0f, 7.5f), 50.0f);
    scene.setCamera(camera);

    std::unordered_map<knot::ScanCode, bool> keys;
    bool cursorCaptured = true;
    double lastX = static_cast<double>(engine.getWindow().getFramebufferWidth()) * 0.5;
    double lastY = static_cast<double>(engine.getWindow().getFramebufferHeight()) * 0.5;

    const auto updateTitle = [&] {
        const std::string title = std::string("Not Engine | SSGI Color Bleed Demo | GI ") + (knot::runtime_settings.ssgi ? "ON (G)" : "OFF (G)") +
                                  " | SSAO " + (knot::runtime_settings.ssao ? "ON (O)" : "OFF (O)");
        glfwSetWindowTitle(engine.getWindow().getHandle(), title.c_str());
    };
    updateTitle();

    std::cout << "Saturated red/blue Cornell walls bounce colored light onto the neutral floor and blocks.\n"
                 "G: toggle SSGI | O: toggle SSAO | WASD: move | Q/E: down/up | mouse: look | ESC: cursor\n";

    engine.setEventCallback([&](knot::Event& event) {
        if (event.type == knot::KeyInput) {
            if (event.action == knot::KeyState::PRESS) {
                if (event.key == knot::ScanCode::ESCAPE) {
                    cursorCaptured = !cursorCaptured;
                    glfwSetInputMode(engine.getWindow().getHandle(), GLFW_CURSOR, cursorCaptured ? GLFW_CURSOR_DISABLED : GLFW_CURSOR_NORMAL);
                    event.handled = true;
                } else if (event.key == knot::ScanCode::G) {
                    knot::runtime_settings.ssgi = !knot::runtime_settings.ssgi;
                    updateTitle();
                    std::cout << "SSGI: " << (knot::runtime_settings.ssgi ? "ON\n" : "OFF\n");
                    event.handled = true;
                } else if (event.key == knot::ScanCode::O) {
                    knot::runtime_settings.ssao = !knot::runtime_settings.ssao;
                    updateTitle();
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
    });

    engine.setScene(scene);
    auto _runResult = engine.run();
    return _runResult ? 0 : 1;
}
