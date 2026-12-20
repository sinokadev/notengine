#include <knot/camera.h>

#include <algorithm>
#include <cmath>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

namespace knot {

bool Frustum::intersectsSphere(const glm::vec3& center, float radius) const {
    for (const FrustumPlane& plane : planes) {
        if (plane.signedDistance(center) < -radius)
            return false;
    }

    return true;
}

bool Frustum::intersectsAABB(const glm::vec3& min, const glm::vec3& max) const {
    for (const FrustumPlane& plane : planes) {
        glm::vec3 positive = min;

        if (plane.normal.x >= 0.0f)
            positive.x = max.x;

        if (plane.normal.y >= 0.0f)
            positive.y = max.y;

        if (plane.normal.z >= 0.0f)
            positive.z = max.z;

        if (plane.signedDistance(positive) < 0.0f)
            return false;
    }

    return true;
}

Camera::Camera(glm::vec3 startPos, float nearPlane, float farPlane) : nearPlane(nearPlane), farPlane(farPlane) {
    position = startPos;
}

void Camera::lookAtTarget(glm::vec3 targetPos) {
    const glm::vec3 delta = targetPos - position;
    const float len = glm::length(delta);

    if (!std::isfinite(len) || len <= 0.0f)
        return;

    rotation = lookRotation(delta);
}

const Frustum& Camera::getFrustum(float aspectRatio) const {
    const glm::mat4 projection = getProjectionMatrix(aspectRatio);
    const glm::mat4 view = getViewMatrix();
    const glm::mat4 clip = projection * view;

    // Left
    frustum.planes[Frustum::Left].normal.x = clip[0][3] + clip[0][0];
    frustum.planes[Frustum::Left].normal.y = clip[1][3] + clip[1][0];
    frustum.planes[Frustum::Left].normal.z = clip[2][3] + clip[2][0];
    frustum.planes[Frustum::Left].distance = clip[3][3] + clip[3][0];

    // Right
    frustum.planes[Frustum::Right].normal.x = clip[0][3] - clip[0][0];
    frustum.planes[Frustum::Right].normal.y = clip[1][3] - clip[1][0];
    frustum.planes[Frustum::Right].normal.z = clip[2][3] - clip[2][0];
    frustum.planes[Frustum::Right].distance = clip[3][3] - clip[3][0];

    // Bottom
    frustum.planes[Frustum::Bottom].normal.x = clip[0][3] + clip[0][1];
    frustum.planes[Frustum::Bottom].normal.y = clip[1][3] + clip[1][1];
    frustum.planes[Frustum::Bottom].normal.z = clip[2][3] + clip[2][1];
    frustum.planes[Frustum::Bottom].distance = clip[3][3] + clip[3][1];

    // Top
    frustum.planes[Frustum::Top].normal.x = clip[0][3] - clip[0][1];
    frustum.planes[Frustum::Top].normal.y = clip[1][3] - clip[1][1];
    frustum.planes[Frustum::Top].normal.z = clip[2][3] - clip[2][1];
    frustum.planes[Frustum::Top].distance = clip[3][3] - clip[3][1];

    // Near
    frustum.planes[Frustum::Near].normal.x = clip[0][3] + clip[0][2];
    frustum.planes[Frustum::Near].normal.y = clip[1][3] + clip[1][2];
    frustum.planes[Frustum::Near].normal.z = clip[2][3] + clip[2][2];
    frustum.planes[Frustum::Near].distance = clip[3][3] + clip[3][2];

    // Far
    frustum.planes[Frustum::Far].normal.x = clip[0][3] - clip[0][2];
    frustum.planes[Frustum::Far].normal.y = clip[1][3] - clip[1][2];
    frustum.planes[Frustum::Far].normal.z = clip[2][3] - clip[2][2];
    frustum.planes[Frustum::Far].distance = clip[3][3] - clip[3][2];

    for (FrustumPlane& plane : frustum.planes) {
        const float length = glm::length(plane.normal);

        if (length > 0.0f) {
            plane.normal /= length;
            plane.distance /= length;
        }
    }

    return frustum;
}

PerspectiveCamera::PerspectiveCamera(glm::vec3 startPos, float fov, float nearPlane, float farPlane)
    : Camera(startPos, nearPlane, farPlane), fov(fov) {
}

glm::mat4 PerspectiveCamera::getViewMatrix() const {
    return glm::lookAt(position, position + getFront(), getUp());
}

glm::mat4 PerspectiveCamera::getProjectionMatrix(float aspectRatio) const {
    const float safeAspect = (std::isfinite(aspectRatio) && aspectRatio > 0.0f) ? aspectRatio : 1.0f;
    return glm::perspective(glm::radians(fov), safeAspect, nearPlane, farPlane);
}

MovingCamera::MovingCamera(glm::vec3 startPos, float fov, float nearPlane, float farPlane)
    : PerspectiveCamera(startPos, fov, nearPlane, farPlane), speed(0.005f), sensitivity(0.1f) {
    // Assumes Transform defaults to facing -Z. If your base forward is +Z, uncomment:
    // rotation = lookRotation(glm::vec3(0.0f, 0.0f, -1.0f));
}

void MovingCamera::move(glm::vec3 direction, float deltaTime) {
    position += direction * (speed * (deltaTime * 1000.0f));
}

void MovingCamera::rotate(float xOffset, float yOffset) {
    if (!std::isfinite(xOffset) || !std::isfinite(yOffset)) {
        return;
    }

    const float yawDelta = glm::radians(-xOffset * sensitivity);
    const float pitchDelta = glm::radians(yOffset * sensitivity);

    // Apply yaw around world up to avoid camera roll
    const glm::quat qYaw = glm::angleAxis(yawDelta, glm::vec3(0.0f, 1.0f, 0.0f));
    const glm::quat yawed = glm::normalize(qYaw * rotation);

    // Clamp pitch within [-89, 89] degrees to prevent gimbal flip
    const glm::vec3 yawedFront = yawed * glm::vec3(0.0f, 0.0f, -1.0f);
    const float currentPitch = std::asin(glm::clamp(yawedFront.y, -1.0f, 1.0f));
    const float maxPitch = glm::radians(89.0f);
    const float clampedPitchDelta = glm::clamp(currentPitch + pitchDelta, -maxPitch, maxPitch) - currentPitch;

    // Apply clamped pitch around the local right axis, falling back to the camera's
    // own right vector when looking straight up or down.
    glm::vec3 localRight = glm::cross(yawedFront, glm::vec3(0.0f, 1.0f, 0.0f));
    if (glm::dot(localRight, localRight) < 1.0e-8f) {
        localRight = yawed * glm::vec3(1.0f, 0.0f, 0.0f);
    }
    if (glm::dot(localRight, localRight) < 1.0e-8f) {
        localRight = glm::vec3(1.0f, 0.0f, 0.0f);
    }
    localRight = glm::normalize(localRight);
    const glm::quat qPitch = glm::angleAxis(clampedPitchDelta, localRight);

    rotation = glm::normalize(qPitch * yawed);
}

OrthographicCamera::OrthographicCamera(glm::vec3 startPos, float nearPlane, float farPlane, float size)
    : Camera(startPos, nearPlane, farPlane), size(size) {
}

glm::mat4 OrthographicCamera::getViewMatrix() const {
    return glm::lookAt(position, position + getFront(), getUp());
}

glm::mat4 OrthographicCamera::getProjectionMatrix(float aspectRatio) const {
    const float safeAspect = (std::isfinite(aspectRatio) && aspectRatio > 0.0f) ? aspectRatio : 1.0f;
    const float halfHeight = size * 0.5f;
    const float halfWidth = halfHeight * safeAspect;

    return glm::ortho(-halfWidth, halfWidth, -halfHeight, halfHeight, nearPlane, farPlane);
}

} // namespace knot