// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 SinokaDev

#include <cmath>
#include <iostream>
#include <stdexcept>

#include <glm/glm.hpp>
#include <knot/camera.h>
#include <knot/resources.h>
#include <knot/utility/camera_tracking.h>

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

void testDirectionFromAngles() {
    require(nearVec3(knot::utility::getDirectionFromAngles(0.0f, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f)), "getDirectionFromAngles(0, 0) should be +Z");
    require(nearVec3(knot::utility::getDirectionFromAngles(90.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f)), "getDirectionFromAngles(90, 0) should be +X");
    require(nearVec3(knot::utility::getDirectionFromAngles(180.0f, 0.0f), glm::vec3(0.0f, 0.0f, -1.0f)),
            "getDirectionFromAngles(180, 0) should be -Z");

    require(nearVec3(knot::utility::getDirectionFromAngles(0.0f, 120.0f), knot::utility::getDirectionFromAngles(0.0f, 89.0f)),
            "pitch above +89 should clamp to +89");
    require(nearVec3(knot::utility::getDirectionFromAngles(0.0f, -120.0f), knot::utility::getDirectionFromAngles(0.0f, -89.0f)),
            "pitch below -89 should clamp to -89");

    const float yaws[] = {-180.0f, -45.0f, 0.0f, 37.5f, 135.0f, 270.0f};
    const float pitches[] = {-89.0f, -30.0f, 0.0f, 45.0f, 89.0f};
    for (float yaw : yaws) {
        for (float pitch : pitches) {
            const glm::vec3 d = knot::utility::getDirectionFromAngles(yaw, pitch);
            require(nearEqual(glm::length(d), 1.0f), "getDirectionFromAngles should return unit vectors");
        }
    }
}

void testCameraTracking() {
    knot::utility::cameraTracking(nullptr, glm::vec3(0.0f), 5.0f, glm::vec3(0.0f, 0.0f, 1.0f));

    knot::PerspectiveCamera cam(glm::vec3(0.0f));
    const glm::vec3 target(1.0f, 2.0f, 3.0f);

    // Instant snap when lag == 0 and lag < 0.
    knot::utility::cameraTracking(&cam, target, 10.0f, glm::vec3(0.0f, 3.0f, 4.0f), 0.0f, 0.016f);
    const glm::vec3 expectedNormPos = target + glm::vec3(0.0f, 0.6f, 0.8f) * 10.0f;
    require(nearVec3(cam.position, expectedNormPos), "cameraTracking should normalize non-unit direction");
    require(nearVec3(cam.getFront(), glm::normalize(target - cam.position)), "cameraTracking should look at target");

    cam.position = glm::vec3(99.0f);
    knot::utility::cameraTracking(&cam, target, 5.0f, glm::vec3(1.0f, 0.0f, 0.0f), -1.0f, 0.016f);
    require(nearVec3(cam.position, target + glm::vec3(5.0f, 0.0f, 0.0f)), "negative lag should snap immediately");

    // Zero direction falls back to +Z.
    knot::utility::cameraTracking(&cam, target, 4.0f, glm::vec3(0.0f));
    require(nearVec3(cam.position, target + glm::vec3(0.0f, 0.0f, 4.0f)), "zero direction should fall back to +Z");

    // Lagged follow behavior.
    const glm::vec3 desired = target + glm::vec3(0.0f, 0.0f, 10.0f);
    cam.position = glm::vec3(0.0f, 2.0f, 3.0f);
    const glm::vec3 startPos = cam.position;
    knot::utility::cameraTracking(&cam, target, 10.0f, glm::vec3(0.0f, 0.0f, 1.0f), 0.2f, 0.0f);
    require(nearVec3(cam.position, startPos), "deltaTime <= 0 should not move lagged camera");
    knot::utility::cameraTracking(&cam, target, 10.0f, glm::vec3(0.0f, 0.0f, 1.0f), 0.2f, -0.1f);
    require(nearVec3(cam.position, startPos), "negative deltaTime should not move lagged camera");

    knot::PerspectiveCamera fastCam(startPos);
    knot::PerspectiveCamera slowCam(startPos);
    knot::utility::cameraTracking(&fastCam, target, 10.0f, glm::vec3(0.0f, 0.0f, 1.0f), 0.1f, 0.05f);
    knot::utility::cameraTracking(&slowCam, target, 10.0f, glm::vec3(0.0f, 0.0f, 1.0f), 0.5f, 0.05f);

    const float startDist = glm::length(desired - startPos);
    const float fastDist = glm::length(desired - fastCam.position);
    const float slowDist = glm::length(desired - slowCam.position);
    require(fastDist < startDist && fastDist > 0.0f, "lagged camera should move closer without overshooting");
    require(slowDist > fastDist && slowDist < startDist, "larger lag should move less in one step");

    // Frame-rate independence: two 0.05s steps == one 0.1s step.
    knot::PerspectiveCamera twoStep(startPos);
    knot::PerspectiveCamera oneStep(startPos);
    knot::utility::cameraTracking(&twoStep, target, 10.0f, glm::vec3(0.0f, 0.0f, 1.0f), 0.25f, 0.05f);
    knot::utility::cameraTracking(&twoStep, target, 10.0f, glm::vec3(0.0f, 0.0f, 1.0f), 0.25f, 0.05f);
    knot::utility::cameraTracking(&oneStep, target, 10.0f, glm::vec3(0.0f, 0.0f, 1.0f), 0.25f, 0.1f);
    require(nearVec3(twoStep.position, oneStep.position, 1e-4f), "lagged tracking should be frame-rate independent");

    // Convergence after many steps.
    for (int i = 0; i < 200; ++i) {
        knot::utility::cameraTracking(&oneStep, target, 10.0f, glm::vec3(0.0f, 0.0f, 1.0f), 0.25f, 0.05f);
    }
    require(nearVec3(oneStep.position, desired, 1e-3f), "lagged tracking should converge to desired position");
}

void testCameraObjectTracking() {
    knot::PerspectiveCamera cam(glm::vec3(0.0f));
    knot::Object obj;
    obj.position = glm::vec3(3.0f, 1.0f, -4.0f);
    const glm::vec3 offset(0.0f, 2.0f, 0.0f);

    knot::utility::cameraObjectTracking(nullptr, &obj, 5.0f, glm::vec3(0.0f, 0.0f, 1.0f));
    knot::utility::cameraObjectTracking(&cam, nullptr, 5.0f, glm::vec3(0.0f, 0.0f, 1.0f));

    knot::utility::cameraObjectTracking(&cam, &obj, 5.0f, glm::vec3(0.0f, 0.0f, 1.0f), offset, 0.0f, 0.016f);
    const glm::vec3 target = obj.position + offset;
    require(nearVec3(cam.position, target + glm::vec3(0.0f, 0.0f, 5.0f)), "cameraObjectTracking instant position mismatch");
    require(nearVec3(cam.getFront(), glm::normalize(target - cam.position)), "cameraObjectTracking should look at object + offset");

    obj.position += glm::vec3(10.0f, 0.0f, 0.0f);
    const glm::vec3 oldCamPos = cam.position;
    const glm::vec3 newDesired = obj.position + offset + glm::vec3(0.0f, 0.0f, 5.0f);
    knot::utility::cameraObjectTracking(&cam, &obj, 5.0f, glm::vec3(0.0f, 0.0f, 1.0f), offset, 0.2f, 0.05f);
    require(cam.position.x > oldCamPos.x && cam.position.x < newDesired.x,
            "cameraObjectTracking lagged mode should smoothly move toward updated target");
}

} // namespace

int main() {
    try {
        testDirectionFromAngles();
        testCameraTracking();
        testCameraObjectTracking();
        std::cout << "[PASS] Camera tracking utility tests\n";
    } catch (const std::exception& error) {
        std::cerr << "[FAIL] " << error.what() << '\n';
        return 1;
    }
    return 0;
}
