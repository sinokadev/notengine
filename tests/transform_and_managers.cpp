// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 SinokaDev

#include <cmath>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <knot/error.h>
#include <knot/manager.h>
#include <knot/resources.h>
#include <knot/scene.h>
#include <knot/state.h>
#include <knot/utility/tween.h>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

bool nearEqual(float a, float b, float eps = 1e-4f) {
    return std::fabs(a - b) <= eps;
}

bool nearVec3(const glm::vec3& a, const glm::vec3& b, float eps = 1e-4f) {
    return nearEqual(a.x, b.x, eps) && nearEqual(a.y, b.y, eps) && nearEqual(a.z, b.z, eps);
}

bool nearMat4(const glm::mat4& a, const glm::mat4& b, float eps = 1e-4f) {
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) {
            if (!nearEqual(a[c][r], b[c][r], eps)) {
                return false;
            }
        }
    }
    return true;
}

void testTransform() {
    knot::Transform t;
    require(nearMat4(t.getWorldMatrix(), glm::mat4(1.0f)), "default Transform should be identity");
    require(nearVec3(t.getFront(), glm::vec3(0.0f, 0.0f, -1.0f)), "default front should be -Z");
    require(nearVec3(t.getRight(), glm::vec3(1.0f, 0.0f, 0.0f)), "default right should be +X");
    require(nearVec3(t.getUp(), glm::vec3(0.0f, 1.0f, 0.0f)), "default up should be +Y");

    t.position = glm::vec3(1.0f, 2.0f, 3.0f);
    t.rotation = glm::angleAxis(glm::radians(90.0f), glm::vec3(0.0f, 1.0f, 0.0f));
    t.scale = glm::vec3(2.0f, 3.0f, 4.0f);
    require(nearEqual(glm::dot(t.getFront(), t.getRight()), 0.0f), "front and right must be orthogonal");
    require(nearEqual(glm::dot(t.getFront(), t.getUp()), 0.0f), "front and up must be orthogonal");
    require(nearEqual(glm::dot(t.getRight(), t.getUp()), 0.0f), "right and up must be orthogonal");

    knot::Transform pivoted;
    pivoted.pivot = glm::vec3(2.0f, 0.0f, 0.0f);
    pivoted.rotation = glm::angleAxis(glm::radians(90.0f), glm::vec3(0.0f, 1.0f, 0.0f));
    const glm::mat4 pm = pivoted.getWorldMatrix();
    const glm::vec3 pivotWorld = glm::vec3(pm * glm::vec4(2.0f, 0.0f, 0.0f, 1.0f));
    const glm::vec3 offsetWorld = glm::vec3(pm * glm::vec4(3.0f, 0.0f, 0.0f, 1.0f));
    require(nearVec3(pivotWorld, glm::vec3(2.0f, 0.0f, 0.0f)), "pivot point must remain fixed under rotation");
    require(nearVec3(offsetWorld, glm::vec3(2.0f, 0.0f, -1.0f)), "point offset from pivot should rotate 90 deg around +Y");
}

void testObjectManagerAndTransformGroup() {
    knot::ObjectManager om;

    const auto nullRes = om.registerObject(nullptr);
    require(!nullRes && nullRes.error().code == knot::ErrorCode::InvalidArgument, "registerObject(nullptr) should return InvalidArgument");

    const auto negRes = om.registerObject(std::make_shared<knot::Object>(), -2);
    require(!negRes && negRes.error().code == knot::ErrorCode::InvalidArgument, "registerObject with negative ID should return InvalidArgument");

    auto a = std::make_shared<knot::Object>();
    a->position = glm::vec3(3.0f, 0.0f, 0.0f);
    const auto idA = om.registerObject(a, "groupA");
    require(idA && *idA == 1, "first auto ID should be 1");

    auto b = std::make_shared<knot::Object>();
    const auto idB = om.registerObject(b, 10);
    require(idB && *idB == 10, "explicit ID 10 should be honored");

    const auto dupRes = om.registerObject(std::make_shared<knot::Object>(), 10);
    require(!dupRes && dupRes.error().code == knot::ErrorCode::AlreadyExists, "duplicate explicit ID should return AlreadyExists");

    // transformGroup on unknown group returns 0.
    knot::Transform delta;
    delta.position = glm::vec3(0.0f, 5.0f, 0.0f);
    require(om.transformGroup("unknown", delta) == 0, "transformGroup on unknown group should return 0");

    // Multi-group object should be transformed only once per call.
    om.addToGroup("groupB", *idA);
    knot::Transform rotateAroundPivot;
    rotateAroundPivot.pivot = glm::vec3(2.0f, 0.0f, 0.0f);
    rotateAroundPivot.rotation = glm::angleAxis(glm::radians(90.0f), glm::vec3(0.0f, 1.0f, 0.0f));
    rotateAroundPivot.position = glm::vec3(0.0f, 1.0f, 0.0f);

    const std::size_t count = om.transformGroup("groupA", rotateAroundPivot);
    require(count == 1, "transformGroup should transform each member once");
    require(nearVec3(a->position, glm::vec3(3.0f, 0.0f, 0.0f)), "transformGroup must preserve local position");
    require(nearVec3(glm::vec3(a->getWorldMatrix() * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f)), glm::vec3(2.0f, 1.0f, -1.0f)),
            "transformGroup world matrix mismatch");

    // Second transformGroup accumulates in order.
    knot::Transform shift;
    shift.position = glm::vec3(10.0f, 0.0f, 0.0f);
    om.transformGroup("groupA", shift);
    require(nearVec3(glm::vec3(a->getWorldMatrix() * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f)), glm::vec3(12.0f, 1.0f, -1.0f)),
            "transformGroup calls should accumulate");

    // New member does not inherit earlier group transforms.
    auto late = std::make_shared<knot::Object>();
    late->position = glm::vec3(1.0f, 0.0f, 0.0f);
    const auto lateId = om.registerObject(late, "groupA");
    require(static_cast<bool>(lateId), "registerObject(late) should succeed");
    require(nearVec3(glm::vec3(late->getWorldMatrix() * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f)), glm::vec3(1.0f, 0.0f, 0.0f)),
            "new group member must not inherit prior transformGroup calls");

    require(om.removeObject(*idB), "removeObject should return true for existing object");
    require(!om.removeObject(*idB), "removeObject should return false on second removal");

    om.clear();
    require(om.getObjects().empty(), "clear should empty ObjectManager");
    const auto resetId = om.registerObject(std::make_shared<knot::Object>());
    require(resetId && *resetId == 1, "clear should reset auto ID allocation to 1");
}

void testLightManager() {
    knot::LightManager lm;

    const auto nullRes = lm.registerLight(nullptr);
    require(!nullRes && nullRes.error().code == knot::ErrorCode::InvalidArgument, "registerLight(nullptr) should return InvalidArgument");

    auto dir = std::make_shared<knot::DirLight>();
    const auto dirId = lm.registerLight(dir);
    require(dirId && *dirId == 1, "first auto light ID should be 1");

    auto point = std::make_shared<knot::PbrPointLight>(glm::vec3(1.0f, 2.0f, 3.0f));
    point->id = 77;
    const auto pointId = lm.registerLight(point);
    require(pointId && *pointId == 77, "explicit non-zero light ID should be preserved");

    require(lm.getLight(*dirId) == dir.get(), "getLight should return registered directional light");
    require(lm.getLight(*pointId) == point.get(), "getLight should return registered point light");
    require(lm.getDirLights().size() == 1, "getDirLights should return 1 light");
    require(lm.getPointLights().size() == 1, "getPointLights should return 1 light");

    require(lm.removeLight(*dirId), "removeLight should return true for existing light");
    require(!lm.removeLight(*dirId), "removeLight should return false on second removal");
    require(lm.getDirLights().empty(), "getDirLights should be empty after removal");

    lm.clear();
    require(lm.getLights().empty(), "clear should remove all lights");
}

void testTweenAndMixTransform() {
    knot::Transform start;
    start.position = glm::vec3(0.0f, 0.0f, 0.0f);
    start.rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
    start.scale = glm::vec3(1.0f);

    knot::Transform target;
    target.position = glm::vec3(10.0f, 0.0f, 0.0f);
    target.rotation = glm::angleAxis(glm::radians(90.0f), glm::vec3(0.0f, 1.0f, 0.0f));
    target.scale = glm::vec3(3.0f);

    const knot::Transform t0 = knot::mixTransform(start, target, 0.0f);
    const knot::Transform tHalf = knot::mixTransform(start, target, 0.5f);
    const knot::Transform t1 = knot::mixTransform(start, target, 1.0f);
    require(nearVec3(t0.position, start.position) && nearVec3(t0.scale, start.scale), "mixTransform(0) mismatch");
    require(nearVec3(tHalf.position, glm::vec3(5.0f, 0.0f, 0.0f)) && nearVec3(tHalf.scale, glm::vec3(2.0f)), "mixTransform(0.5) mismatch");
    require(nearVec3(t1.position, target.position) && nearVec3(t1.scale, target.scale), "mixTransform(1) mismatch");

    const glm::quat expectedHalfRot = glm::angleAxis(glm::radians(45.0f), glm::vec3(0.0f, 1.0f, 0.0f));
    require(nearEqual(std::fabs(glm::dot(tHalf.rotation, expectedHalfRot)), 1.0f), "mixTransform(0.5) slerp rotation mismatch");

    // Quadratic easing + sub-millisecond remainder accumulation.
    knot::Object obj;
    knot::Tween tween;
    tween.start = start;
    tween.target = target;
    tween.duration = 10; // 10 ms
    tween.is_finished = false;
    tween.ease_func = [](float t) { return t * t; };

    // 13 steps of 0.0004s = 5.2ms -> elapsed_time should be 5ms -> progress 0.5 -> ease 0.25.
    for (int i = 0; i < 13; ++i) {
        tween.update(obj, 0.0004f);
    }
    require(!tween.is_finished, "tween should not finish at 5.2ms / 10ms");
    require(nearVec3(obj.position, glm::vec3(2.5f, 0.0f, 0.0f)), "quadratic eased tween position mismatch at progress 0.5");

    tween.update(obj, 1.0f);
    require(tween.is_finished, "tween should finish when past duration");
    require(nearVec3(obj.position, target.position), "finished tween should clamp at target");

    // Updates after finish should be ignored.
    obj.position = glm::vec3(99.0f);
    tween.update(obj, 0.5f);
    require(nearVec3(obj.position, glm::vec3(99.0f)), "finished tween must ignore subsequent updates");

    // duration == 0 finishes immediately on first update.
    knot::Tween instant;
    instant.start = start;
    instant.target = target;
    instant.duration = 0;
    instant.is_finished = false;
    instant.update(obj, 0.001f);
    require(instant.is_finished && nearVec3(obj.position, target.position), "zero-duration tween should finish immediately");
}

void testObjectParentHierarchy() {
    auto grandparent = std::make_shared<knot::Object>();
    grandparent->setName("grandparent");
    grandparent->position = glm::vec3(10.0f, 0.0f, 0.0f);

    auto parent = std::make_shared<knot::Object>();
    parent->setName("parent");
    parent->position = glm::vec3(0.0f, 2.0f, 0.0f);
    parent->rotation = glm::angleAxis(glm::radians(90.0f), glm::vec3(0.0f, 1.0f, 0.0f));

    auto child = std::make_shared<knot::Object>();
    child->setName("child");
    child->position = glm::vec3(1.0f, 0.0f, 0.0f);

    // Self-parenting rejected
    require(!child->setParent(child), "self-parenting must be rejected");
    require(child->getParent() == nullptr, "child should remain unparented after rejected self-parent");

    // Multi-level hierarchy: grandparent -> parent -> child
    require(parent->setParent(grandparent), "parent->setParent(grandparent) should succeed");
    require(child->setParent(parent), "child->setParent(parent) should succeed");
    require(child->getParent() == parent, "child->getParent() should return parent");

    // Local matrix unaffected by parent
    const glm::vec3 localPt = glm::vec3(child->getLocalMatrix() * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f));
    require(nearVec3(localPt, glm::vec3(1.0f, 0.0f, 0.0f)), "child local matrix should stay local");

    // World matrix: grandparent(10,0,0) * parent(0,2,0, rotY 90) * child(1,0,0) => (10, 2, -1)
    const glm::vec3 worldPt = glm::vec3(child->getWorldMatrix() * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f));
    require(nearVec3(worldPt, glm::vec3(10.0f, 2.0f, -1.0f)), "multi-level world matrix mismatch");

    // Moving grandparent updates child world matrix and version
    const std::uint64_t versionBefore = child->getWorldVersion();
    grandparent->position = glm::vec3(20.0f, 0.0f, 0.0f);
    const glm::vec3 movedWorldPt = glm::vec3(child->getWorldMatrix() * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f));
    require(nearVec3(movedWorldPt, glm::vec3(20.0f, 2.0f, -1.0f)), "grandparent move should propagate to child");
    require(child->getWorldVersion() > versionBefore, "child world version should increment when grandparent moves");

    // Direct and indirect cycle rejection
    require(!parent->setParent(child), "direct cycle parent->child must be rejected");
    require(!grandparent->setParent(child), "indirect cycle grandparent->child must be rejected");
    require(grandparent->getParent() == nullptr, "grandparent must remain root after rejected cycle");

    // Detach with nullptr
    require(child->setParent(nullptr), "detaching parent with nullptr should succeed");
    require(child->getParent() == nullptr, "child should have no parent after detach");
    const glm::vec3 detachedWorldPt = glm::vec3(child->getWorldMatrix() * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f));
    require(nearVec3(detachedWorldPt, glm::vec3(1.0f, 0.0f, 0.0f)), "detached child world matrix should equal local matrix");

    // Expired parent safely falls back to root
    {
        auto tempParent = std::make_shared<knot::Object>();
        tempParent->position = glm::vec3(50.0f, 0.0f, 0.0f);
        require(child->setParent(tempParent), "child->setParent(tempParent) should succeed");
        const glm::vec3 attachedPt = glm::vec3(child->getWorldMatrix() * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f));
        require(nearVec3(attachedPt, glm::vec3(51.0f, 0.0f, 0.0f)), "child should follow temporary parent");
    }
    require(child->getParent() == nullptr, "expired parent should lock to nullptr");
    const glm::vec3 fallbackPt = glm::vec3(child->getWorldMatrix() * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f));
    require(nearVec3(fallbackPt, glm::vec3(1.0f, 0.0f, 0.0f)), "child with expired parent should behave as root");
}

void testSenoV11Cpu() {
    namespace fs = std::filesystem;
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path tempDir = fs::temp_directory_path();
    const fs::path v11Path = tempDir / ("knot-v11-" + std::to_string(stamp) + ".seno");
    const fs::path v10Path = tempDir / ("knot-v10-" + std::to_string(stamp) + ".seno");
    const fs::path badPath = tempDir / ("knot-bad-" + std::to_string(stamp) + ".seno");

    // Save/restore global runtime_settings touched by v11 test.
    const auto savedSettings = knot::runtime_settings;

    {
        std::ofstream out(v11Path);
        out << R"({
            "version": 11,
            "camera": {
                "type": "PerspectiveCamera",
                "position": [0, 2, 5],
                "lookAt": [0, 0, 0],
                "fov": 60,
                "near": 0.2,
                "far": 200
            },
            "lights": [
                { "type": "DirLight", "direction": [0, -1, -1], "intensity": 3.0 },
                { "type": "PbrPointLight", "position": [1, 2, 3], "color": [1, 0.5, 0.2], "intensity": 5.0, "radius": 12.5, "castsShadow": false }
            ],
            "reflectionProbe": {
                "position": [0, 1, 0],
                "boundsMin": [-5, -5, -5],
                "boundsMax": [5, 5, 5],
                "resolution": 64
            },
            "settings": {
                "csm": true,
                "height_fog": true,
                "fog_density": 0.08,
                "fog_color": [0.1, 0.2, 0.3],
                "tonemap_mode": "AgX",
                "ssr": true,
                "ssr_intensity": 0.75,
                "refraction_ior": 1.33,
                "pcss": true,
                "shadow_pcf_steps": 2
            },
            "particles": [
                {
                    "type": "cpu",
                    "maxParticles": 128,
                    "emissionRate": 20.0,
                    "origin": [1, 2, 3],
                    "gravity": [0, -9.81, 0],
                    "color": [1, 0.8, 0.5, 0.9],
                    "seed": 42
                }
            ]
        })";
    }
    {
        std::ofstream out(v10Path);
        out << R"({ "version": 10, "camera": { "type": "PerspectiveCamera", "position": [0, 0, 4] } })";
    }
    {
        std::ofstream out(badPath);
        out << R"({ "version": 12 })";
    }

    knot::Scene scene;
    const auto v11Res = scene.loadSeno(v11Path.string());
    const auto v11Error = v11Res ? std::string() : v11Res.error().message;
    require(static_cast<bool>(v11Res), ("Seno v11 CPU load failed: " + v11Error).c_str());

    require(scene.getLightManager().getDirLights().size() == 1, "Seno v11 should load DirLight");
    require(scene.getLightManager().getPointLights().size() == 1, "Seno v11 should load PbrPointLight");
    const auto* pt = scene.getLightManager().getPointLights()[0];
    require(nearEqual(pt->radius, 12.5f) && !pt->castsShadow, "Seno v11 point light radius/castsShadow mismatch");
    require(scene.getReflectionProbe() != nullptr && scene.getReflectionProbe()->resolution == 64, "Seno v11 reflectionProbe mismatch");
    require(scene.getParticleSystems().size() == 1, "Seno v11 should load CPU particle system");
    require(knot::runtime_settings.csm && knot::runtime_settings.height_fog && knot::runtime_settings.ssr && knot::runtime_settings.pcss,
            "Seno v11 settings flags mismatch");
    require(nearEqual(knot::runtime_settings.fog_density, 0.08f) && nearEqual(knot::runtime_settings.refraction_ior, 1.33f) &&
                knot::runtime_settings.shadow_pcf_steps == 2 && knot::runtime_settings.tonemap_mode == knot::ToneMapMode::AgX,
            "Seno v11 settings values mismatch");

    // Backward compatibility: v10 still loads
    const auto v10Res = scene.loadSeno(v10Path.string());
    require(static_cast<bool>(v10Res), "Seno v10 should remain backward compatible");

    // Future version rejected
    const auto badRes = scene.loadSeno(badPath.string());
    require(!badRes && badRes.error().code == knot::ErrorCode::ParseFailed, "Seno v12 should be rejected with ParseFailed");

    knot::runtime_settings = savedSettings;
    std::error_code ec;
    fs::remove(v11Path, ec);
    fs::remove(v10Path, ec);
    fs::remove(badPath, ec);
}

} // namespace

int main() {
    try {
        testTransform();
        testObjectParentHierarchy();
        testObjectManagerAndTransformGroup();
        testLightManager();
        testTweenAndMixTransform();
        testSenoV11Cpu();
        std::cout << "[PASS] Transform, managers, parent hierarchy, tween, and Seno v11 tests\n";
    } catch (const std::exception& error) {
        std::cerr << "[FAIL] " << error.what() << '\n';
        return 1;
    }
    return 0;
}
