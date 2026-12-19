// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 SinokaDev

#include <glm/gtc/matrix_transform.hpp>

#include <iostream>
#include <iomanip>
#include <vector>
#include <memory>
#include <limits>
#include <cmath>

#include <knot/engine.h>
#include <knot/post.h>
#include <knot/scene.h>
#include <knot/resources.h>
#include <knot/utility.h>

#include <GLFW/glfw3.h>

enum UserEventType : uint32_t { BENCHMARK_NEXT };

struct BenchmarkResult {
    int objectCount;
    double averageFPS;
    double minFPS;
};

int main() {
    knot::Engine engine;

    if (!engine.init(1280, 720, "Knot Engine Benchmark")) {
        return 1;
    }
    knot::post::enableFxaa();

    engine.getWindow().disableVsync();

    engine.setClearColor(0.12f, 0.14f, 0.18f, 1.0f);

    knot::Scene scene;

    scene.loadHDRMap(knot::getSourceRoot() + "assets/DaySkyHDRI001A_4K_HDR.exr");

    auto mesh = knot::loadModelOBJ(knot::getSourceRoot() + "assets/notbox.obj");

    auto shader = knot::ShaderManager::get().getShader("pbrShader");

    auto material = std::make_shared<knot::PbrMaterial>(shader, glm::vec3(1.0f), 0.2f, 0.0f, 1.0f);

    // All instances share one model.
    auto model = std::make_shared<knot::Model>(mesh, material);

    auto dirLightObj = std::make_shared<knot::DirLight>(glm::vec3(-0.2f, -1.0f, -0.3f), glm::vec3(0.1f), glm::vec3(1.0f), glm::vec3(1.0f));

    scene.getLightManager().registerLight(dirLightObj);

    auto pointLightObj = std::make_shared<knot::PbrPointLight>(glm::vec3(1.0f), glm::vec3(1.0f), 2.0f);

    scene.getLightManager().registerLight(pointLightObj);

    auto camera = std::make_shared<knot::PerspectiveCamera>(glm::vec3(0.0f, 20.0f, 0.0f));

    camera->lookAtTarget(glm::vec3(0.0f, 0.0f, 0.0f));

    scene.setCamera(camera);

    // Object counts to benchmark.
    const std::vector<int> objectCounts = {1, 500, 1'000, 5'000, 10'000, 25'000, 50'000, 100'000, 250'000, 500'000, 1'000'000};
    std::vector<BenchmarkResult> results;

    // IDs of objects created for the current test.
    std::vector<unsigned int> objectIds;

    constexpr int WARMUP_TIME = 2000;
    constexpr int TEST_TIME = 5000;

    int benchmarkIndex = 0;

    int elapsedTime = 0;
    int measuredTime = 0;

    uint64_t frameCount = 0;

    bool measuring = false;
    bool finished = false;

    auto removeObjects = [&]() {
        for (unsigned int id : objectIds) {
            scene.getObjectManager().removeObject(id);
        }

        objectIds.clear();
    };

    auto createObjects = [&](int count) {
        objectIds.clear();
        objectIds.reserve(count);

        constexpr float SPACING = 1.0f;

        const int gridSize = static_cast<int>(std::ceil(std::sqrt(count)));

        const float halfGrid = (gridSize - 1) * SPACING * 0.5f;

        for (int i = 0; i < count; ++i) {
            const int x = i % gridSize;
            const int z = i / gridSize;

            auto object = std::make_shared<knot::Object>(model);

            object->position = glm::vec3(x * SPACING - halfGrid, 0.0f, z * SPACING - halfGrid);

            object->scale = glm::vec3(0.5f);

            auto id = scene.getObjectManager().registerObject(object);

            if (id) {
                objectIds.push_back(*id);
            }
        }
    };

    auto printResults = [&]() {
        std::cout << "\n";
        std::cout << "========================================\n";
        std::cout << "        KNOT ENGINE BENCHMARK\n";
        std::cout << "========================================\n";
        std::cout << "VSync: OFF\n";
        std::cout << "\n";

        std::cout << std::left << std::setw(15) << "Objects" << std::setw(18) << "Average FPS" << std::setw(18) << "Minimum FPS"
                  << "\n";

        std::cout << "-------------------------------------------------\n";

        for (const auto& result : results) {
            std::cout << std::left << std::setw(15) << result.objectCount

                      << std::setw(18) << std::fixed << std::setprecision(2) << result.averageFPS

                      << std::setw(18) << result.minFPS

                      << "\n";
        }

        std::cout << "-------------------------------------------------\n";
        std::cout << "Benchmark complete.\n";
    };

    auto startTest = [&]() {
        if (benchmarkIndex >= objectCounts.size()) {
            finished = true;
            printResults();
            engine.quit();
            return;
        }

        removeObjects();

        const int objectCount = objectCounts[benchmarkIndex];

        std::cout << "\nTesting " << objectCount << " objects...\n";

        createObjects(objectCount);

        elapsedTime = 0;
        measuredTime = 0;
        frameCount = 0;

        measuring = false;
    };

    engine.setEventCallback([&](knot::Event& event) {
        if (event.type != knot::EventType::User)
            return;

        if (event.userCode == BENCHMARK_NEXT) {
            benchmarkIndex++;

            if (benchmarkIndex >= objectCounts.size()) {
                removeObjects();

                finished = true;

                printResults();
                engine.quit();
            } else {
                startTest();
            }

            event.handled = true;
        }
    });

    scene.setUpdateCallback([&](knot::Scene& currentScene, float deltaTime) {
        if (finished)
            return;

        elapsedTime += engine.getDeltaTimeMs();

        /*
         * Warmup
         *
         * Ignore loading and cache effects during warmup.
         */
        if (!measuring) {
            if (elapsedTime >= WARMUP_TIME) {
                measuring = true;

                elapsedTime = 0;
                measuredTime = 0;
                frameCount = 0;

                std::cout << "Measuring...\n";
            }

            return;
        }

        frameCount++;
        measuredTime += engine.getDeltaTimeMs();

        if (measuredTime >= TEST_TIME) {
            const double averageFPS = static_cast<double>(frameCount) / (static_cast<double>(measuredTime) / 1000.0);

            // Minimum FPS is currently approximated by average FPS.
            const double minFPS = averageFPS;

            results.push_back({objectCounts[benchmarkIndex], averageFPS, minFPS});

            std::cout << "Result: " << objectCounts[benchmarkIndex] << " objects | Average FPS: " << std::fixed << std::setprecision(2) << averageFPS
                      << "\n";

            engine.pushUserEvent(BENCHMARK_NEXT);
        }

        /*
         * Orbit the camera to vary the rendered view during each test.
         */
        auto& camera = currentScene.getCamera();

        const float t = static_cast<float>(measuredTime);

        // Complete one orbit over TEST_TIME.
        constexpr float TWO_PI = 6.28318530717958647692f;
        const float angularVelocity = TWO_PI / static_cast<float>(TEST_TIME);
        const float angle = t * angularVelocity;

        camera.position.x = std::sin(angle) * 20.0f;
        camera.position.y = 10.0f;
        camera.position.z = std::cos(angle) * 20.0f;

        camera.lookAtTarget(glm::vec3(0.0f, 0.0f, 0.0f));
    });

    engine.setScene(scene);

    startTest();

    auto _runResult = engine.run();
    return _runResult ? 0 : 1;
}