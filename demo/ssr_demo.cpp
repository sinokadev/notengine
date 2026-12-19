// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 SinokaDev

#include <glm/gtc/constants.hpp>
#include <glm/gtc/quaternion.hpp>
#include <knot/engine.h>
#include <knot/post.h>
#include <knot/resources.h>
#include <knot/scene.h>
#include <knot/state.h>
#include <knot/utility.h>
#include <knot/utility/debug_ui.h>
#include <GLFW/glfw3.h>

#include <iostream>
#include <memory>
#include <unordered_map>

namespace {

void addPlane(knot::Scene& scene, const std::shared_ptr<knot::Mesh>& mesh, const std::shared_ptr<knot::Shader>& shader, const glm::vec3& position,
              const glm::quat& rotation, const glm::vec3& color, float metallic, float roughness) {
    auto material = std::make_shared<knot::PbrMaterial>(shader, color, metallic, roughness);
    auto object = std::make_shared<knot::Object>(mesh, material);
    object->position = position;
    object->rotation = rotation;
    scene.getObjectManager().registerObject(object);
}

void addSphere(knot::Scene& scene, const std::shared_ptr<knot::Mesh>& mesh, const std::shared_ptr<knot::Shader>& shader, const glm::vec3& position,
               float radius, const glm::vec3& color, float metallic, float roughness) {
    auto material = std::make_shared<knot::PbrMaterial>(shader, color, metallic, roughness);
    auto object = std::make_shared<knot::Object>(mesh, material);
    object->position = position;
    object->scale = glm::vec3(radius);
    scene.getObjectManager().registerObject(object);
}

void addBlock(knot::Scene& scene, const std::shared_ptr<knot::Mesh>& mesh, const std::shared_ptr<knot::Shader>& shader, const glm::vec3& position,
              const glm::vec3& scale, const glm::vec3& color, float metallic, float roughness) {
    auto material = std::make_shared<knot::PbrMaterial>(shader, color, metallic, roughness);
    auto object = std::make_shared<knot::Object>(mesh, material);
    object->position = position;
    object->scale = scale;
    scene.getObjectManager().registerObject(object);
}

} // namespace

int main() {
    knot::Engine engine;
    if (!engine.init(1280, 720, "Not Engine | SSR Showcase"))
        return 1;
    knot::post::enableFxaa();

    engine.setClearColor(0.025f, 0.035f, 0.055f, 1.0f);
    knot::runtime_settings.ssr = true;
    knot::runtime_settings.ssr_debug_view = false;
    knot::runtime_settings.ssr_intensity = 1.0f;
    knot::runtime_settings.ssr_max_distance = 30.0f;
    knot::runtime_settings.ssr_full_resolution = true;
    knot::runtime_settings.ssgi = false;
    knot::runtime_settings.ssao = false;
    knot::runtime_settings.reflection_probe = false;
    knot::runtime_settings.skymap = true;
    knot::runtime_settings.ambient = 1.0f;

    knot::Scene scene;
    scene.loadHDRMap(knot::getSourceRoot() + "assets/DaySkyHDRI001A_4K_HDR.exr");

    auto shader = knot::ShaderManager::get().getShader("pbrShader");
    if (!shader) {
        std::cerr << "[Error] Failed to create the PBR shader\n";
        return 1;
    }

    auto plane = knot::createPlane(12.0f, 12.0f);
    auto cube = knot::createCube();
    auto sphere = knot::createSphere(40, 28);

    // The low-roughness metal floor reflects the saturated objects across its
    // surface; the bright back wall and room lights provide clear screen hits.
    addPlane(scene, plane, shader, {0.0f, 0.0f, -1.0f}, glm::angleAxis(-glm::half_pi<float>(), glm::vec3(1, 0, 0)), {0.72f, 0.76f, 0.82f}, 0.88f,
             0.0f);
    addPlane(scene, plane, shader, {0.0f, 3.2f, -6.0f}, glm::quat(1, 0, 0, 0), {0.24f, 0.29f, 0.38f}, 0.0f, 0.72f);
    addPlane(scene, plane, shader, {-6.0f, 3.2f, -1.0f}, glm::angleAxis(glm::half_pi<float>(), glm::vec3(0, 1, 0)), {0.55f, 0.08f, 0.045f}, 0.0f,
             0.8f);
    addPlane(scene, plane, shader, {6.0f, 3.2f, -1.0f}, glm::angleAxis(-glm::half_pi<float>(), glm::vec3(0, 1, 0)), {0.035f, 0.12f, 0.58f}, 0.0f,
             0.8f);

    addSphere(scene, sphere, shader, {-2.6f, 1.0f, -3.2f}, 0.82f, {0.95f, 0.12f, 0.045f}, 0.55f, 0.16f);
    addSphere(scene, sphere, shader, {0.0f, 1.05f, -3.5f}, 0.88f, {0.88f, 0.91f, 0.98f}, 0.96f, 0.045f);
    addSphere(scene, sphere, shader, {2.6f, 1.0f, -3.2f}, 0.82f, {0.035f, 0.24f, 0.98f}, 0.55f, 0.16f);

    addBlock(scene, cube, shader, {-4.0f, 1.05f, -4.7f}, {0.8f, 2.1f, 0.8f}, {0.95f, 0.46f, 0.035f}, 0.25f, 0.22f);
    addBlock(scene, cube, shader, {4.0f, 1.05f, -4.7f}, {0.8f, 2.1f, 0.8f}, {0.12f, 0.92f, 0.27f}, 0.25f, 0.22f);
    addBlock(scene, cube, shader, {0.0f, 0.22f, -2.1f}, {5.4f, 0.44f, 0.42f}, {0.68f, 0.73f, 0.82f}, 0.8f, 0.12f);

    auto keyLight = std::make_shared<knot::PbrPointLight>(glm::vec3(0.0f, 4.7f, -1.2f), glm::vec3(1.0f, 0.84f, 0.67f), 38.0f);
    keyLight->castsShadow = false;
    scene.getLightManager().registerLight(keyLight);
    auto fillLight = std::make_shared<knot::PbrPointLight>(glm::vec3(0.0f, 3.6f, -5.0f), glm::vec3(0.48f, 0.66f, 1.0f), 24.0f);
    fillLight->castsShadow = false;
    scene.getLightManager().registerLight(fillLight);

    auto camera = std::make_shared<knot::MovingCamera>(glm::vec3(0.0f, 2.15f, 7.5f), 52.0f);
    camera->rotate(0.0f, -9.0f);
    camera->speed = 0.006f;
    scene.setCamera(camera);

    std::cout << "SSR Showcase: low-roughness floor, chrome sphere and saturated objects\n"
                 "C: toggle moving camera | WASD: move | Q/E: down/up | mouse: look | H: toggle SSR | V: SSR debug\n";

    std::unordered_map<knot::ScanCode, bool> keys;
    bool movingCameraMode = false;
    bool firstMouse = true;
    double lastMouseX = 0.0;
    double lastMouseY = 0.0;

    engine.setEventCallback([&](knot::Event& event) {
        if (event.type == knot::KeyInput) {
            if (event.action == knot::KeyState::PRESS) {
                if (event.key == knot::ScanCode::C) {
                    movingCameraMode = !movingCameraMode;
                    firstMouse = true;
                    glfwSetInputMode(engine.getWindow().getHandle(), GLFW_CURSOR, movingCameraMode ? GLFW_CURSOR_DISABLED : GLFW_CURSOR_NORMAL);
                    std::cout << "Moving camera: " << (movingCameraMode ? "ON" : "OFF") << '\n';
                    event.handled = true;
                } else if (event.key == knot::ScanCode::H) {
                    knot::runtime_settings.ssr = !knot::runtime_settings.ssr;
                    std::cout << "SSR: " << (knot::runtime_settings.ssr ? "ON" : "OFF") << '\n';
                    event.handled = true;
                } else if (event.key == knot::ScanCode::V) {
                    knot::runtime_settings.ssr_debug_view = !knot::runtime_settings.ssr_debug_view;
                    if (knot::runtime_settings.ssr_debug_view)
                        knot::runtime_settings.ssr = true;
                    std::cout << "SSR debug view: " << (knot::runtime_settings.ssr_debug_view ? "ON" : "OFF") << '\n';
                    event.handled = true;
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
                const float xOffset = static_cast<float>(event.x - lastMouseX);
                const float yOffset = static_cast<float>(lastMouseY - event.y);
                lastMouseX = event.x;
                lastMouseY = event.y;
                camera->rotate(xOffset, yOffset);
            }
            event.handled = true;
        }
    });

    scene.setUpdateCallback([&](knot::Scene&, float deltaTime) {
        if (!movingCameraMode)
            return;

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

    engine.setRenderLoopCallback([&](float) {
        knot::utility::drawText(12, 12,
                                "SSR Showcase | H: SSR " + std::string(knot::runtime_settings.ssr ? "ON" : "OFF") + " | V: debug " +
                                    (knot::runtime_settings.ssr_debug_view ? "ON" : "OFF") + " | C: camera " + (movingCameraMode ? "ON" : "OFF"));
    });

    engine.setScene(scene);
    auto _runResult = engine.run();
    return _runResult ? 0 : 1;
}
