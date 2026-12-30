// SPDX-License-Identifier: CC0 or Unlicense
// Copyright 2026 SinokaDev

#include <glm/gtc/constants.hpp>
#include <glm/gtc/quaternion.hpp>
#include <knot/engine.h>
#include <knot/resources.h>
#include <knot/scene.h>
#include <knot/utility.h>
#include <GLFW/glfw3.h>

#include <iostream>
#include <unordered_map>

int main() {
    knot::Engine engine;
    if (!engine.init(1280, 720, "Knot | Raymarch Portal Demo")) {
        return 1;
    }

    glfwSetInputMode(engine.getWindow().getHandle(), GLFW_CURSOR, GLFW_CURSOR_DISABLED);
    engine.setClearColor(0.03f, 0.04f, 0.06f, 1.0f);

    knot::Scene scene;

    // Pair the built-in vertex shader (outputs FragPos/TexCoords/Normal) with a
    // custom Shadertoy-style raymarching fragment shader.
    auto portalSource = std::make_shared<knot::ShaderSource>(knot::getEngineRoot() + "shaders/alpha.vert",
                                                             knot::getSourceRoot() + "assets/shaders/raymarch_portal.frag");
    auto portalShaderResult = knot::ShaderManager::get().createShader(portalSource, "raymarchPortal");
    if (!portalShaderResult) {
        std::cerr << "[Error] Failed to load raymarch portal shader: " << portalShaderResult.error().message << std::endl;
        return 1;
    }

    constexpr float portalWidth = 6.0f;
    constexpr float portalHeight = 3.6f;

    auto portalMaterial = std::make_shared<knot::Material>(*portalShaderResult);
    portalMaterial->setUniform("u_Time", 0.0f);
    portalMaterial->setUniform("u_PortalMode", 0);
    portalMaterial->setUniform("u_PlaneSize", glm::vec2(portalWidth, portalHeight));

    auto portalPlane = std::make_shared<knot::Object>(knot::createPlane(portalWidth, portalHeight), portalMaterial);
    portalPlane->position = glm::vec3(0.0f, 2.2f, 0.0f);
    scene.getObjectManager().registerObject(portalPlane);

    // Build a simple 3D room/frame around the portal so FPS camera movement gives clear context.
    auto alphaShader = knot::ShaderManager::get().getShader("alphaShader");
    auto darkStone = std::make_shared<knot::AlphaMaterial>(alphaShader, glm::vec3(0.10f, 0.12f, 0.16f));
    auto frameMat = std::make_shared<knot::AlphaMaterial>(alphaShader, glm::vec3(0.20f, 0.23f, 0.29f));

    auto floor = std::make_shared<knot::Object>(knot::createPlane(24.0f, 24.0f), darkStone);
    floor->rotation = glm::angleAxis(-glm::half_pi<float>(), glm::vec3(1.0f, 0.0f, 0.0f));
    scene.getObjectManager().registerObject(floor);

    auto makeBox = [&](const glm::vec3& pos, const glm::vec3& scale, const std::shared_ptr<knot::Material>& mat) {
        auto obj = std::make_shared<knot::Object>(knot::createCube(), mat);
        obj->position = pos;
        obj->scale = scale;
        scene.getObjectManager().registerObject(obj);
    };

    // Portal frame border
    const float frameThick = 0.28f;
    const float frameDepth = 0.35f;
    makeBox({-(portalWidth + frameThick) * 0.5f, 2.2f, -0.05f}, {frameThick, portalHeight + frameThick * 2.0f, frameDepth}, frameMat);
    makeBox({(portalWidth + frameThick) * 0.5f, 2.2f, -0.05f}, {frameThick, portalHeight + frameThick * 2.0f, frameDepth}, frameMat);
    makeBox({0.0f, 2.2f + (portalHeight + frameThick) * 0.5f, -0.05f}, {portalWidth + frameThick * 2.0f, frameThick, frameDepth}, frameMat);
    makeBox({0.0f, 2.2f - (portalHeight + frameThick) * 0.5f, -0.05f}, {portalWidth + frameThick * 2.0f, frameThick, frameDepth}, frameMat);

    // Side pillars for depth reference while strafing
    makeBox({-6.5f, 2.5f, 3.0f}, {0.6f, 5.0f, 0.6f}, frameMat);
    makeBox({6.5f, 2.5f, 3.0f}, {0.6f, 5.0f, 0.6f}, frameMat);

    auto dirLight = std::make_shared<knot::DirLight>();
    dirLight->rotation = glm::quat(glm::vec3(glm::radians(45.0f), glm::radians(-25.0f), 0.0f));
    dirLight->ambient = glm::vec3(0.20f);
    dirLight->diffuse = glm::vec3(0.95f);
    dirLight->specular = glm::vec3(0.50f);
    scene.getLightManager().registerLight(dirLight);

    auto camera = std::make_shared<knot::MovingCamera>(glm::vec3(0.0f, 2.2f, 7.0f));
    scene.setCamera(camera);

    std::unordered_map<knot::ScanCode, bool> keyStates;
    bool cursorCaptured = true;
    int portalMode = 0;
    float elapsed = 0.0f;
    double lastX = 1280.0 * 0.5;
    double lastY = 720.0 * 0.5;

    std::cout << "[Info] Raymarch Portal Demo\n"
              << "  WASD / Q / E : move camera\n"
              << "  Mouse        : look around (parallax raymarching!)\n"
              << "  1 / 2 / 3    : Metaballs / Infinite Lattice / Twisted Gyroid\n"
              << "  Space        : pause / resume animation\n"
              << "  ESC          : toggle cursor lock\n";

    engine.setEventCallback([&](knot::Event& event) {
        if (event.type == knot::KeyInput) {
            if (event.action == knot::KeyState::PRESS) {
                if (event.key == knot::ScanCode::ESCAPE) {
                    cursorCaptured = !cursorCaptured;
                    glfwSetInputMode(engine.getWindow().getHandle(), GLFW_CURSOR, cursorCaptured ? GLFW_CURSOR_DISABLED : GLFW_CURSOR_NORMAL);
                    event.handled = true;
                } else if (event.key == knot::ScanCode::NUM_1) {
                    portalMode = 0;
                    portalMaterial->setUniform("u_PortalMode", portalMode);
                    std::cout << "[Info] Portal mode: Metaballs\n";
                    event.handled = true;
                } else if (event.key == knot::ScanCode::NUM_2) {
                    portalMode = 1;
                    portalMaterial->setUniform("u_PortalMode", portalMode);
                    std::cout << "[Info] Portal mode: Infinite Lattice\n";
                    event.handled = true;
                } else if (event.key == knot::ScanCode::NUM_3) {
                    portalMode = 2;
                    portalMaterial->setUniform("u_PortalMode", portalMode);
                    std::cout << "[Info] Portal mode: Twisted Gyroid\n";
                    event.handled = true;
                } else if (event.key == knot::ScanCode::SPACE) {
                    engine.setTimeScale(engine.getTimeScale() > 0.0f ? 0.0f : 1.0f);
                    event.handled = true;
                }
                keyStates[event.key] = true;
            } else if (event.action == knot::KeyState::RELEASE) {
                keyStates[event.key] = false;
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
        if (deltaTime > 0.0f) {
            elapsed += deltaTime;
            portalMaterial->setUniform("u_Time", elapsed);
        }

        glm::vec3 moveDir(0.0f);
        if (keyStates[knot::ScanCode::W])
            moveDir += camera->getFront();
        if (keyStates[knot::ScanCode::S])
            moveDir -= camera->getFront();
        if (keyStates[knot::ScanCode::A])
            moveDir -= camera->getRight();
        if (keyStates[knot::ScanCode::D])
            moveDir += camera->getRight();
        if (keyStates[knot::ScanCode::E])
            moveDir.y += 1.0f;
        if (keyStates[knot::ScanCode::Q])
            moveDir.y -= 1.0f;

        if (glm::length(moveDir) > 0.0f) {
            camera->move(glm::normalize(moveDir), engine.getUnscaledDeltaTime());
        }
    });

    engine.setScene(scene);
    return engine.run().exitCode();
}
