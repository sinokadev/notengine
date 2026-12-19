#pragma once

#include <glm/glm.hpp>

namespace knot {
class Camera;
class Object;

namespace utility {

/**
 * @brief Positions a camera on a sphere around a target and orients it toward the target.
 *
 * @param cam Camera to update. No-op if nullptr.
 * @param targetPos World-space position for the camera to look at.
 * @param distance Radius of the sphere around @p targetPos.
 * @param direction Direction from @p targetPos to the camera. Normalized internally;
 *                  falls back to (0, 0, 1) if zero-length.
 * @param lag Follow delay in seconds-like scale. 0 (or <= 0) snaps immediately;
 *            larger values make the camera follow more slowly.
 * @param deltaTime Frame delta time in seconds (used when @p lag > 0).
 */
void cameraTracking(Camera* cam, const glm::vec3& targetPos, float distance, const glm::vec3& direction, float lag = 0.0f, float deltaTime = 0.0f);

/**
 * @brief Positions a camera to track an Object with an optional target offset.
 *
 * @param cam Camera to update. No-op if nullptr.
 * @param obj Target object to track. No-op if nullptr.
 * @param distance Radius of the sphere around the object's target point.
 * @param direction Direction from the target point to the camera.
 * @param offset World-space offset added to @p obj->position.
 * @param lag Follow delay. 0 (or <= 0) snaps immediately; larger values follow more slowly.
 * @param deltaTime Frame delta time in seconds (used when @p lag > 0).
 */
void cameraObjectTracking(Camera* cam, const Object* obj, float distance, const glm::vec3& direction, const glm::vec3& offset = glm::vec3(0.0f),
                          float lag = 0.0f, float deltaTime = 0.0f);

/**
 * @brief Computes a 3D unit direction vector from spherical angles (in degrees).
 *
 * Pitch is clamped to [-89, 89] degrees to prevent pole flipping.
 *
 * @param yaw Horizontal angle in degrees.
 * @param pitch Vertical angle in degrees.
 * @return Normalized 3D direction vector.
 */
glm::vec3 getDirectionFromAngles(float yaw, float pitch);

} // namespace utility
} // namespace knot
