#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <knot/resources.h>
#include <knot/scene.h>
#include <knot/utility/bounds.h>

namespace knot {

/** @brief Opaque handle identifying a body inside a PhysicsBackend. */
using PhysicsBodyId = std::uint64_t;
/** @brief Sentinel value representing an invalid physics body handle. */
inline constexpr PhysicsBodyId kInvalidPhysicsBody = 0;

/** @brief Motion behavior of a rigid body. */
enum class PhysicsMotionType : std::uint8_t {
    Static,
    Kinematic,
    Dynamic,
};

/** @brief Supported collider shape categories for backend adapters. */
enum class PhysicsShapeType : std::uint8_t {
    Box,
    Sphere,
    Capsule,
    TriangleMesh,
};

/** @brief Backend-independent collider description. */
struct PhysicsColliderDesc {
    PhysicsShapeType type = PhysicsShapeType::Box;
    /** @brief Box half-extents (used when type == Box). */
    glm::vec3 halfExtents{0.5f};
    /** @brief Sphere or capsule radius (used when type == Sphere or Capsule). */
    float radius = 0.5f;
    /** @brief Capsule cylinder half-height (used when type == Capsule). */
    float halfHeight = 0.5f;
    /** @brief Local triangle list (used when type == TriangleMesh). */
    std::vector<Triangle> triangles;
};

/** @brief Backend-independent rigid body creation parameters. */
struct PhysicsBodyDesc {
    PhysicsMotionType motionType = PhysicsMotionType::Static;
    PhysicsColliderDesc collider{};
    glm::vec3 position{0.0f};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    float mass = 1.0f;
    float friction = 0.5f;
    float restitution = 0.0f;
    /** @brief Arbitrary layer/channel index interpreted by the backend. */
    std::uint32_t layer = 0;
};

/** @brief Result returned by PhysicsBackend::raycast(). */
struct PhysicsRaycastHit {
    PhysicsBodyId body = kInvalidPhysicsBody;
    glm::vec3 point{0.0f};
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
    float distance = 0.0f;
};

/**
 * @brief Backend-agnostic physics interface.
 *
 * Implement this small adapter interface for Jolt, Bullet, PhysX, or a custom
 * solver so Knot scenes can swap physics libraries without changing game code.
 */
class PhysicsBackend {
public:
    virtual ~PhysicsBackend() = default;

    /** @brief Creates a body in the backend and returns its opaque handle (0 on failure). */
    virtual PhysicsBodyId createBody(const PhysicsBodyDesc& desc) = 0;

    /** @brief Removes a previously created body from the backend. */
    virtual void removeBody(PhysicsBodyId id) = 0;

    /** @brief Reads the world-space transform of @p id. Returns false if the body does not exist. */
    virtual bool getBodyTransform(PhysicsBodyId id, glm::vec3& outPosition, glm::quat& outRotation) const = 0;

    /** @brief Writes the world-space transform of @p id (typically for Kinematic bodies). */
    virtual void setBodyTransform(PhysicsBodyId id, const glm::vec3& position, const glm::quat& rotation) = 0;

    /** @brief Advances the physics simulation by @p dt seconds. */
    virtual void step(float dt) = 0;

    /** @brief Optional raycast query. Backends that do not support raycasts may return std::nullopt. */
    virtual std::optional<PhysicsRaycastHit> raycast(const glm::vec3& /*origin*/, const glm::vec3& /*direction*/, float /*maxDistance*/) const {
        return std::nullopt;
    }
};

/**
 * @brief Thin glue layer pairing knot::Object instances with any PhysicsBackend.
 *
 * Supports fixed-timestep stepping, automatic static scene triangle ingestion,
 * bidirectional transform sync (Dynamic -> Object, Object -> Kinematic), and
 * backend-powered object picking.
 */
class PhysicsWorld {
public:
    explicit PhysicsWorld(std::shared_ptr<PhysicsBackend> backend, float fixedStepSeconds = 1.0f / 60.0f)
        : backend(std::move(backend)), fixedStep(fixedStepSeconds > 0.0f ? fixedStepSeconds : (1.0f / 60.0f)) {
    }

    ~PhysicsWorld() {
        clear();
    }

    PhysicsWorld(const PhysicsWorld&) = delete;
    PhysicsWorld& operator=(const PhysicsWorld&) = delete;

    /** @brief Creates a physics body and binds it to @p object. */
    PhysicsBodyId bindObject(Object& object, const PhysicsBodyDesc& desc) {
        if (!backend) {
            return kInvalidPhysicsBody;
        }
        const PhysicsBodyId id = backend->createBody(desc);
        if (id == kInvalidPhysicsBody) {
            return kInvalidPhysicsBody;
        }
        bindings[id] = Binding{&object, desc.motionType};
        return id;
    }

    /** @brief Convenience helper that creates a static TriangleMesh collider from @p object's current model. */
    PhysicsBodyId addStaticMeshCollider(Object& object, std::uint32_t layer = 0) {
        if (!backend || !object.model) {
            return kInvalidPhysicsBody;
        }

        PhysicsBodyDesc desc;
        desc.motionType = PhysicsMotionType::Static;
        desc.layer = layer;
        desc.position = object.position;
        desc.rotation = object.rotation;
        desc.collider.type = PhysicsShapeType::TriangleMesh;
        desc.collider.triangles = extractTriangles(*object.model, object.scale);
        if (desc.collider.triangles.empty()) {
            return kInvalidPhysicsBody;
        }
        return bindObject(object, desc);
    }

    /** @brief Registers static TriangleMesh colliders for every object with a model in @p scene. */
    std::size_t addStaticSceneColliders(Scene& scene, std::uint32_t layer = 0) {
        std::size_t added = 0;
        for (const auto& objPtr : scene.getObjectManager().getObjects()) {
            if (!objPtr || !objPtr->model) {
                continue;
            }
            if (addStaticMeshCollider(*objPtr, layer) != kInvalidPhysicsBody) {
                ++added;
            }
        }
        return added;
    }

    /** @brief Unbinds and removes @p id from the backend. */
    void removeBody(PhysicsBodyId id) {
        if (backend && id != kInvalidPhysicsBody) {
            backend->removeBody(id);
        }
        bindings.erase(id);
    }

    /** @brief Removes all bound bodies from the backend. */
    void clear() {
        if (backend) {
            for (const auto& [id, binding] : bindings) {
                (void)binding;
                backend->removeBody(id);
            }
        }
        bindings.clear();
        accumulator = 0.0f;
    }

    /** @brief Pushes kinematic object transforms, steps using a fixed timestep accumulator, and pulls dynamic transforms back. */
    int update(float deltaTime, int maxSubsteps = 8) {
        if (!backend || deltaTime <= 0.0f) {
            return 0;
        }

        pushKinematicTransforms();

        accumulator += deltaTime;
        int steps = 0;
        while (accumulator >= fixedStep && steps < maxSubsteps) {
            backend->step(fixedStep);
            accumulator -= fixedStep;
            ++steps;
        }

        if (steps > 0) {
            pullDynamicTransforms();
        }
        return steps;
    }

    /** @brief Copies Object transforms to the backend for all Kinematic bodies. */
    void pushKinematicTransforms() {
        if (!backend) {
            return;
        }
        for (const auto& [id, binding] : bindings) {
            if (binding.object && binding.motionType == PhysicsMotionType::Kinematic) {
                backend->setBodyTransform(id, binding.object->position, binding.object->rotation);
            }
        }
    }

    /** @brief Copies backend body transforms to Objects for all Dynamic bodies. */
    void pullDynamicTransforms() {
        if (!backend) {
            return;
        }
        for (const auto& [id, binding] : bindings) {
            if (binding.object && binding.motionType == PhysicsMotionType::Dynamic) {
                glm::vec3 pos{};
                glm::quat rot{};
                if (backend->getBodyTransform(id, pos, rot)) {
                    binding.object->position = pos;
                    binding.object->rotation = rot;
                }
            }
        }
    }

    /** @brief Queries the backend raycast and returns the bound Object, or nullptr on miss. */
    Object* pickObject(const glm::vec3& origin, const glm::vec3& direction, float maxDistance, PhysicsRaycastHit* outHit = nullptr) const {
        if (!backend) {
            return nullptr;
        }
        const auto hit = backend->raycast(origin, direction, maxDistance);
        if (!hit) {
            return nullptr;
        }
        if (outHit) {
            *outHit = *hit;
        }
        const auto it = bindings.find(hit->body);
        return (it != bindings.end()) ? it->second.object : nullptr;
    }

    /** @brief Returns the underlying backend adapter. */
    const std::shared_ptr<PhysicsBackend>& getBackend() const {
        return backend;
    }

    /** @brief Returns the fixed simulation timestep in seconds. */
    float getFixedStep() const {
        return fixedStep;
    }

    /** @brief Returns the number of bound bodies. */
    std::size_t bodyCount() const {
        return bindings.size();
    }

private:
    struct Binding {
        Object* object = nullptr;
        PhysicsMotionType motionType = PhysicsMotionType::Static;
    };

    std::shared_ptr<PhysicsBackend> backend;
    float fixedStep = 1.0f / 60.0f;
    float accumulator = 0.0f;
    std::unordered_map<PhysicsBodyId, Binding> bindings;
};

} // namespace knot
