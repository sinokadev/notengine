#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <vector>

#include <glm/glm.hpp>
#include <knot/mesh.h>
#include <knot/resources.h>
#include <knot/scene.h>

namespace knot {

/** @brief Triangle defined by three vertex positions. */
using Triangle = std::array<glm::vec3, 3>;

/** @brief Axis-aligned bounding box (promoted from script/AABB.cpp). */
struct AABB {
    glm::vec3 min{std::numeric_limits<float>::max()};
    glm::vec3 max{-std::numeric_limits<float>::max()};

    /** @brief Expands this box to include @p p. */
    void expand(const glm::vec3& p) {
        min = glm::min(min, p);
        max = glm::max(max, p);
    }

    /** @brief Expands this box to include @p other when valid. */
    void expand(const AABB& other) {
        if (!other.isValid()) {
            return;
        }
        min = glm::min(min, other.min);
        max = glm::max(max, other.max);
    }

    /** @brief Reports whether the box has valid min <= max bounds. */
    bool isValid() const {
        return min.x <= max.x && min.y <= max.y && min.z <= max.z;
    }

    /** @brief Returns the box center (zero if invalid). */
    glm::vec3 center() const {
        return isValid() ? (min + max) * 0.5f : glm::vec3(0.0f);
    }

    /** @brief Returns the box half-extents (zero if invalid). */
    glm::vec3 halfExtents() const {
        return isValid() ? (max - min) * 0.5f : glm::vec3(0.0f);
    }

    /** @brief Tests intersection with a ray and writes the hit distance to @p tHit. */
    bool intersectRay(const glm::vec3& rayOrigin, const glm::vec3& rayDir, float& tHit) const {
        if (!isValid()) {
            return false;
        }

        float tmin = 0.0f;
        float tmax = std::numeric_limits<float>::max();

        for (int i = 0; i < 3; ++i) {
            const float origin = rayOrigin[i];
            const float dir = rayDir[i];
            const float minB = min[i];
            const float maxB = max[i];

            if (std::abs(dir) < 1e-8f) {
                if (origin < minB || origin > maxB) {
                    return false;
                }
            } else {
                const float invDir = 1.0f / dir;
                float t1 = (minB - origin) * invDir;
                float t2 = (maxB - origin) * invDir;
                if (t1 > t2) {
                    std::swap(t1, t2);
                }

                tmin = std::max(tmin, t1);
                tmax = std::min(tmax, t2);
                if (tmin > tmax) {
                    return false;
                }
            }
        }

        if (tmax < 0.0f) {
            return false;
        }

        tHit = tmin >= 0.0f ? tmin : tmax;
        return true;
    }
};

/** @brief Computes the local-space AABB of a single Mesh. */
inline AABB computeLocalAABB(const Mesh& mesh) {
    AABB box;
    for (const auto& v : mesh.vertices) {
        box.expand(v.Position);
    }
    return box;
}

/** @brief Computes the local-space AABB of a Model across all submeshes. */
inline AABB computeLocalAABB(const Model& model) {
    AABB box;
    for (const auto& sub : model.subMeshes) {
        if (!sub.mesh) {
            continue;
        }
        box.expand(computeLocalAABB(*sub.mesh));
    }
    return box;
}

/** @brief Computes the local-space AABB of an Object's model. */
inline AABB computeLocalAABB(const Object& obj) {
    return obj.model ? computeLocalAABB(*obj.model) : AABB{};
}

/** @brief Computes the world-space AABB of an Object by transforming its vertices. */
inline AABB computeWorldAABB(const Object& obj) {
    AABB box;
    if (!obj.model) {
        return box;
    }

    const glm::mat4 world = obj.getWorldMatrix();
    for (const auto& sub : obj.model->subMeshes) {
        if (!sub.mesh) {
            continue;
        }
        for (const auto& v : sub.mesh->vertices) {
            box.expand(glm::vec3(world * glm::vec4(v.Position, 1.0f)));
        }
    }
    return box;
}

/** @brief Ray-picks the closest Object in @p scene using world-space AABBs. */
inline Object* pickObjectByRay(Scene& scene, const glm::vec3& rayOrigin, const glm::vec3& rayDir, float maxDistance = 6.0f) {
    Object* closestObj = nullptr;
    float closestT = maxDistance;

    for (const auto& objPtr : scene.getObjectManager().getObjects()) {
        if (!objPtr) {
            continue;
        }
        const AABB box = computeWorldAABB(*objPtr);
        float t = 0.0f;
        if (box.intersectRay(rayOrigin, rayDir, t) && t < closestT) {
            closestT = t;
            closestObj = objPtr.get();
        }
    }

    return closestObj;
}

/** @brief Extracts non-degenerate triangles from a Model in model-local space. */
inline std::vector<Triangle> extractTriangles(const Model& model, const glm::vec3& scale = glm::vec3(1.0f)) {
    std::vector<Triangle> triangles;
    for (const auto& sub : model.subMeshes) {
        if (!sub.mesh) {
            continue;
        }
        const auto& verts = sub.mesh->vertices;
        const auto& indices = sub.mesh->indices;
        triangles.reserve(triangles.size() + indices.size() / 3);
        for (std::size_t i = 0; i + 2 < indices.size(); i += 3) {
            const std::size_t i0 = indices[i];
            const std::size_t i1 = indices[i + 1];
            const std::size_t i2 = indices[i + 2];
            if (i0 >= verts.size() || i1 >= verts.size() || i2 >= verts.size()) {
                continue;
            }
            const glm::vec3 a = verts[i0].Position * scale;
            const glm::vec3 b = verts[i1].Position * scale;
            const glm::vec3 c = verts[i2].Position * scale;
            const glm::vec3 n = glm::cross(b - a, c - a);
            if (glm::dot(n, n) > 1e-12f) {
                triangles.push_back({a, b, c});
            }
        }
    }
    return triangles;
}

/** @brief Extracts non-degenerate triangles from an Object in world space. */
inline std::vector<Triangle> extractWorldTriangles(const Object& obj) {
    std::vector<Triangle> triangles;
    if (!obj.model) {
        return triangles;
    }

    const glm::mat4 world = obj.getWorldMatrix();
    for (const auto& sub : obj.model->subMeshes) {
        if (!sub.mesh) {
            continue;
        }
        const auto& verts = sub.mesh->vertices;
        const auto& indices = sub.mesh->indices;
        triangles.reserve(triangles.size() + indices.size() / 3);
        for (std::size_t i = 0; i + 2 < indices.size(); i += 3) {
            const std::size_t i0 = indices[i];
            const std::size_t i1 = indices[i + 1];
            const std::size_t i2 = indices[i + 2];
            if (i0 >= verts.size() || i1 >= verts.size() || i2 >= verts.size()) {
                continue;
            }
            const glm::vec3 a = glm::vec3(world * glm::vec4(verts[i0].Position, 1.0f));
            const glm::vec3 b = glm::vec3(world * glm::vec4(verts[i1].Position, 1.0f));
            const glm::vec3 c = glm::vec3(world * glm::vec4(verts[i2].Position, 1.0f));
            const glm::vec3 n = glm::cross(b - a, c - a);
            if (glm::dot(n, n) > 1e-12f) {
                triangles.push_back({a, b, c});
            }
        }
    }
    return triangles;
}

} // namespace knot
