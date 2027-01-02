// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 SinokaDev

#include <unordered_map>

#include <glad/gl.h>
#include <GLFW/glfw3.h>
#include <glm/gtc/matrix_transform.hpp>

#include <knot/engine.h>
#include <knot/logger.h>
#include <knot/resources.h>
#include <knot/scene.h>
#include <knot/utility.h>

enum UserEvent : uint32_t { PRINT_FPS };

int main() {
    knot::Engine engine;

    if (!engine.init(1280, 720, "glTF Model Demo")) {
        return 1;
    }

    engine.setClearColor(0.10f, 0.12f, 0.16f, 1.0f);
    glfwSetInputMode(engine.getWindow().getHandle(), GLFW_CURSOR, GLFW_CURSOR_DISABLED);

    knot::Scene scene;

    scene.loadHDRMap(knot::getSourceRoot() + "assets/DaySkyHDRI001A_4K_HDR.exr");

    auto pbrShader = knot::ShaderManager::get().getShader("pbrShader");

    auto cubeModel = knot::loadModelGLTF(knot::getSourceRoot() + "assets/Cube/glTF/Cube.gltf", pbrShader);

    if (!cubeModel) {
        knot::log::error("Failed to load Cube.gltf");
        return 1;
    }

    auto cubeObj = std::make_shared<knot::Object>(cubeModel);
    cubeObj->position = glm::vec3(0.0f);
    cubeObj->scale = glm::vec3(1.0f);
    cubeObj->setName("cube");
    scene.getObjectManager().registerObject(cubeObj);

    auto dirLight = std::make_shared<knot::DirLight>(glm::vec3(-0.3f, -1.0f, -0.5f), glm::vec3(0.08f), glm::vec3(1.0f), glm::vec3(1.0f));
    scene.getLightManager().registerLight(dirLight);

    auto pointLight = std::make_shared<knot::PbrPointLight>(glm::vec3(0.0f, 3.0f, 3.0f), glm::vec3(1.0f, 0.95f, 0.85f), 5.0f);
    scene.getLightManager().registerLight(pointLight);

    auto camera = std::make_shared<knot::MovingCamera>(glm::vec3(0.0f, 0.5f, 6.0f));
    scene.setCamera(camera);

    std::unordered_map<knot::ScanCode, bool> keys;
    float lastX = 640.0f;
    float lastY = 360.0f;
    bool firstMouse = true;
    bool showCube = true;
    int frameCount = 0;
    float totalTime = 0.0f;

    engine.repeat(1000, PRINT_FPS);

    engine.setEventCallback([&](knot::Event& ev) {
        if (ev.type == knot::KeyInput) {
            if (ev.action == knot::KeyState::PRESS) {
                if (ev.key == knot::ScanCode::ESCAPE) {
                    const bool freeze = engine.getTimeScale() > 0.0f;
                    engine.setTimeScale(freeze ? 0.0f : 1.0f);
                    firstMouse = true;
                    glfwSetInputMode(engine.getWindow().getHandle(), GLFW_CURSOR, freeze ? GLFW_CURSOR_NORMAL : GLFW_CURSOR_DISABLED);
                    ev.handled = true;
                }
                if (ev.key == knot::ScanCode::NUM_1) {
                    showCube = !showCube;
                    cubeObj->position.y = showCube ? 0.0f : -9999.0f;
                    ev.handled = true;
                }
                keys[ev.key] = true;
            } else if (ev.action == knot::KeyState::RELEASE) {
                keys[ev.key] = false;
            }
        }

        if (ev.type == knot::MouseMoved && engine.getTimeScale() > 0.0f) {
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
            knot::log::info("FPS: " + std::to_string(frameCount));
            frameCount = 0;
            ev.handled = true;
        }
    });

    scene.setUpdateCallback([&](knot::Scene&, float dt) {
        ++frameCount;
        totalTime += dt;

        if (dt <= 0.0f)
            return;

        cubeObj->rotation = glm::quat(glm::vec3(0.0f, totalTime * 0.8f, 0.0f));

        glm::vec3 moveDir(0.0f);
        if (keys[knot::ScanCode::W])
            moveDir += camera->getFront();
        if (keys[knot::ScanCode::S])
            moveDir -= camera->getFront();
        if (keys[knot::ScanCode::A])
            moveDir -= camera->getRight();
        if (keys[knot::ScanCode::D])
            moveDir += camera->getRight();

        if (glm::length(moveDir) > 0.0f)
            camera->move(glm::normalize(moveDir), dt);
    });

    engine.setScene(scene);
    return engine.run().exitCode();
}
