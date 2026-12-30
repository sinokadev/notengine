// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 SinokaDev

#include <cmath>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <vector>

#include <glm/glm.hpp>
#include <knot/error.h>
#include <knot/post.h>
#include <knot/renderer.h>
#include <knot/utility/mesh_helper.h>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

bool nearEqual(float a, float b, float eps = 1e-4f) {
    return std::fabs(a - b) <= eps;
}

bool isFiniteVec3(const glm::vec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

class DummyPass final : public knot::IPostProcessPass {
public:
    explicit DummyPass(bool* shutdownFlag) : shutdownFlag(shutdownFlag) {
    }

    void onShutdown() override {
        if (shutdownFlag) {
            *shutdownFlag = true;
        }
    }

    knot::VoidResult execute(const knot::PostProcessContext&) override {
        return {};
    }

private:
    bool* shutdownFlag;
};

void testIsValidTriangleList() {
    require(knot::isValidTriangleList({}, 0), "empty index list should be valid");
    require(knot::isValidTriangleList({}, 5), "empty index list with non-zero vertices should be valid");
    require(!knot::isValidTriangleList({0, 1}, 3), "non-multiple-of-3 (2) should fail");
    require(!knot::isValidTriangleList({0, 1, 2, 0}, 3), "non-multiple-of-3 (4) should fail");
    require(knot::isValidTriangleList({0, 1, 2}, 3), "valid triangle should pass");
    require(!knot::isValidTriangleList({0, 1, 3}, 3), "out-of-range index should fail");
    require(!knot::isValidTriangleList({0, 0, 0}, 0), "non-empty indices with zero vertices should fail");
}

void testCalculateMeshTangents() {
    std::vector<knot::Vertex> quad = {
        {{-1.0f, -1.0f, 0.0f}, {0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f}},
        {{1.0f, -1.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f}},
        {{1.0f, 1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f}},
        {{-1.0f, 1.0f, 0.0f}, {0.0f, 1.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f}},
    };
    const std::vector<unsigned int> quadIndices = {0, 1, 2, 0, 2, 3};
    knot::calculateMeshTangents(quad, quadIndices);

    for (const auto& v : quad) {
        require(isFiniteVec3(v.Tangent), "quad tangent must be finite");
        require(nearEqual(glm::length(v.Tangent), 1.0f), "quad tangent must be unit length");
        require(nearEqual(glm::dot(v.Tangent, v.Normal), 0.0f), "quad tangent must be orthogonal to normal");
        require(nearEqual(v.Tangent.x, 1.0f) && nearEqual(v.Tangent.y, 0.0f) && nearEqual(v.Tangent.z, 0.0f),
                "XY quad tangent should point along +X");
        require(nearEqual(v.TangentHandedness, 1.0f), "standard XY quad should have +1 tangent handedness");
    }

    // Mirrored UV quad (U flipped horizontally) must produce -1 tangent handedness.
    std::vector<knot::Vertex> mirrored = {
        {{-1.0f, -1.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f}},
        {{1.0f, -1.0f, 0.0f}, {0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f}},
        {{1.0f, 1.0f, 0.0f}, {0.0f, 1.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f}},
        {{-1.0f, 1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f}},
    };
    knot::calculateMeshTangents(mirrored, quadIndices);
    for (const auto& v : mirrored) {
        require(nearEqual(v.Tangent.x, -1.0f) && nearEqual(v.Tangent.y, 0.0f) && nearEqual(v.Tangent.z, 0.0f),
                "mirrored XY quad tangent should point along -X");
        require(nearEqual(v.TangentHandedness, -1.0f), "mirrored XY quad should have -1 tangent handedness");
    }

    // Degenerate zero-UV triangle must produce finite fallback tangents without NaNs.
    std::vector<knot::Vertex> degen = {
        {{0.0f, 0.0f, 0.0f}, {0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f}},
        {{1.0f, 0.0f, 0.0f}, {0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f}},
        {{0.0f, 1.0f, 0.0f}, {0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f}},
    };
    knot::calculateMeshTangents(degen, {0, 1, 2});
    for (const auto& v : degen) {
        require(isFiniteVec3(v.Tangent) && nearEqual(glm::length(v.Tangent), 1.0f), "degenerate UV triangle must still yield a finite unit tangent");
    }
}

void testPostProcessRegistryAndOptions() {
    auto& renderer = knot::Renderer::get();

    const auto nullAdd = renderer.addPostProcessPass(nullptr);
    require(!nullAdd && nullAdd.error().code == knot::ErrorCode::InvalidArgument, "addPostProcessPass(nullptr) should return InvalidArgument");

    const auto nullRemove = renderer.removePostProcessPass(nullptr);
    require(!nullRemove && nullRemove.error().code == knot::ErrorCode::InvalidArgument,
            "removePostProcessPass(nullptr) should return InvalidArgument");

    const auto nullRemoveShader = renderer.removePostProcessShader(nullptr);
    require(!nullRemoveShader && nullRemoveShader.error().code == knot::ErrorCode::InvalidArgument,
            "removePostProcessShader(nullptr) should return InvalidArgument");

    bool shutdownCalled = false;
    auto dummy = std::make_unique<DummyPass>(&shutdownCalled);
    knot::IPostProcessPass* rawPtr = dummy.get();
    require(static_cast<bool>(renderer.addPostProcessPass(std::move(dummy), knot::PostProcessStage::PreTonemap, "test.custom")),
            "adding custom pass should succeed");
    require(renderer.findPostProcessPass("test.custom") == rawPtr, "findPostProcessPass should find registered pass");
    require(static_cast<bool>(renderer.removePostProcessPass(rawPtr)), "removePostProcessPass should succeed");
    require(shutdownCalled, "removePostProcessPass should invoke onShutdown()");
    require(renderer.findPostProcessPass("test.custom") == nullptr, "removed pass should not be found");
    const auto secondRemove = renderer.removePostProcessPass(rawPtr);
    require(!secondRemove && secondRemove.error().code == knot::ErrorCode::NotFound, "removing already-removed pass should return NotFound");

    // BloomPass option sanitization.
    knot::post::BloomOptions badOpts;
    badOpts.threshold = -2.0f;
    badOpts.knee = 5.0f;
    badOpts.intensity = -1.0f;
    badOpts.filterRadius = -0.5f;
    badOpts.mipCount = 99;
    knot::post::BloomPass bloom(badOpts);
    require(bloom.getOptions().mipCount == 6, "BloomPass mipCount should clamp upper bound to 6");
    require(bloom.getOptions().threshold >= 0.0f && bloom.getOptions().filterRadius >= 0.0f,
            "BloomPass negative non-negative fields should be sanitized");
    require(bloom.getOptions().knee >= 0.0f && bloom.getOptions().knee <= 1.0f, "BloomPass knee should clamp to [0, 1]");
    require(bloom.getOptions().intensity >= 0.0f && bloom.getOptions().intensity <= 1.0f, "BloomPass intensity should clamp to [0, 1]");

    badOpts.mipCount = -3;
    bloom.setOptions(badOpts);
    require(bloom.getOptions().mipCount == 1, "BloomPass mipCount should clamp lower bound to 1");

    // Built-in pass enable/update/disable lifecycle.
    auto checkLifecycle = [](auto enableFn, auto disableFn, const char* name) {
        const auto missing = disableFn();
        require(!missing && missing.error().code == knot::ErrorCode::NotFound, name);
        require(static_cast<bool>(enableFn()), "enable pass failed");
        require(static_cast<bool>(enableFn()), "updating already-enabled pass failed");
        require(static_cast<bool>(disableFn()), "disable pass failed");
        const auto missingAgain = disableFn();
        require(!missingAgain && missingAgain.error().code == knot::ErrorCode::NotFound, name);
    };

    checkLifecycle([] { return knot::post::enableBloom(); }, [] { return knot::post::disableBloom(); }, "bloom lifecycle");
    checkLifecycle([] { return knot::post::enableFxaa(); }, [] { return knot::post::disableFxaa(); }, "fxaa lifecycle");
    checkLifecycle([] { return knot::post::enableSmaa(); }, [] { return knot::post::disableSmaa(); }, "smaa lifecycle");

    // Render scale validation and safe pre-init state updates.
    const float nan = std::numeric_limits<float>::quiet_NaN();
    require(renderer.getRenderScale() == 1.0f, "default render scale should be 1.0f");
    require(!renderer.setRenderScale(0.4f) && !renderer.setRenderScale(2.5f) && !renderer.setRenderScale(nan),
            "invalid render scale values should fail");
    require(static_cast<bool>(renderer.setRenderScale(1.5f)), "valid render scale 1.5f should succeed");
    require(nearEqual(renderer.getRenderScale(), 1.5f), "getRenderScale should reflect updated scale");
    require(static_cast<bool>(renderer.setRenderScale(1.0f)), "restoring render scale to 1.0f should succeed");
    checkLifecycle([] { return knot::post::enableGodRays(); }, [] { return knot::post::disableGodRays(); }, "godrays lifecycle");
    checkLifecycle([] { return knot::post::enableVignette(); }, [] { return knot::post::disableVignette(); }, "vignette lifecycle");
}

void testMaterialCustomUniforms() {
    knot::Material material(nullptr);
    require(material.getUniformCount() == 0, "new material should have no custom uniforms");
    require(!material.hasUniform("uDissolve"), "missing uniform should report false");

    material.setUniform("uDissolve", 0.5f);
    material.setUniform("uTint", glm::vec3(1.0f, 0.5f, 0.25f));
    material.setUniform("uEnabled", true);
    material.setUniform("uMode", 2);
    material.setUniform("uFlags", 4u);
    material.setUniform("uRange", glm::vec2(0.0f, 1.0f));
    material.setUniform("uColor", glm::vec4(1.0f));
    material.setUniform("uGrid", glm::ivec2(4, 4));
    material.setUniform("uNormalMat", glm::mat3(1.0f));
    material.setUniform("uCustomMat", glm::mat4(1.0f));

    require(material.getUniformCount() == 10, "material should store all 10 custom uniforms");
    require(material.hasUniform("uDissolve"), "stored uniform should be reported as present");

    material.setUniform("uDissolve", 0.75f);
    require(material.getUniformCount() == 10, "overwriting a uniform should not increase count");

    material.removeUniform("uDissolve");
    require(!material.hasUniform("uDissolve"), "removed uniform should no longer exist");
    require(material.getUniformCount() == 9, "uniform count should decrement after removal");

    material.setTexture("uNoiseTex", nullptr);
    material.removeTexture("uNoiseTex");
    material.clearTextures();

    material.setUniformCallback([](knot::Shader&) {});
    material.applyCustomUniforms(); // safe no-op with null shader

    material.clearUniforms();
    require(material.getUniformCount() == 0, "clearUniforms should remove all custom uniforms");
}

} // namespace

int main() {
    try {
        testIsValidTriangleList();
        testCalculateMeshTangents();
        testPostProcessRegistryAndOptions();
        testMaterialCustomUniforms();
        std::cout << "[PASS] Mesh helper and post-process registry tests\n";
    } catch (const std::exception& error) {
        std::cerr << "[FAIL] " << error.what() << '\n';
        return 1;
    }
    return 0;
}
