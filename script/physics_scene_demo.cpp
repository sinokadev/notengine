// SPDX-License-Identifier: CC0 or Unlicense
// Copyright 2026 SinokaDev

// Minimal scene + player + automatic mesh-collision demo.
// Single translation unit; links only the external notengine and Jolt libraries.
#include <algorithm>
#include <array>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <Jolt/Jolt.h>
#include <Jolt/RegisterTypes.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <knot/engine.h>
#include <knot/event.h>
#include <knot/scene.h>
#include <knot/utility.h>

namespace {
using Triangle = std::array<glm::vec3, 3>;
constexpr float fixedStep = 1.0f / 120.0f;
constexpr float eyeHeight = 1.5f;
constexpr JPH::ObjectLayer staticLayer = 0, movingLayer = 1;

JPH::Vec3 toJolt(const glm::vec3& v) { return {v.x, v.y, v.z}; }
JPH::Quat toJolt(const glm::quat& q) { return {q.x, q.y, q.z, q.w}; }

struct BroadLayers final : JPH::BroadPhaseLayerInterface {
    JPH::uint GetNumBroadPhaseLayers() const override { return 2; }
    JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer layer) const override {
        return JPH::BroadPhaseLayer(static_cast<JPH::uint8>(layer));
    }
};
struct ObjectPairs final : JPH::ObjectLayerPairFilter {
    bool ShouldCollide(JPH::ObjectLayer a, JPH::ObjectLayer b) const override {
        return a == movingLayer || b == movingLayer;
    }
};
struct ObjectBroad final : JPH::ObjectVsBroadPhaseLayerFilter {
    bool ShouldCollide(JPH::ObjectLayer a, JPH::BroadPhaseLayer b) const override {
        return a == movingLayer || b.GetValue() == movingLayer;
    }
};

class Physics {
    struct Runtime {
        Runtime() {
            JPH::RegisterDefaultAllocator();
            JPH::Factory::sInstance = new JPH::Factory();
            JPH::RegisterTypes();
        }
        ~Runtime() {
            JPH::UnregisterTypes();
            delete JPH::Factory::sInstance;
            JPH::Factory::sInstance = nullptr;
        }
    } runtime;
    BroadLayers layers;
    ObjectPairs pairs;
    ObjectBroad broad;
    JPH::TempAllocatorImpl allocator{16 * 1024 * 1024};
    JPH::JobSystemSingleThreaded jobs{JPH::cMaxPhysicsJobs};
    JPH::PhysicsSystem system;
    JPH::Ref<JPH::CharacterVirtual> character;

public:
    Physics() {
        system.Init(65536, 0, 65536, 10240, layers, broad, pairs);
        system.SetGravity(JPH::Vec3(0, -20, 0));
    }

    void addMesh(const std::vector<Triangle>& triangles, const glm::vec3& position,
                 const glm::quat& rotation) {
        JPH::TriangleList mesh;
        for (const auto& t : triangles) {
            const glm::vec3 n = glm::cross(t[1] - t[0], t[2] - t[0]);
            if (glm::dot(n, n) > 1e-12f)
                mesh.emplace_back(toJolt(t[0]), toJolt(t[1]), toJolt(t[2]));
        }

        if (mesh.empty()) return;

        auto shape = JPH::MeshShapeSettings(mesh).Create();
        if (shape.HasError()) throw std::runtime_error(shape.GetError().c_str());

        JPH::BodyCreationSettings settings(shape.Get(), JPH::RVec3(toJolt(position)), toJolt(rotation),
                                           JPH::EMotionType::Static, staticLayer);
        auto id = system.GetBodyInterface().CreateAndAddBody(settings, JPH::EActivation::DontActivate);
        if (id.IsInvalid()) throw std::runtime_error("Jolt body capacity exceeded");
    }

    void spawn(const glm::vec3& feet) {
        JPH::CharacterVirtualSettings settings;
        settings.mShape = new JPH::CapsuleShape(0.6f, 0.3f);
        settings.mShapeOffset = JPH::Vec3(0, 0.9f, 0);
        settings.mSupportingVolume = JPH::Plane(JPH::Vec3::sAxisY(), -0.3f);
        settings.mMaxSlopeAngle = JPH::DegreesToRadians(45.0f);

        character = new JPH::CharacterVirtual(&settings, JPH::RVec3(toJolt(feet)), JPH::Quat::sIdentity(), 0, &system);
        character->RefreshContacts(system.GetDefaultBroadPhaseLayerFilter(movingLayer),
                                   system.GetDefaultLayerFilter(movingLayer), {}, {}, allocator);
    }

    glm::vec3 eye() const {
        const auto p = character->GetPosition();
        return {p.GetX(), p.GetY() + eyeHeight, p.GetZ()};
    }

    void step(const glm::vec3& direction, bool jump) {
        character->UpdateGroundVelocity();

        auto velocity = JPH::Vec3(0, character->GetLinearVelocity().GetY(), 0);
        if (character->GetGroundState() == JPH::CharacterBase::EGroundState::OnGround &&
            velocity.GetY() - character->GetGroundVelocity().GetY() < 0.1f) {
            velocity = character->GetGroundVelocity();
            if (jump) velocity += JPH::Vec3(0, 6, 0);
        }

        velocity += toJolt(direction * 5.0f);
        velocity += system.GetGravity() * fixedStep;
        character->SetLinearVelocity(velocity);

        JPH::CharacterVirtual::ExtendedUpdateSettings settings;
        settings.mWalkStairsStepUp = JPH::Vec3(0, 0.3f, 0);
        settings.mStickToFloorStepDown = JPH::Vec3(0, 0.3f, 0);

        character->ExtendedUpdate(fixedStep, system.GetGravity(), settings,
                                  system.GetDefaultBroadPhaseLayerFilter(movingLayer),
                                  system.GetDefaultLayerFilter(movingLayer), {}, {}, allocator);
        system.Update(fixedStep, 1, &allocator, &jobs);
    }
};
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::cerr << "Usage: physics_scene_demo <scene.seno|scene.gltf|scene.glb> [spawn-x spawn-y spawn-z]\n";
        return 2;
    }

    const std::string path = argv[1];
    glm::vec3 spawn(0.0f);
    if (argc >= 5)
        spawn = {std::stof(argv[2]), std::stof(argv[3]), std::stof(argv[4])};

    knot::Engine engine;
    if (!engine.init(1280, 720, "Physics Scene Demo"))
        return 1;

    knot::Scene scene;
    const bool loaded = path.size() >= 5 && path.substr(path.size() - 5) == ".seno"
                            ? scene.loadSeno(path)
                            : scene.loadGLTF(path);
    if (!loaded) {
        std::cerr << "Could not load scene: " << path << '\n';
        return 1;
    }

    scene.setCamera(std::make_shared<knot::MovingCamera>(spawn + glm::vec3(0, eyeHeight, 0)));
    Physics physics;

    // Every renderable object's indexed mesh becomes a collision mesh. Object
    // scale and pivot are baked into vertices; position and rotation stay on body.
    size_t collisionCount = 0;
    for (const auto& object : scene.getObjectManager().getObjects()) {
        if (!object || !object->model)
            continue;

        const glm::vec3 origin = object->position + object->pivot;
        const glm::mat4 local = glm::scale(glm::mat4(1.0f), object->scale) *
                                glm::translate(glm::mat4(1.0f), -object->pivot);
        std::vector<Triangle> triangles;
        for (const auto& sub : object->model->subMeshes) {
            if (!sub.mesh)
                continue;
            const auto& mesh = *sub.mesh;
            for (size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
                Triangle tri;
                for (size_t v = 0; v < 3; ++v)
                    tri[v] = glm::vec3(local * glm::vec4(mesh.vertices.at(mesh.indices[i + v]).Position, 1.0f));
                triangles.push_back(tri);
            }
        }
        if (!triangles.empty()) {
            physics.addMesh(triangles, origin, object->rotation);
            ++collisionCount;
        }
    }

    physics.spawn(spawn);

    auto* window = engine.getWindow().getHandle();
    glfwSetInputMode(window, GLFW_CURSOR, GLFW_CURSOR_DISABLED);
    std::unordered_map<knot::ScanCode, bool> keys;
    float cursorX = 640.0f, cursorY = 360.0f;
    float accumulator = 0.0f;

    scene.setUpdateCallback([&](knot::Scene& current, float dt) {
        auto& camera = static_cast<knot::MovingCamera&>(current.getCamera());
        glm::vec3 direction(0.0f);
        glm::vec3 forward = camera.getFront();
        forward.y = 0.0f;
        if (glm::length(forward) > 1e-6f) forward = glm::normalize(forward);
        const glm::vec3 right = camera.getRight();
        if (keys[knot::ScanCode::W]) direction += forward;
        if (keys[knot::ScanCode::S]) direction -= forward;
        if (keys[knot::ScanCode::A]) direction -= right;
        if (keys[knot::ScanCode::D]) direction += right;
        if (glm::length(direction) > 1e-6f) direction = glm::normalize(direction);

        accumulator += std::clamp(dt, 0.0f, 0.1f);
        while (accumulator >= fixedStep) {
            physics.step(direction, keys[knot::ScanCode::SPACE]);
            accumulator -= fixedStep;
        }
        camera.position = physics.eye();
    });

    engine.setEventCallback([&](knot::Event& event) {
        if (event.type == knot::KeyInput) {
            if (event.action == knot::KeyState::PRESS) {
                keys[event.key] = true;
                if (event.key == knot::ScanCode::SPACE) keys[event.key] = true;
                if (event.key == knot::ScanCode::ESCAPE) {
                    glfwSetInputMode(window, GLFW_CURSOR, GLFW_CURSOR_NORMAL);
                    event.handled = true;
                }
            } else if (event.action == knot::KeyState::RELEASE) {
                keys[event.key] = false;
                if (event.key == knot::ScanCode::SPACE) keys[event.key] = false;
            }
        } else if (event.type == knot::MouseMoved) {
            const float dx = static_cast<float>(event.x) - cursorX;
            const float dy = cursorY - static_cast<float>(event.y);
            cursorX = static_cast<float>(event.x);
            cursorY = static_cast<float>(event.y);
            static_cast<knot::MovingCamera&>(scene.getCamera()).rotate(dx, dy);
            event.handled = true;
        }
    });

    std::cout << "Loaded " << collisionCount << " collision meshes. WASD move, mouse look, Space jump.\n";
    engine.setScene(scene);
    return engine.run();
}
