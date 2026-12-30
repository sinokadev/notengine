// SPDX-License-Identifier: CC0 or Unlicense
// Copyright 2026 SinokaDev
#pragma once

#include <knot/utility/physics.h>

#include <Jolt/Jolt.h>
#include <Jolt/RegisterTypes.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/PhysicsSystem.h>

#include <algorithm>
#include <cstdint>
#include <stdexcept>
#include <unordered_map>

namespace knot::physics {

/** @brief Jolt Physics adapter implementing knot::PhysicsBackend. */
class JoltBackend final : public knot::PhysicsBackend {
public:
    static constexpr JPH::ObjectLayer kStaticLayer = 0;
    static constexpr JPH::ObjectLayer kMovingLayer = 1;

    explicit JoltBackend(const glm::vec3& gravity = glm::vec3(0.0f, -15.0f, 0.0f)) {
        system.Init(65536, 0, 65536, 10240, broadLayers, objectBroadFilter, objectPairFilter);
        system.SetGravity(toJolt(gravity));
    }

    ~JoltBackend() override {
        auto& bi = system.GetBodyInterface();
        for (const auto& [handle, bodyId] : handleToBody) {
            (void)handle;
            if (!bodyId.IsInvalid()) {
                bi.RemoveBody(bodyId);
                bi.DestroyBody(bodyId);
            }
        }
        handleToBody.clear();
        bodyToHandle.clear();
    }

    knot::PhysicsBodyId createBody(const knot::PhysicsBodyDesc& desc) override {
        JPH::ShapeRefC shape = buildShape(desc.collider);
        if (!shape) {
            return knot::kInvalidPhysicsBody;
        }

        const JPH::EMotionType motion = toJoltMotion(desc.motionType);
        const JPH::ObjectLayer layer = (desc.motionType == knot::PhysicsMotionType::Static) ? kStaticLayer : kMovingLayer;

        JPH::BodyCreationSettings settings(shape, JPH::RVec3(toJolt(desc.position)), toJolt(desc.rotation), motion, layer);
        settings.mFriction = desc.friction;
        settings.mRestitution = desc.restitution;
        if (desc.motionType == knot::PhysicsMotionType::Dynamic) {
            settings.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
            settings.mMassPropertiesOverride.mMass = std::max(0.001f, desc.mass);
        }

        const JPH::EActivation activation =
            (desc.motionType == knot::PhysicsMotionType::Static) ? JPH::EActivation::DontActivate : JPH::EActivation::Activate;
        const JPH::BodyID joltId = system.GetBodyInterface().CreateAndAddBody(settings, activation);
        if (joltId.IsInvalid()) {
            return knot::kInvalidPhysicsBody;
        }

        const knot::PhysicsBodyId handle = nextHandle++;
        handleToBody.emplace(handle, joltId);
        bodyToHandle.emplace(joltId.GetIndexAndSequenceNumber(), handle);
        return handle;
    }

    void removeBody(knot::PhysicsBodyId id) override {
        const auto it = handleToBody.find(id);
        if (it == handleToBody.end()) {
            return;
        }
        const JPH::BodyID joltId = it->second;
        bodyToHandle.erase(joltId.GetIndexAndSequenceNumber());
        handleToBody.erase(it);

        auto& bi = system.GetBodyInterface();
        bi.RemoveBody(joltId);
        bi.DestroyBody(joltId);
    }

    bool getBodyTransform(knot::PhysicsBodyId id, glm::vec3& outPosition, glm::quat& outRotation) const override {
        const auto it = handleToBody.find(id);
        if (it == handleToBody.end()) {
            return false;
        }
        const auto& bi = system.GetBodyInterface();
        outPosition = fromJolt(bi.GetPosition(it->second));
        outRotation = fromJolt(bi.GetRotation(it->second));
        return true;
    }

    void setBodyTransform(knot::PhysicsBodyId id, const glm::vec3& position, const glm::quat& rotation) override {
        const auto it = handleToBody.find(id);
        if (it == handleToBody.end()) {
            return;
        }
        system.GetBodyInterface().SetPositionAndRotation(it->second, JPH::RVec3(toJolt(position)), toJolt(rotation), JPH::EActivation::Activate);
    }

    void step(float dt) override {
        system.Update(dt, 1, &tempAllocator, &jobSystem);
    }

    std::optional<knot::PhysicsRaycastHit> raycast(const glm::vec3& origin, const glm::vec3& direction, float maxDistance) const override {
        const float len = glm::length(direction);
        if (len <= 1e-6f || maxDistance <= 0.0f) {
            return std::nullopt;
        }

        const glm::vec3 dir = direction / len;
        const JPH::RRayCast ray{JPH::RVec3(toJolt(origin)), toJolt(dir * maxDistance)};
        JPH::RayCastResult result;
        if (!system.GetNarrowPhaseQuery().CastRay(ray, result)) {
            return std::nullopt;
        }

        const auto it = bodyToHandle.find(result.mBodyID.GetIndexAndSequenceNumber());
        if (it == bodyToHandle.end()) {
            return std::nullopt;
        }

        knot::PhysicsRaycastHit hit;
        hit.body = it->second;
        hit.distance = result.mFraction * maxDistance;
        hit.point = origin + dir * hit.distance;
        return hit;
    }

    /** @brief Optional Jolt-specific convenience: sets a body's linear velocity. */
    void setLinearVelocity(knot::PhysicsBodyId id, const glm::vec3& velocity) {
        if (const auto it = handleToBody.find(id); it != handleToBody.end()) {
            system.GetBodyInterface().SetLinearVelocity(it->second, toJolt(velocity));
        }
    }

    /** @brief Optional Jolt-specific convenience: applies an impulse to a dynamic body. */
    void addImpulse(knot::PhysicsBodyId id, const glm::vec3& impulse) {
        if (const auto it = handleToBody.find(id); it != handleToBody.end()) {
            system.GetBodyInterface().AddImpulse(it->second, toJolt(impulse));
        }
    }

    JPH::PhysicsSystem& getSystem() {
        return system;
    }

private:
    struct RuntimeGuard {
        RuntimeGuard() {
            JPH::RegisterDefaultAllocator();
            JPH::Factory::sInstance = new JPH::Factory();
            JPH::RegisterTypes();
        }
        ~RuntimeGuard() {
            JPH::UnregisterTypes();
            delete JPH::Factory::sInstance;
            JPH::Factory::sInstance = nullptr;
        }
    };

    struct BroadLayerInterface final : JPH::BroadPhaseLayerInterface {
        JPH::uint GetNumBroadPhaseLayers() const override {
            return 2;
        }
        JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer layer) const override {
            return JPH::BroadPhaseLayer(static_cast<JPH::uint8>(layer));
        }
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
        const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer layer) const override {
            switch (static_cast<JPH::ObjectLayer>(layer.GetValue())) {
            case kStaticLayer:
                return "STATIC";
            case kMovingLayer:
                return "MOVING";
            default:
                return "UNKNOWN";
            }
        }
#endif
    };

    struct ObjectLayerPairFilterImpl final : JPH::ObjectLayerPairFilter {
        bool ShouldCollide(JPH::ObjectLayer a, JPH::ObjectLayer b) const override {
            return a == kMovingLayer || b == kMovingLayer;
        }
    };

    struct ObjectVsBroadPhaseFilterImpl final : JPH::ObjectVsBroadPhaseLayerFilter {
        bool ShouldCollide(JPH::ObjectLayer a, JPH::BroadPhaseLayer b) const override {
            return a == kMovingLayer || b.GetValue() == kMovingLayer;
        }
    };

    static JPH::Vec3 toJolt(const glm::vec3& v) {
        return {v.x, v.y, v.z};
    }

    static JPH::Quat toJolt(const glm::quat& q) {
        return {q.x, q.y, q.z, q.w};
    }

    static glm::vec3 fromJolt(const JPH::Vec3& v) {
        return {v.GetX(), v.GetY(), v.GetZ()};
    }

    static glm::quat fromJolt(const JPH::Quat& q) {
        return {q.GetW(), q.GetX(), q.GetY(), q.GetZ()};
    }

    static JPH::EMotionType toJoltMotion(knot::PhysicsMotionType type) {
        switch (type) {
        case knot::PhysicsMotionType::Static:
            return JPH::EMotionType::Static;
        case knot::PhysicsMotionType::Kinematic:
            return JPH::EMotionType::Kinematic;
        case knot::PhysicsMotionType::Dynamic:
            return JPH::EMotionType::Dynamic;
        }
        return JPH::EMotionType::Static;
    }

    static JPH::ShapeRefC buildShape(const knot::PhysicsColliderDesc& collider) {
        switch (collider.type) {
        case knot::PhysicsShapeType::Box:
            return JPH::BoxShapeSettings(toJolt(glm::max(collider.halfExtents, glm::vec3(0.01f)))).Create().Get();
        case knot::PhysicsShapeType::Sphere:
            return JPH::SphereShapeSettings(std::max(0.01f, collider.radius)).Create().Get();
        case knot::PhysicsShapeType::Capsule:
            return JPH::CapsuleShapeSettings(std::max(0.01f, collider.halfHeight), std::max(0.01f, collider.radius)).Create().Get();
        case knot::PhysicsShapeType::TriangleMesh: {
            JPH::TriangleList mesh;
            mesh.reserve(collider.triangles.size());
            for (const auto& t : collider.triangles) {
                const glm::vec3 n = glm::cross(t[1] - t[0], t[2] - t[0]);
                if (glm::dot(n, n) > 1e-12f) {
                    mesh.emplace_back(toJolt(t[0]), toJolt(t[1]), toJolt(t[2]));
                }
            }
            if (mesh.empty()) {
                return nullptr;
            }
            auto res = JPH::MeshShapeSettings(mesh).Create();
            if (res.HasError()) {
                throw std::runtime_error(res.GetError().c_str());
            }
            return res.Get();
        }
        }
        return nullptr;
    }

    RuntimeGuard runtime;
    BroadLayerInterface broadLayers;
    ObjectLayerPairFilterImpl objectPairFilter;
    ObjectVsBroadPhaseFilterImpl objectBroadFilter;
    JPH::TempAllocatorImpl tempAllocator{16 * 1024 * 1024};
    JPH::JobSystemSingleThreaded jobSystem{JPH::cMaxPhysicsJobs};
    JPH::PhysicsSystem system;

    knot::PhysicsBodyId nextHandle = 1;
    std::unordered_map<knot::PhysicsBodyId, JPH::BodyID> handleToBody;
    std::unordered_map<std::uint32_t, knot::PhysicsBodyId> bodyToHandle;
};

} // namespace knot::physics
