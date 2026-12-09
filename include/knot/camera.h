#pragma once

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <knot/resources.h>
#include <knot/state.h>

namespace knot {

/**
 * @brief Represents a plane of a view frustum.
 */
struct FrustumPlane {
    /** @brief Unit-length plane normal pointing into the frustum. */
    glm::vec3 normal{0.0f};

    /** @brief Plane distance in the equation dot(normal, point) + distance. */
    float distance = 0.0f;

    /**
     * @brief Calculates the signed distance from the plane to a point.
     *
     * @param point The point to calculate the distance to.
     * @return The signed distance from the plane to the point.
     */
    float signedDistance(const glm::vec3& point) const {
        return glm::dot(normal, point) + distance;
    }
};

/**
 * @brief Represents a camera view frustum.
 *
 * Contains the six clipping planes used for frustum culling.
 */
struct Frustum {
    /** @brief Clipping planes indexed by Plane. */
    FrustumPlane planes[6];

    /** @brief Indices of the six view-frustum clipping planes. */
    enum Plane { Left = 0, Right, Bottom, Top, Near, Far };

    /**
     * @brief Tests whether a sphere intersects the frustum.
     *
     * @param center The center of the sphere.
     * @param radius The radius of the sphere.
     * @return true if the sphere intersects or is inside the frustum.
     */
    bool intersectsSphere(const glm::vec3& center, float radius) const;

    /**
     * @brief Tests whether an axis-aligned bounding box intersects the frustum.
     *
     * @param min The minimum corner of the AABB.
     * @param max The maximum corner of the AABB.
     * @return true if the AABB intersects or is inside the frustum.
     */
    bool intersectsAABB(const glm::vec3& min, const glm::vec3& max) const;
};

/**
 * @brief Base class for cameras.
 *
 * Provides the common interface and clipping-plane configuration shared
 * by all camera types.
 */
class Camera : public Transform {
public:
    /**
     * @brief Creates a camera at the specified position.
     *
     * @param startPos The initial camera position.
     * @param nearPlane The near clipping plane distance.
     * @param farPlane The far clipping plane distance.
     */
    Camera(glm::vec3 startPos = glm::vec3(0.0f, 0.0f, 3.0f), float nearPlane = getEngineConfig().camera_near_plane,
           float farPlane = getEngineConfig().camera_far_plane);

    virtual ~Camera() = default;

    /**
     * @brief Gets the view matrix.
     *
     * @return The view matrix.
     */
    virtual glm::mat4 getViewMatrix() const = 0;

    /**
     * @brief Gets the projection matrix.
     *
     * @param aspectRatio The viewport width-to-height ratio.
     * @return The projection matrix.
     */
    virtual glm::mat4 getProjectionMatrix(float aspectRatio) const = 0;

    /**
     * @brief Rotates the camera to look at a target position.
     *
     * Updates the camera's quaternion rotation so that its front
     * direction points toward the specified target position.
     *
     * @param targetPos The position for the camera to look at.
     */
    void lookAtTarget(glm::vec3 targetPos);

    /**
     * @brief Gets the camera's view frustum.
     *
     * Calculates the six clipping planes from the camera's view and
     * projection matrices.
     *
     * @param aspectRatio The viewport width-to-height ratio.
     * @return The camera's view frustum.
     */
    const Frustum& getFrustum(float aspectRatio) const;

    /** @brief Distance to the near clipping plane. */
    float nearPlane = getEngineConfig().camera_near_plane;

    /** @brief Distance to the far clipping plane. */
    float farPlane = getEngineConfig().camera_far_plane;

protected:
    /** @brief Cached view frustum used for frustum culling. */
    mutable Frustum frustum;
};

/**
 * @brief Perspective camera defined by a transform.
 */
class PerspectiveCamera : public Camera {
public:
    /**
     * @brief Creates a perspective camera.
     *
     * @param startPos The initial camera position.
     * @param fov The vertical field of view in degrees.
     * @param nearPlane The near clipping plane distance.
     * @param farPlane The far clipping plane distance.
     */
    PerspectiveCamera(glm::vec3 startPos = glm::vec3(0.0f, 0.0f, 3.0f), float fov = 45.0f, float nearPlane = getEngineConfig().camera_near_plane,
                      float farPlane = getEngineConfig().camera_far_plane);

    /**
     * @brief Gets the perspective view matrix.
     *
     * @return The view matrix.
     */
    glm::mat4 getViewMatrix() const override;

    /**
     * @brief Gets the perspective projection matrix.
     *
     * @param aspectRatio The viewport width-to-height ratio.
     * @return The projection matrix.
     */
    glm::mat4 getProjectionMatrix(float aspectRatio) const override;

    /** @brief Vertical field of view in degrees. */
    float fov = 45.0f;
};

/**
 * @brief Perspective camera with movement and FPS-style rotation controls.
 */
class MovingCamera : public PerspectiveCamera {
public:
    /**
     * @brief Creates a moving perspective camera.
     *
     * @param startPos Initial camera position.
     * @param fov Vertical field of view in degrees.
     * @param nearPlane Near clipping plane distance.
     * @param farPlane Far clipping plane distance.
     */
    MovingCamera(glm::vec3 startPos = glm::vec3(0.0f, 0.0f, 5.0f), float fov = 45.0f, float nearPlane = getEngineConfig().camera_near_plane,
                 float farPlane = getEngineConfig().camera_far_plane);

    /**
     * @brief Moves the camera along the given direction.
     *
     * @param direction Movement vector.
     * @param deltaTime Elapsed frame time in seconds.
     */
    void move(glm::vec3 direction, float deltaTime);

    /**
     * @brief Rotates the camera using FPS yaw and pitch offsets.
     *
     * @param xOffset Horizontal rotation offset.
     * @param yOffset Vertical rotation offset.
     */
    void rotate(float xOffset, float yOffset);

    /** @brief Movement speed in world units per millisecond. */
    float speed;

    /** @brief Multiplier applied to rotation input offsets. */
    float sensitivity;
};

/**
 * @brief Orthographic camera defined by a transform.
 *
 * Uses an orthographic projection where objects retain their apparent
 * size regardless of their distance from the camera.
 */
class OrthographicCamera : public Camera {
public:
    /**
     * @brief Creates an orthographic camera.
     *
     * @param startPos The initial camera position.
     * @param nearPlane The near clipping plane distance.
     * @param farPlane The far clipping plane distance.
     * @param size The vertical size of the orthographic view.
     */
    OrthographicCamera(glm::vec3 startPos = glm::vec3(0.0f, 0.0f, 3.0f), float nearPlane = getEngineConfig().camera_near_plane,
                       float farPlane = getEngineConfig().camera_far_plane, float size = 10.0f);

    /**
     * @brief Gets the orthographic view matrix.
     *
     * @return The view matrix.
     */
    glm::mat4 getViewMatrix() const override;

    /**
     * @brief Gets the orthographic projection matrix.
     *
     * @param aspectRatio The viewport width-to-height ratio.
     * @return The projection matrix.
     */
    glm::mat4 getProjectionMatrix(float aspectRatio) const override;

    /** @brief Vertical size of the orthographic view. */
    float size = 10.0f;
};

} // namespace knot