// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 SinokaDev

#include <cmath>
#include <iostream>
#include <memory>
#include <stdexcept>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <knot/camera.h>
#include <knot/resources.h>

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

bool isFiniteQuat(const glm::quat& q) {
    return std::isfinite(q.w) && std::isfinite(q.x) && std::isfinite(q.y) && std::isfinite(q.z);
}

bool isFiniteMat4(const glm::mat4& m) {
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) {
            if (!std::isfinite(m[c][r])) {
                return false;
            }
        }
    }
    return true;
}

void testLookRotation() {
    const glm::vec3 cardinals[] = {
        {0.0f, 0.0f, -1.0f},
        {0.0f, 0.0f, 1.0f},
        {1.0f, 0.0f, 0.0f},
        {-1.0f, 0.0f, 0.0f},
    };
    for (const auto& dir : cardinals) {
        const glm::quat q = knot::lookRotation(dir);
        require(isFiniteQuat(q), "lookRotation cardinal produced non-finite quat");
        require(nearEqual(glm::length(q), 1.0f), "lookRotation cardinal quat not unit length");
        const glm::vec3 forward = glm::normalize(q * glm::vec3(0.0f, 0.0f, -1.0f));
        require(nearVec3(forward, dir), "lookRotation cardinal forward mismatch");
    }

    const glm::vec3 verticals[] = {
        {0.0f, 1.0f, 0.0f},
        {0.0f, -1.0f, 0.0f},
    };
    for (const auto& dir : verticals) {
        const glm::quat q = knot::lookRotation(dir);
        require(isFiniteQuat(q), "lookRotation vertical produced non-finite quat");
        require(nearEqual(glm::length(q), 1.0f), "lookRotation vertical quat not unit length");
        const glm::vec3 forward = glm::normalize(q * glm::vec3(0.0f, 0.0f, -1.0f));
        const glm::vec3 right = glm::normalize(q * glm::vec3(1.0f, 0.0f, 0.0f));
        require(nearVec3(forward, dir), "lookRotation vertical forward mismatch");
        require(nearVec3(right, glm::vec3(1.0f, 0.0f, 0.0f)), "lookRotation vertical right axis drifted");
    }
}

void testLookAtTarget() {
    knot::PerspectiveCamera cam(glm::vec3(0.0f, 0.0f, 5.0f));

    const glm::vec3 targets[] = {
        {0.0f, 0.0f, 0.0f},
        {5.0f, 3.0f, -2.0f},
        {0.0f, 10.0f, 5.0f},
        {0.0f, -10.0f, 5.0f},
    };
    for (const auto& target : targets) {
        cam.lookAtTarget(target);
        require(isFiniteQuat(cam.rotation), "lookAtTarget produced non-finite quat");
        const glm::vec3 expected = glm::normalize(target - cam.position);
        require(nearVec3(cam.getFront(), expected), "lookAtTarget front does not point at target");
    }

    const glm::quat before = cam.rotation;
    cam.lookAtTarget(cam.position);
    require(isFiniteQuat(cam.rotation), "lookAtTarget(self) produced non-finite quat");
    require(nearEqual(cam.rotation.w, before.w) && nearEqual(cam.rotation.x, before.x) && nearEqual(cam.rotation.y, before.y) &&
                nearEqual(cam.rotation.z, before.z),
            "lookAtTarget(self) should be a no-op");
}

void testProjectionsAndMovingCamera() {
    knot::PerspectiveCamera persp(glm::vec3(0.0f, 2.0f, 5.0f), 60.0f, 0.5f, 50.0f);
    require(isFiniteMat4(persp.getViewMatrix()), "PerspectiveCamera view matrix not finite");
    require(isFiniteMat4(persp.getProjectionMatrix(16.0f / 9.0f)), "PerspectiveCamera projection matrix not finite");

    knot::OrthographicCamera ortho(glm::vec3(0.0f, 0.0f, 5.0f), 0.1f, 100.0f, 10.0f);
    const glm::mat4 orthoProj1 = ortho.getProjectionMatrix(2.0f);
    require(isFiniteMat4(ortho.getViewMatrix()), "OrthographicCamera view matrix not finite");
    require(isFiniteMat4(orthoProj1), "OrthographicCamera projection matrix not finite");
    ortho.size = 20.0f;
    const glm::mat4 orthoProj2 = ortho.getProjectionMatrix(2.0f);
    require(nearEqual(orthoProj2[1][1] * 2.0f, orthoProj1[1][1]), "OrthographicCamera Y scale should be inversely proportional to size");
    const glm::mat4 orthoProjNarrow = ortho.getProjectionMatrix(1.0f);
    require(nearEqual(orthoProj2[0][0] * 2.0f, orthoProjNarrow[0][0]), "OrthographicCamera X scale should be inversely proportional to aspectRatio");

    knot::MovingCamera moving(glm::vec3(0.0f, 0.0f, 0.0f));
    moving.speed = 0.01f;
    const glm::vec3 moveDir(1.0f, 0.0f, 0.0f);
    moving.move(moveDir, 0.5f);
    require(nearVec3(moving.position, moveDir * moving.speed * 500.0f), "MovingCamera::move displacement mismatch");

    moving.rotate(150.0f, 0.0f);
    require(isFiniteQuat(moving.rotation) && nearEqual(glm::length(moving.rotation), 1.0f), "MovingCamera::rotate yaw produced invalid quaternion");
    require(nearEqual(moving.getFront().y, 0.0f), "MovingCamera pure yaw should keep pitch level");

    moving.rotate(0.0f, 10000.0f);
    require(isFiniteQuat(moving.rotation) && nearEqual(glm::length(moving.rotation), 1.0f),
            "MovingCamera::rotate extreme positive pitch produced invalid quaternion");
    const float maxPitchSin = std::sin(glm::radians(89.0f));
    require(moving.getFront().y <= maxPitchSin + 1e-4f && moving.getFront().y > 0.99f, "MovingCamera pitch should clamp at +89 degrees");

    moving.rotate(0.0f, -20000.0f);
    require(isFiniteQuat(moving.rotation) && nearEqual(glm::length(moving.rotation), 1.0f),
            "MovingCamera::rotate extreme negative pitch produced invalid quaternion");
    require(moving.getFront().y >= -maxPitchSin - 1e-4f && moving.getFront().y < -0.99f, "MovingCamera pitch should clamp at -89 degrees");
}

void testFrustumAndVisibility() {
    knot::PerspectiveCamera cam(glm::vec3(0.0f, 0.0f, 0.0f), 45.0f, 0.5f, 50.0f);
    const knot::Frustum& frustum = cam.getFrustum(16.0f / 9.0f);

    require(frustum.intersectsSphere(glm::vec3(0.0f, 0.0f, -10.0f), 1.0f), "sphere inside frustum should intersect");
    require(!frustum.intersectsSphere(glm::vec3(0.0f, 0.0f, 5.0f), 1.0f), "sphere behind camera should not intersect");
    require(!frustum.intersectsSphere(glm::vec3(0.0f, 0.0f, -60.0f), 1.0f), "sphere beyond far plane should not intersect");
    require(!frustum.intersectsSphere(glm::vec3(100.0f, 0.0f, -10.0f), 1.0f), "sphere far right should not intersect");
    require(frustum.intersectsSphere(glm::vec3(0.0f, 0.0f, -50.5f), 1.0f), "sphere grazing far plane should intersect");

    require(frustum.intersectsAABB(glm::vec3(-1.0f, -1.0f, -11.0f), glm::vec3(1.0f, 1.0f, -9.0f)), "AABB inside frustum should intersect");
    require(!frustum.intersectsAABB(glm::vec3(-1.0f, -1.0f, 1.0f), glm::vec3(1.0f, 1.0f, 3.0f)), "AABB in front of near plane should not intersect");
    require(!frustum.intersectsAABB(glm::vec3(-1.0f, -1.0f, -60.0f), glm::vec3(1.0f, 1.0f, -55.0f)), "AABB beyond far plane should not intersect");
    require(!frustum.intersectsAABB(glm::vec3(-50.0f, -1.0f, -11.0f), glm::vec3(-40.0f, 1.0f, -9.0f)),
            "AABB outside left plane should not intersect");
    require(!frustum.intersectsAABB(glm::vec3(40.0f, -1.0f, -11.0f), glm::vec3(50.0f, 1.0f, -9.0f)), "AABB outside right plane should not intersect");
    require(!frustum.intersectsAABB(glm::vec3(-1.0f, 40.0f, -11.0f), glm::vec3(1.0f, 50.0f, -9.0f)), "AABB outside top plane should not intersect");
    require(!frustum.intersectsAABB(glm::vec3(-1.0f, -50.0f, -11.0f), glm::vec3(1.0f, -40.0f, -9.0f)),
            "AABB outside bottom plane should not intersect");
    require(frustum.intersectsAABB(glm::vec3(-100.0f, -100.0f, -100.0f), glm::vec3(100.0f, 100.0f, 100.0f)), "enclosing AABB should intersect");

    knot::Object nullModelObj;
    require(!nullModelObj.isVisible(frustum), "Object without model should not be visible");

    auto model = std::make_shared<knot::Model>();
    model->boundsCenter = glm::vec3(0.0f);
    model->boundsRadius = 1.0f;

    knot::Object obj(model);
    obj.position = glm::vec3(0.0f, 0.0f, -10.0f);
    require(obj.isVisible(frustum), "Object inside frustum should be visible");

    obj.position = glm::vec3(0.0f, 0.0f, -60.0f);
    require(!obj.isVisible(frustum), "Object beyond far plane should not be visible");

    // Non-uniform scale expanding radius across the far plane makes the object conservatively visible.
    obj.position = glm::vec3(0.0f, 0.0f, -55.0f);
    obj.scale = glm::vec3(1.0f, 1.0f, 10.0f);
    require(obj.isVisible(frustum), "Scaled object reaching far plane should be visible");

    // Sheared world matrix extending from outside right into frustum should remain conservative.
    glm::mat4 sheared(1.0f);
    sheared[3] = glm::vec4(20.0f, 0.0f, -10.0f, 1.0f);
    sheared[1][0] = 25.0f;
    require(obj.isVisible(frustum, sheared), "Sheared object with conservative radius should be visible");
}

} // namespace

int main() {
    try {
        testLookRotation();
        testLookAtTarget();
        testProjectionsAndMovingCamera();
        testFrustumAndVisibility();
        std::cout << "[PASS] Camera, Frustum, and visibility tests\n";
    } catch (const std::exception& error) {
        std::cerr << "[FAIL] " << error.what() << '\n';
        return 1;
    }
    return 0;
}
