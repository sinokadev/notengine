// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 SinokaDev

#include <cmath>
#include <iostream>
#include <memory>
#include <stdexcept>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <knot/error.h>
#include <knot/manager.h>
#include <knot/resources.h>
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

} // namespace

int main() {
    try {
        testTransform();
        testObjectManagerAndTransformGroup();
        testLightManager();
        testTweenAndMixTransform();
        std::cout << "[PASS] Transform, managers, and tween tests\n";
    } catch (const std::exception& error) {
        std::cerr << "[FAIL] " << error.what() << '\n';
        return 1;
    }
    return 0;
}
