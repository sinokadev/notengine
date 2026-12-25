// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 SinokaDev

#include <cmath>
#include <iostream>
#include <memory>
#include <stdexcept>

#include <glad/gl.h>
#include <GLFW/glfw3.h>
#include <knot/renderer.h>
#include <knot/state.h>
#include <knot/utility/mesh_helper.h>
#include <knot/utility/texture.h>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void renderSolidQuad(knot::Scene& scene, float dt) {
    auto& renderer = knot::Renderer::get();
    renderer.beginFrame(64, 64, dt);
    const auto renderResult = renderer.renderScene(scene, 1.0f);
    require(static_cast<bool>(renderResult) && glGetError() == GL_NO_ERROR, "Auto exposure frame failed");
    glFinish();
}

void runTests() {
    knot::runtime_settings.auto_exposure = true;
    knot::runtime_settings.auto_exposure_min = 0.25f;
    knot::runtime_settings.auto_exposure_max = 4.0f;
    knot::runtime_settings.auto_exposure_speed = 4.0f;
    knot::runtime_settings.exposure_compensation = 1.0f;
    knot::runtime_settings.exposure = 1.0f;
    knot::runtime_settings.shadow = false;
    knot::runtime_settings.ssao = false;
    knot::runtime_settings.ssgi = false;
    knot::runtime_settings.ssr = false;
    knot::runtime_settings.skymap = true;

    knot::Scene scene;
    auto camera = std::make_shared<knot::PerspectiveCamera>(glm::vec3(0.0f, 0.0f, 2.0f));
    scene.setCamera(camera);

    // Dark sky scene: target exposure should clamp near auto_exposure_max.
    require(static_cast<bool>(scene.setProbeSolidColor(glm::vec3(0.01f))), "probe color failed");
    auto dimCube = knot::createSolidColorCubeMap(glm::vec3(0.01f));
    require(dimCube != 0, "solid dim cubemap failed");
    glDeleteTextures(1, &dimCube);

    auto material = std::make_shared<knot::AlphaMaterial>(knot::ShaderManager::get().getShader("alphaShader"), glm::vec3(0.02f));
    auto plane = std::make_shared<knot::Object>(knot::createPlane(20.0f, 20.0f), material);
    require(static_cast<bool>(scene.getObjectManager().registerObject(plane)), "register dark plane failed");
    knot::runtime_settings.skymap = false;

    renderSolidQuad(scene, 0.016f);
    renderSolidQuad(scene, 0.016f); // triggers readback of previous completed frame
    const auto darkInfo = knot::Renderer::get().getAutoExposureDebugInfo();
    require(darkInfo.targetExposure >= 3.5f && darkInfo.targetExposure <= 4.01f, "dark scene should drive targetExposure near max");
    require(darkInfo.adaptedExposure >= 0.25f && darkInfo.adaptedExposure <= 4.01f, "adaptedExposure out of bounds on dark scene");

    // Bright scene: target exposure should drop toward min while adaptedExposure lags behind.
    scene.getObjectManager().clear();
    auto brightMat = std::make_shared<knot::AlphaMaterial>(knot::ShaderManager::get().getShader("alphaShader"), glm::vec3(1.0f));
    auto brightPlane = std::make_shared<knot::Object>(knot::createPlane(20.0f, 20.0f), brightMat);
    require(static_cast<bool>(scene.getObjectManager().registerObject(brightPlane)), "register bright plane failed");

    renderSolidQuad(scene, 0.05f);
    renderSolidQuad(scene, 0.05f);
    const auto brightFirst = knot::Renderer::get().getAutoExposureDebugInfo();
    require(brightFirst.targetExposure < darkInfo.targetExposure, "bright scene should lower targetExposure");
    require(brightFirst.adaptedExposure > brightFirst.targetExposure, "adaptedExposure should adapt smoothly rather than snapping");

    for (int i = 0; i < 20; ++i) {
        renderSolidQuad(scene, 0.1f);
    }
    const auto brightConverged = knot::Renderer::get().getAutoExposureDebugInfo();
    require(std::fabs(brightConverged.adaptedExposure - brightConverged.targetExposure) < 0.05f,
            "adaptedExposure should converge toward targetExposure");

    // Compensation scales target exposure within [min, max].
    knot::runtime_settings.exposure_compensation = 2.0f;
    renderSolidQuad(scene, 0.016f);
    renderSolidQuad(scene, 0.016f);
    const auto compInfo = knot::Renderer::get().getAutoExposureDebugInfo();
    require(compInfo.targetExposure > brightConverged.targetExposure && compInfo.targetExposure <= 4.01f,
            "exposure_compensation should scale targetExposure upward");

    // Switching to manual exposure updates debug readout without GL errors.
    knot::runtime_settings.auto_exposure = false;
    knot::runtime_settings.exposure = 1.75f;
    renderSolidQuad(scene, 0.016f);
    require(std::fabs(knot::Renderer::get().getAdaptedExposure() - 1.75f) < 1e-4f, "manual mode should report manual exposure in debug readout");
}

} // namespace

int main() {
    if (!glfwInit()) {
        std::cerr << "[FAIL] GLFW initialization failed\n";
        return 1;
    }
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    auto* window = glfwCreateWindow(64, 64, "Auto exposure test", nullptr, nullptr);
    if (!window) {
        std::cerr << "[FAIL] OpenGL 4.3 context creation failed\n";
        glfwTerminate();
        return 1;
    }
    glfwMakeContextCurrent(window);
    int result = 0;
    auto& renderer = knot::Renderer::get();
    try {
        require(static_cast<bool>(renderer.init(glfwGetProcAddress)), "Renderer initialization failed");
        runTests();
        std::cout << "[PASS] Histogram auto-exposure compute pass tests\n";
    } catch (const std::exception& error) {
        std::cerr << "[FAIL] " << error.what() << '\n';
        result = 1;
    }
    renderer.shutdown();
    glfwDestroyWindow(window);
    glfwTerminate();
    return result;
}
