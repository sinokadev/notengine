#include <knot/utility/camera_tracking.h>

#include <algorithm>
#include <cmath>
#include <glm/gtc/constants.hpp>
#include <knot/camera.h>
#include <knot/resources.h>

namespace knot::utility {

void cameraTracking(Camera* cam, const glm::vec3& targetPos, float distance, const glm::vec3& direction, float lag, float deltaTime) {
    if (cam == nullptr || !std::isfinite(targetPos.x) || !std::isfinite(targetPos.y) || !std::isfinite(targetPos.z) || !std::isfinite(distance)) {
        return;
    }

    const float len = glm::length(direction);
    const glm::vec3 unitDir = (std::isfinite(len) && len > 0.0f) ? (direction / len) : glm::vec3(0.0f, 0.0f, 1.0f);
    const glm::vec3 desiredPos = targetPos + (unitDir * distance);

    if (!std::isfinite(lag) || lag <= 0.0f) {
        cam->position = desiredPos;
    } else if (std::isfinite(deltaTime) && deltaTime > 0.0f) {
        const float t = 1.0f - std::exp(-deltaTime / lag);
        cam->position = glm::mix(cam->position, desiredPos, t);
    }

    cam->lookAtTarget(targetPos);
}

void cameraObjectTracking(Camera* cam, const Object* obj, float distance, const glm::vec3& direction, const glm::vec3& offset, float lag,
                          float deltaTime) {
    if (cam == nullptr || obj == nullptr) {
        return;
    }

    cameraTracking(cam, obj->position + offset, distance, direction, lag, deltaTime);
}

glm::vec3 getDirectionFromAngles(float yaw, float pitch) {
    const float clampedPitch = std::clamp(pitch, -89.0f, 89.0f);
    const float yawRad = glm::radians(yaw);
    const float pitchRad = glm::radians(clampedPitch);

    return glm::vec3(std::cos(pitchRad) * std::sin(yawRad), std::sin(pitchRad), std::cos(pitchRad) * std::cos(yawRad));
}

} // namespace knot::utility
