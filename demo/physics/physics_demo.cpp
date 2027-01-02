// SPDX-License-Identifier: CC0 or Unlicense
// Copyright 2026 SinokaDev

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/quaternion.hpp>

#include <knot/engine.h>
#include <knot/post.h>
#include <knot/resources.h>
#include <knot/scene.h>
#include <knot/utility.h>
#include <knot/utility/physics.h>

#include "jolt_backend.h"

#include <knot/logger.h>
#include <memory>
#include <unordered_map>

int main() {
    knot::Engine engine;
    if (!engine.init(1280, 720, "Knot | Jolt Physics Demo")) {
        return 1;
    }

    knot::post::enableFxaa();
    glfwSetInputMode(engine.getWindow().getHandle(), GLFW_CURSOR, GLFW_CURSOR_DISABLED);
    engine.setClearColor(0.06f, 0.08f, 0.12f, 1.0f);

    knot::Scene scene;
    scene.loadHDRMap(knot::getSourceRoot() + "assets/DaySkyHDRI001A_4K_HDR.exr");
    scene.setProbeSolidColor(glm::vec3(0.22f, 0.26f, 0.34f));

    auto pbrShader = knot::ShaderManager::get().getShader("pbrShader");

    auto jolt = std::make_shared<knot::physics::JoltBackend>(glm::vec3(0.0f, -15.0f, 0.0f));
    knot::PhysicsWorld physics(jolt, 1.0f / 120.0f);

    // Static floor & ramp
    auto floorMat = std::make_shared<knot::PbrMaterial>(pbrShader);
    floorMat->setAlbedoColor(glm::vec3(0.18f, 0.20f, 0.24f));
    floorMat->setRoughness(0.65f);
    auto floorObj = std::make_shared<knot::Object>(knot::createPlane(28.0f, 28.0f), floorMat);
    floorObj->rotation = glm::angleAxis(-glm::half_pi<float>(), glm::vec3(1.0f, 0.0f, 0.0f));
    scene.getObjectManager().registerObject(floorObj);
    physics.addStaticMeshCollider(*floorObj);

    auto rampMat = std::make_shared<knot::PbrMaterial>(pbrShader);
    rampMat->setAlbedoColor(glm::vec3(0.30f, 0.34f, 0.42f));
    rampMat->setRoughness(0.50f);
    auto rampObj = std::make_shared<knot::Object>(knot::createCube(), rampMat);
    rampObj->position = glm::vec3(-4.0f, 1.0f, -2.0f);
    rampObj->rotation = glm::angleAxis(glm::radians(-22.0f), glm::vec3(0.0f, 0.0f, 1.0f));
    rampObj->scale = glm::vec3(6.0f, 0.35f, 3.0f);
    scene.getObjectManager().registerObject(rampObj);
    physics.addStaticMeshCollider(*rampObj);

    auto boxModel = knot::createCube();
    auto sphereModel = knot::createSphere(24, 16);

    auto spawnDynamicBox = [&](const glm::vec3& pos, const glm::vec3& color, const glm::vec3& vel = glm::vec3(0.0f)) {
        auto mat = std::make_shared<knot::PbrMaterial>(pbrShader);
        mat->setAlbedoColor(color);
        mat->setRoughness(0.35f);
        mat->setMetallic(0.15f);
        auto obj = std::make_shared<knot::Object>(boxModel, mat);
        obj->position = pos;
        obj->scale = glm::vec3(0.9f);
        scene.getObjectManager().registerObject(obj);

        knot::PhysicsBodyDesc desc;
        desc.motionType = knot::PhysicsMotionType::Dynamic;
        desc.collider.type = knot::PhysicsShapeType::Box;
        desc.collider.halfExtents = obj->scale * 0.5f;
        desc.position = pos;
        desc.mass = 2.0f;
        desc.restitution = 0.25f;
        const auto bodyId = physics.bindObject(*obj, desc);
        if (glm::length(vel) > 0.0f) {
            jolt->setLinearVelocity(bodyId, vel);
        }
    };

    auto spawnDynamicSphere = [&](const glm::vec3& pos, const glm::vec3& color, const glm::vec3& vel = glm::vec3(0.0f)) {
        auto mat = std::make_shared<knot::PbrMaterial>(pbrShader);
        mat->setAlbedoColor(color);
        mat->setRoughness(0.18f);
        mat->setMetallic(0.65f);
        auto obj = std::make_shared<knot::Object>(sphereModel, mat);
        obj->position = pos;
        obj->scale = glm::vec3(0.55f);
        scene.getObjectManager().registerObject(obj);

        knot::PhysicsBodyDesc desc;
        desc.motionType = knot::PhysicsMotionType::Dynamic;
        desc.collider.type = knot::PhysicsShapeType::Sphere;
        desc.collider.radius = 0.55f;
        desc.position = pos;
        desc.mass = 1.5f;
        desc.restitution = 0.55f;
        const auto bodyId = physics.bindObject(*obj, desc);
        if (glm::length(vel) > 0.0f) {
            jolt->setLinearVelocity(bodyId, vel);
        }
    };

    for (int y = 0; y < 5; ++y) {
        for (int x = 0; x < 3; ++x) {
            const glm::vec3 color = (y % 2 == 0) ? glm::vec3(0.92f, 0.42f, 0.22f) : glm::vec3(0.22f, 0.65f, 0.92f);
            spawnDynamicBox({1.5f + static_cast<float>(x) * 1.05f, 0.6f + static_cast<float>(y) * 0.98f, -2.5f}, color);
        }
    }
    spawnDynamicSphere({-5.5f, 4.5f, -2.0f}, glm::vec3(0.95f, 0.80f, 0.25f));

    auto dirLight = std::make_shared<knot::DirLight>();
    dirLight->rotation = glm::quat(glm::vec3(glm::radians(48.0f), glm::radians(-30.0f), 0.0f));
    dirLight->ambient = glm::vec3(0.25f);
    dirLight->diffuse = glm::vec3(1.1f);
    dirLight->specular = glm::vec3(0.8f);
    scene.getLightManager().registerLight(dirLight);

    auto camera = std::make_shared<knot::MovingCamera>(glm::vec3(0.0f, 3.2f, 8.5f), 60.0f, 0.05f, 500.0f);
    camera->speed = 0.008f;
    scene.setCamera(camera);

    std::unordered_map<knot::ScanCode, bool> keys;
    bool firstMouse = true;
    float lastX = 640.0f;
    float lastY = 360.0f;

    knot::log::info("Jolt Physics Demo (using knot::PhysicsWorld + JoltBackend)\n"
                    "  WASD / Q / E : move camera (Shift = 4x faster)\n"
                    "  Mouse        : look around\n"
                    "  F / LMB      : shoot a dynamic sphere\n"
                    "  B            : throw a dynamic box\n"
                    "  ESC          : toggle cursor lock");

    engine.setEventCallback([&](knot::Event& ev) {
        if (ev.type == knot::KeyInput) {
            if (ev.action == knot::KeyState::PRESS) {
                if (ev.key == knot::ScanCode::ESCAPE) {
                    const bool freeze = engine.getTimeScale() > 0.0f;
                    engine.setTimeScale(freeze ? 0.0f : 1.0f);
                    firstMouse = true;
                    glfwSetInputMode(engine.getWindow().getHandle(), GLFW_CURSOR, freeze ? GLFW_CURSOR_NORMAL : GLFW_CURSOR_DISABLED);
                    ev.handled = true;
                } else if (ev.key == knot::ScanCode::F) {
                    spawnDynamicSphere(camera->position + camera->getFront() * 1.4f, glm::vec3(0.25f, 0.92f, 0.65f), camera->getFront() * 16.0f);
                    ev.handled = true;
                } else if (ev.key == knot::ScanCode::B) {
                    spawnDynamicBox(camera->position + camera->getFront() * 1.6f, glm::vec3(0.90f, 0.30f, 0.55f), camera->getFront() * 6.0f);
                    ev.handled = true;
                }
                keys[ev.key] = true;
            } else if (ev.action == knot::KeyState::RELEASE) {
                keys[ev.key] = false;
            }
        } else if (ev.type == knot::MouseButton && ev.action == knot::KeyState::PRESS && ev.mouseButton == knot::MouseKey::BUTTON_LEFT) {
            spawnDynamicSphere(camera->position + camera->getFront() * 1.4f, glm::vec3(0.25f, 0.92f, 0.65f), camera->getFront() * 16.0f);
            ev.handled = true;
        } else if (ev.type == knot::MouseMoved && engine.getTimeScale() > 0.0f) {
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
    });

    scene.setUpdateCallback([&](knot::Scene&, float dt) {
        if (dt <= 0.0f)
            return;

        physics.update(dt);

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

    engine.setScene(scene);
    return engine.run().exitCode();
}
