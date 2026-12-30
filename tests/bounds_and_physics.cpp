// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 SinokaDev

#include <knot/utility/bounds.h>
#include <knot/utility/physics.h>

#include <cmath>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <unordered_map>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

std::shared_ptr<knot::Model> makeTriangleModel(float scale = 1.0f) {
    auto mesh = std::make_shared<knot::Mesh>();
    mesh->vertices.push_back({{-scale, -scale, 0.0f}, {0, 0}, {0, 0, 1}, {1, 0, 0}});
    mesh->vertices.push_back({{scale, -scale, 0.0f}, {1, 0}, {0, 0, 1}, {1, 0, 0}});
    mesh->vertices.push_back({{0.0f, scale, 0.0f}, {0.5f, 1}, {0, 0, 1}, {1, 0, 0}});
    mesh->indices = {0, 1, 2};

    auto model = std::make_shared<knot::Model>();
    model->subMeshes.push_back({mesh, nullptr});
    return model;
}

class MockPhysicsBackend final : public knot::PhysicsBackend {
public:
    struct Body {
        knot::PhysicsBodyDesc desc;
        glm::vec3 position{0.0f};
        glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    };

    knot::PhysicsBodyId createBody(const knot::PhysicsBodyDesc& desc) override {
        const knot::PhysicsBodyId id = nextId++;
        bodies.emplace(id, Body{desc, desc.position, desc.rotation});
        return id;
    }

    void removeBody(knot::PhysicsBodyId id) override {
        bodies.erase(id);
    }

    bool getBodyTransform(knot::PhysicsBodyId id, glm::vec3& outPosition, glm::quat& outRotation) const override {
        const auto it = bodies.find(id);
        if (it == bodies.end()) {
            return false;
        }
        outPosition = it->second.position;
        outRotation = it->second.rotation;
        return true;
    }

    void setBodyTransform(knot::PhysicsBodyId id, const glm::vec3& position, const glm::quat& rotation) override {
        if (auto it = bodies.find(id); it != bodies.end()) {
            it->second.position = position;
            it->second.rotation = rotation;
        }
    }

    void step(float dt) override {
        ++stepCount;
        for (auto& [id, body] : bodies) {
            (void)id;
            if (body.desc.motionType == knot::PhysicsMotionType::Dynamic) {
                body.position.y -= 10.0f * dt;
            }
        }
    }

    std::optional<knot::PhysicsRaycastHit> raycast(const glm::vec3& origin, const glm::vec3& direction, float maxDistance) const override {
        knot::PhysicsRaycastHit best;
        best.distance = maxDistance;
        for (const auto& [id, body] : bodies) {
            knot::AABB box;
            box.min = body.position - glm::vec3(1.0f);
            box.max = body.position + glm::vec3(1.0f);
            float t = 0.0f;
            if (box.intersectRay(origin, direction, t) && t < best.distance) {
                best.body = id;
                best.distance = t;
                best.point = origin + direction * t;
            }
        }
        return best.body != knot::kInvalidPhysicsBody ? std::optional<knot::PhysicsRaycastHit>(best) : std::nullopt;
    }

    knot::PhysicsBodyId nextId = 1;
    int stepCount = 0;
    std::unordered_map<knot::PhysicsBodyId, Body> bodies;
};

} // namespace

int main() {
    try {
        // 1. AABB & ray picking
        knot::Scene scene;
        auto nearObj = std::make_shared<knot::Object>(makeTriangleModel(1.0f));
        nearObj->position = glm::vec3(0.0f, 0.0f, -3.0f);
        auto farObj = std::make_shared<knot::Object>(makeTriangleModel(1.0f));
        farObj->position = glm::vec3(0.0f, 0.0f, -8.0f);
        scene.getObjectManager().registerObject(nearObj);
        scene.getObjectManager().registerObject(farObj);

        const knot::AABB worldNear = knot::computeWorldAABB(*nearObj);
        require(worldNear.isValid(), "world AABB should be valid");
        require(std::fabs(worldNear.center().z - (-3.0f)) < 1e-4f, "world AABB center z mismatch");
        require(knot::pickObjectByRay(scene, {0, 0, 0}, {0, 0, -1}, 20.0f) == nearObj.get(), "ray pick should return near object");
        require(knot::pickObjectByRay(scene, {0, 0, 0}, {0, 1, 0}, 20.0f) == nullptr, "ray miss should return nullptr");

        const auto tris = knot::extractTriangles(*nearObj->model, glm::vec3(2.0f));
        require(tris.size() == 1, "extractTriangles should return 1 triangle");
        require(std::fabs(tris[0][1].x - 2.0f) < 1e-4f, "extractTriangles should apply scale");

        // 2. PhysicsWorld + mock backend
        auto backend = std::make_shared<MockPhysicsBackend>();
        knot::PhysicsWorld world(backend, 1.0f / 60.0f);

        require(world.addStaticSceneColliders(scene) == 2, "addStaticSceneColliders should register 2 static meshes");

        auto dynObj = std::make_shared<knot::Object>(makeTriangleModel(0.5f));
        dynObj->position = glm::vec3(5.0f, 10.0f, 0.0f);
        knot::PhysicsBodyDesc dynDesc;
        dynDesc.motionType = knot::PhysicsMotionType::Dynamic;
        dynDesc.position = dynObj->position;
        world.bindObject(*dynObj, dynDesc);

        const int steps = world.update(1.0f / 30.0f);
        require(steps == 2, "fixed timestep update should execute 2 substeps");
        require(dynObj->position.y < 10.0f, "dynamic object position should sync from backend");

        auto kinObj = std::make_shared<knot::Object>(makeTriangleModel(0.5f));
        kinObj->position = glm::vec3(1.0f, 2.0f, 3.0f);
        knot::PhysicsBodyDesc kinDesc;
        kinDesc.motionType = knot::PhysicsMotionType::Kinematic;
        kinDesc.position = {0.0f, 0.0f, 0.0f};
        const auto kinId = world.bindObject(*kinObj, kinDesc);
        world.pushKinematicTransforms();
        glm::vec3 outPos{};
        glm::quat outRot{};
        require(backend->getBodyTransform(kinId, outPos, outRot), "kinematic body missing");
        require(glm::length(outPos - kinObj->position) < 1e-4f, "kinematic transform should push to backend");

        knot::PhysicsRaycastHit hit;
        require(world.pickObject({5.0f, dynObj->position.y, 5.0f}, {0.0f, 0.0f, -1.0f}, 20.0f, &hit) == dynObj.get(),
                "PhysicsWorld::pickObject should return dynamic object");

        world.clear();
        require(world.bodyCount() == 0 && backend->bodies.empty(), "clear() should remove all backend bodies");

        std::cout << "[PASS] bounds_and_physics tests\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "[FAIL] " << e.what() << '\n';
        return 1;
    }
}
