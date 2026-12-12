// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 SinokaDev

#include <iostream>
#include <string>
#include <unordered_map>

#include <glad/gl.h>
#include <GLFW/glfw3.h>
#include <glm/gtc/matrix_transform.hpp>

#include <knot/engine.h>
#include <knot/resources.h>
#include <knot/scene.h>
#include <knot/state.h>
#include <knot/utility.h>
#include <knot/utility/debug_ui.h>

enum UserEvent : uint32_t { PRINT_FPS };

int main() {
    knot::Engine engine;

    if (!engine.init(1280, 720, "glTF Outdoor Fog Demo — Littlest Tokyo")) {
        return 1;
    }

    engine.setClearColor(0.05f, 0.05f, 0.08f, 1.0f);
    glfwSetInputMode(engine.getWindow().getHandle(), GLFW_CURSOR, GLFW_CURSOR_DISABLED);

    knot::Scene scene;

    scene.loadHDRMap(knot::getSourceRoot() + "assets/DaySkyHDRI015A_2K_HDR.hdr");

    std::cout << "[Info] Loading Littlest Tokyo outdoor scene...\n";

    if (!scene.loadGLTF(knot::getSourceRoot() + "assets/LittlestTokyo.glb")) {
        std::cerr << "[Error] Failed to load LittlestTokyo.glb\n";
        return 1;
    }

    const auto& objects = scene.getObjectManager().getObjects();
    for (const auto& object : objects) {
        object->position *= 0.02f;
        object->position.y += 2.5f;
        object->scale *= 0.02f;
    }
    std::cout << "[Info] Loaded " << objects.size() << " objects\n";

    auto sunLight = std::make_shared<knot::DirLight>(glm::vec3(-0.4f, -1.0f, -0.3f), glm::vec3(0.05f), glm::vec3(1.0f, 0.97f, 0.9f), glm::vec3(1.0f));
    sunLight->intensity = 2.5f;
    scene.getLightManager().registerLight(sunLight);

    knot::runtime_settings.ambient = 1.5f;
    knot::runtime_settings.reflection_probe = false;
    knot::runtime_settings.height_fog = true;
    knot::runtime_settings.fog_density = 0.025f;
    knot::runtime_settings.fog_height = 1.5f;
    knot::runtime_settings.fog_height_falloff = 0.12f;

    auto camera = std::make_shared<knot::MovingCamera>(glm::vec3(-2.25f, 7.5f, 29.5f), 60.0f, 0.05f, 500.0f);
    camera->speed = 0.003f;
    camera->lookAtTarget(glm::vec3(-2.25f, 1.75f, 1.5f));
    scene.setCamera(camera);

    std::unordered_map<knot::ScanCode, bool> keys;
    float lastX = 640.0f;
    float lastY = 360.0f;
    bool firstMouse = true;
    bool paused = false;
    int frameCount = 0;
    int fps = 0;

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

                if (ev.key == knot::ScanCode::F) {
                    const auto& objs = scene.getObjectManager().getObjects();
                    std::cout << "[Info] Object count: " << objs.size() << "\n";
                    const auto groups = scene.getObjectManager().getGroups();
                    std::cout << "[Info] Groups (" << groups.size() << "):\n";
                    for (const auto& g : groups) {
                        std::cout << "  - " << g << "\n";
                    }
                    ev.handled = true;
                }

                if (ev.key == knot::ScanCode::F2) {
                    const std::string path = knot::getSourceRoot() + "screenshot/ss.png";
                    if (engine.saveScreenshot(path, 3840, 2160)) {
                        std::cout << "[Info] Screenshot saved: " << path << "\n";
                    } else {
                        std::cerr << "[Error] Failed to save screenshot: " << path << "\n";
                    }
                    ev.handled = true;
                }

                if (ev.key == knot::ScanCode::G) {
                    knot::runtime_settings.ssgi = !knot::runtime_settings.ssgi;
                    std::cout << "SSGI: " << knot::runtime_settings.ssgi << '\n';
                    ev.handled = true;
                }

                if (ev.key == knot::ScanCode::V) {
                    knot::runtime_settings.ssgi_debug_view = !knot::runtime_settings.ssgi_debug_view;
                    if (knot::runtime_settings.ssgi_debug_view)
                        knot::runtime_settings.ssgi = true;
                    std::cout << "SSGI-only view: " << (knot::runtime_settings.ssgi_debug_view ? "ON (V to return)" : "OFF") << '\n';
                    ev.handled = true;
                }

                if (ev.key == knot::ScanCode::H) {
                    knot::runtime_settings.ssr = !knot::runtime_settings.ssr;
                    std::cout << "SSR: " << (knot::runtime_settings.ssr ? "ON" : "OFF") << " (H)\n";
                    ev.handled = true;
                }

                if (ev.key == knot::ScanCode::T) {
                    knot::runtime_settings.height_fog = !knot::runtime_settings.height_fog;
                    std::cout << "Height fog: " << (knot::runtime_settings.height_fog ? "ON" : "OFF") << " (T)\n";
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

        if (paused)
            return;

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

        if (glm::length(moveDir) > 0.0f)
            camera->move(glm::normalize(moveDir) * speedMul, dt);
    });

    engine.setRenderLoopCallback([&](float) {
        knot::utility::drawText(12, 12, "FPS: " + std::to_string(fps));
        knot::utility::drawText(12, 32, "SSGI only: " + std::string(knot::runtime_settings.ssgi_debug_view ? "ON (V)" : "OFF (V)"));
        knot::utility::drawText(12, 52, "SSR: " + std::string(knot::runtime_settings.ssr ? "ON (H)" : "OFF (H)"));
        knot::utility::drawText(12, 72, "Height fog: " + std::string(knot::runtime_settings.height_fog ? "ON (T)" : "OFF (T)"));
    });

    engine.setScene(scene);
    return engine.run();
}
