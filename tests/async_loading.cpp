// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 SinokaDev

#include <atomic>
#include <chrono>
#include <cmath>
#include <iostream>
#include <thread>

#include <knot/engine.h>
#include <knot/loading.h>
#include <knot/scene.h>

namespace {

int failures = 0;

void expect(bool cond, const char* msg) {
    if (!cond) {
        std::cerr << "[FAIL] " << msg << '\n';
        ++failures;
    }
}

void testLoadingTaskProgressAndQueue() {
    knot::LoadingTask task;
    task.setStage("Decoding");
    task.setCurrentAsset("wall.png");
    task.setItemCounts(3, 6);

    const auto snap = task.snapshotProgress();
    expect(snap.stage == "Decoding", "stage should match");
    expect(snap.currentAsset == "wall.png", "currentAsset should match");
    expect(snap.completedItems == 3 && snap.totalItems == 6, "item counts should match");
    expect(std::abs(snap.progress - 0.5f) < 1e-4f, "progress should be 0.5 for 3/6");

    int counter = 0;
    for (int i = 0; i < 4; ++i) {
        task.enqueueMainThread([&]() -> knot::VoidResult {
            ++counter;
            return {};
        });
    }
    expect(task.hasPendingMainThreadWork(), "queue should report pending work");

    // Pump with 0ms budget -> guaranteed to run at least 1 item per call
    auto res = task.pumpMainThread(0.0);
    expect(static_cast<bool>(res), "pump should succeed");
    expect(counter == 1, "0ms budget should execute 1 item");

    // Pump remaining with generous budget
    res = task.pumpMainThread(100.0);
    expect(static_cast<bool>(res), "pump remaining should succeed");
    expect(counter == 4 && !task.hasPendingMainThreadWork(), "all queued items should have executed");
}

void testEngineAsyncSceneTransitionAndMainThreadCommits() {
    knot::Scene sceneA;
    knot::Scene sceneB;
    knot::Engine engine;
    engine.setScene(sceneA);

    const std::thread::id mainThreadId = std::this_thread::get_id();
    std::atomic<int> committedOnMainThread{0};
    bool onCompleteCalled = false;
    bool onCompleteSucceeded = false;

    auto startRes = engine.loadSceneAsync(
        sceneB,
        [&](knot::LoadingTask& task) -> knot::VoidResult {
            task.setStage("Staging");
            for (int i = 0; i < 5; ++i) {
                if (task.isCancelled()) {
                    return std::unexpected(knot::make_error(knot::ErrorCode::ResourceLoadFailed, "Cancelled"));
                }
                task.setItemCounts(i, 5);
                task.enqueueMainThread([&]() -> knot::VoidResult {
                    if (std::this_thread::get_id() == mainThreadId) {
                        ++committedOnMainThread;
                    }
                    return {};
                });
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
            task.setItemCounts(5, 5);
            return {};
        },
        [&](knot::VoidResult res) {
            onCompleteCalled = true;
            onCompleteSucceeded = static_cast<bool>(res);
        });

    expect(static_cast<bool>(startRes), "loadSceneAsync should start cleanly");
    expect(engine.isLoading(), "engine should report isLoading() == true");

    // Reject concurrent async load
    auto duplicateRes = engine.loadSceneAsync(sceneA, [](knot::LoadingTask&) -> knot::VoidResult { return {}; });
    expect(!duplicateRes && duplicateRes.error().code == knot::ErrorCode::AlreadyExists, "concurrent loadSceneAsync should be rejected");

    // Pump until finished
    for (int iter = 0; iter < 500 && engine.pumpAsyncLoading(5.0); ++iter) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    expect(!engine.isLoading(), "engine should finish loading");
    expect(onCompleteCalled && onCompleteSucceeded, "onComplete should be called with success");
    expect(committedOnMainThread.load() == 5, "all 5 commits should have run on the main thread");
}

void testAsyncErrorPropagation() {
    knot::Scene target;
    knot::Engine engine;

    bool gotError = false;
    auto startRes = engine.loadSceneAsync(
        target,
        [](knot::LoadingTask& task) -> knot::VoidResult {
            task.setStage("Failing");
            return std::unexpected(knot::make_error(knot::ErrorCode::ResourceLoadFailed, "Simulated load error"));
        },
        [&](knot::VoidResult res) { gotError = !res && res.error().code == knot::ErrorCode::ResourceLoadFailed; });

    expect(static_cast<bool>(startRes), "error test loadSceneAsync should start");
    for (int iter = 0; iter < 500 && engine.pumpAsyncLoading(5.0); ++iter) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    expect(!engine.isLoading(), "loading should end after worker error");
    expect(gotError, "worker error should propagate to onComplete");
}

} // namespace

int main() {
    testLoadingTaskProgressAndQueue();
    testEngineAsyncSceneTransitionAndMainThreadCommits();
    testAsyncErrorPropagation();

    if (failures > 0) {
        std::cerr << "[FAIL] async_loading_test: " << failures << " assertion(s) failed\n";
        return 1;
    }
    std::cout << "[PASS] async_loading_test\n";
    return 0;
}
