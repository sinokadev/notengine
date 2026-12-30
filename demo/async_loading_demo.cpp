// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 SinokaDev

#include <chrono>
#include <cmath>
#include <cstdio>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <glad/gl.h>
#include <GLFW/glfw3.h>
#include <glm/gtc/matrix_transform.hpp>

#include <knot/engine.h>
#include <knot/loading.h>
#include <knot/resources.h>
#include <knot/scene.h>
#include <knot/utility/debug_ui.h>
#include <knot/utility/mesh_helper.h>

namespace {

/** @brief Example of a completely custom ILoadingScreen (animated gradient + custom bar). */
class CustomGradientLoadingScreen final : public knot::ILoadingScreen {
public:
    void render(const knot::LoadingProgress& progress, int framebufferWidth, int framebufferHeight) override {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glViewport(0, 0, framebufferWidth, framebufferHeight);

        const float pulse = 0.5f + 0.5f * std::sin(progress.elapsedSeconds * 3.0f);
        glClearColor(0.05f + 0.06f * pulse, 0.04f, 0.12f + 0.08f * progress.progress, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

        char buf[128];
        std::snprintf(buf, sizeof(buf), "[Custom ILoadingScreen] %s  (%3d%%)  [%.1fs]", progress.stage.empty() ? "Loading" : progress.stage.c_str(),
                      static_cast<int>(std::lround(progress.progress * 100.0f)), progress.elapsedSeconds);
        knot::utility::drawText(framebufferWidth / 2 - 220, framebufferHeight / 2 - 12, buf);

        if (!progress.currentAsset.empty()) {
            knot::utility::drawText(framebufferWidth / 2 - 220, framebufferHeight / 2 + 12, "Asset: " + progress.currentAsset);
        }
    }
};

void startSceneLoad(knot::Engine& engine, knot::Scene& targetScene, bool warmPalette, bool useCustomScreen) {
    if (useCustomScreen) {
        engine.setLoadingScreen(std::make_unique<CustomGradientLoadingScreen>());
    } else {
        engine.setLoadingScreen(std::make_unique<knot::DefaultLoadingScreen>());
    }

    (void)engine.loadSceneAsync(
        targetScene,
        [&targetScene, warmPalette](knot::LoadingTask& task) -> knot::VoidResult {
            constexpr int kSteps = 24;
            task.setStage("Clearing previous scene");
            task.enqueueMainThread([&targetScene]() -> knot::VoidResult {
                targetScene.clear();
                return {};
            });

            // Simulate CPU staging (e.g. geometry/texture decode) on worker thread,
            // then enqueue lightweight main-thread GPU/scene commits.
            for (int i = 0; i < kSteps; ++i) {
                if (task.isCancelled()) {
                    return std::unexpected(knot::make_error(knot::ErrorCode::ResourceLoadFailed, "Cancelled"));
                }
                task.setStage(warmPalette ? "Building Warm Scene" : "Building Cool Scene");
                task.setCurrentAsset("pillar_" + std::to_string(i + 1));
                task.setItemCounts(i, kSteps);

                std::this_thread::sleep_for(std::chrono::milliseconds(35));

                const float angle = static_cast<float>(i) / static_cast<float>(kSteps) * 6.2831853f;
                const glm::vec3 pos(std::cos(angle) * 6.5f, 1.0f + (i % 3) * 0.45f, std::sin(angle) * 6.5f);
                const glm::vec3 color = warmPalette ? glm::vec3(0.90f, 0.35f + 0.02f * i, 0.20f) : glm::vec3(0.20f, 0.55f + 0.015f * i, 0.92f);

                task.enqueueMainThread([&targetScene, pos, color]() -> knot::VoidResult {
                    auto shader = knot::ShaderManager::get().getShader("pbrShader");
                    auto mesh = knot::createCube();
                    auto mat = std::make_shared<knot::PbrMaterial>(shader, color, 0.2f, 0.35f, 1.0f);
                    auto obj = std::make_shared<knot::Object>(mesh, mat);
                    obj->position = pos;
                    obj->scale = glm::vec3(0.9f, pos.y * 2.0f, 0.9f);
                    (void)targetScene.getObjectManager().registerObject(obj);
                    return {};
                });
            }

            task.setStage("Finalizing lighting & camera");
            task.setCurrentAsset("lights");
            task.enqueueMainThread([&targetScene, warmPalette]() -> knot::VoidResult {
                auto shader = knot::ShaderManager::get().getShader("pbrShader");
                auto groundMat = std::make_shared<knot::PbrMaterial>(shader, glm::vec3(0.35f, 0.38f, 0.42f), 0.0f, 0.8f, 1.0f);
                groundMat->doubleSided = true;
                auto ground = std::make_shared<knot::Object>(knot::createPlane(30.0f, 30.0f), groundMat);
                ground->rotation = glm::angleAxis(glm::radians(-90.0f), glm::vec3(1.0f, 0.0f, 0.0f));
                (void)targetScene.getObjectManager().registerObject(ground);

                const glm::vec3 sunColor = warmPalette ? glm::vec3(1.8f, 1.45f, 1.15f) : glm::vec3(1.25f, 1.55f, 1.95f);
                auto sun = std::make_shared<knot::DirLight>(glm::normalize(glm::vec3(-0.4f, -0.85f, -0.35f)), glm::vec3(0.08f), sunColor, sunColor);
                sun->intensity = 1.6f;
                (void)targetScene.getLightManager().registerLight(sun);

                auto cam = std::make_shared<knot::PerspectiveCamera>(glm::vec3(0.0f, 6.5f, 13.5f), 55.0f, 0.1f, 200.0f);
                cam->lookAtTarget(glm::vec3(0.0f, 1.2f, 0.0f));
                targetScene.setCamera(cam);
                return {};
            });

            task.setItemCounts(kSteps, kSteps);
            return {};
        },
        [](knot::VoidResult res) {
            if (!res) {
                std::cerr << "[Error] Async scene load failed: " << res.error().message << '\n';
            } else {
                std::cout << "[Info] Async scene transition complete!\n";
            }
        });
}

} // namespace

int main() {
    knot::Engine engine;
    if (!engine.init(1280, 720, "Knot Engine — Async Loading & Custom Loading Screen Demo")) {
        return 1;
    }
    engine.setClearColor(0.06f, 0.08f, 0.12f, 1.0f);

    knot::Scene sceneA;
    knot::Scene sceneB;

    engine.setEventCallback([&](knot::Event& ev) {
        if (ev.type == knot::KeyInput && ev.action == knot::KeyState::PRESS && !engine.isLoading()) {
            if (ev.key == knot::ScanCode::NUM_1) {
                startSceneLoad(engine, sceneA, true, false);
                ev.handled = true;
            } else if (ev.key == knot::ScanCode::NUM_2) {
                startSceneLoad(engine, sceneB, false, true);
                ev.handled = true;
            }
        }
    });

    engine.setRenderLoopCallback([&](float) {
        knot::utility::drawText(16, 16,
                                "Async Loading Demo | Press 1: Warm Scene (DefaultLoadingScreen) | Press 2: Cool Scene (Custom ILoadingScreen)");
    });

    // Start directly into an async load on startup using the built-in DefaultLoadingScreen preset!
    startSceneLoad(engine, sceneA, true, false);
    return engine.run().exitCode();
}
