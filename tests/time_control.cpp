// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 SinokaDev

#include <cmath>
#include <iostream>
#include <limits>

#include <knot/engine.h>
#include <knot/scene.h>

namespace {

int failures = 0;

void expect(bool cond, const char* msg) {
    if (!cond) {
        std::cerr << "[FAIL] " << msg << '\n';
        ++failures;
    }
}

bool near(float a, float b, float eps = 1e-4f) {
    return std::abs(a - b) <= eps;
}

void testFixedTimestepAccumulation() {
    knot::runtime_settings = knot::RuntimeSettings{};
    knot::Engine engine;
    knot::Scene scene;
    engine.setScene(scene);

    engine.setFixedTimeStep(0.02f); // 50 Hz
    engine.setMaxFixedStepsPerFrame(8);

    int fixedCalls = 0;
    float lastFixedDt = 0.0f;
    int updateCalls = 0;
    float lastUpdateDt = 0.0f;

    scene.setFixedUpdateCallback([&](knot::Scene&, float dt) {
        ++fixedCalls;
        lastFixedDt = dt;
    });
    scene.setUpdateCallback([&](knot::Scene&, float dt) {
        ++updateCalls;
        lastUpdateDt = dt;
    });

    // 10ms < 20ms step -> 0 fixed steps, alpha = 0.5
    engine.stepSimulation(0.01f);
    expect(fixedCalls == 0, "10ms should not trigger a 20ms fixedUpdate");
    expect(updateCalls == 1 && near(lastUpdateDt, 0.01f), "update should receive 0.01s");
    expect(near(engine.getFixedInterpolationAlpha(), 0.5f), "alpha should be 0.5 after 10ms/20ms");

    // Another 15ms -> total 25ms -> 1 fixed step (20ms), 5ms remainder (alpha = 0.25)
    engine.stepSimulation(0.015f);
    expect(fixedCalls == 1, "25ms total should trigger 1 fixedUpdate");
    expect(near(lastFixedDt, 0.02f), "fixedUpdate should always receive fixedTimeStep");
    expect(near(engine.getFixedInterpolationAlpha(), 0.25f), "alpha should be 0.25 after 5ms/20ms remainder");

    // Another 55ms -> total 60ms -> 3 more fixed steps (total 4), alpha = 0.0
    engine.stepSimulation(0.055f);
    expect(fixedCalls == 4, "60ms total should trigger 3 more fixedUpdates");
    expect(near(engine.getFixedInterpolationAlpha(), 0.0f), "alpha should be 0.0 with exact remainder");
}

void testSpiralOfDeathClamp() {
    knot::runtime_settings = knot::RuntimeSettings{};
    knot::Engine engine;
    knot::Scene scene;
    engine.setScene(scene);

    engine.setFixedTimeStep(0.01f);
    engine.setMaxFixedStepsPerFrame(4);

    int fixedCalls = 0;
    scene.setFixedUpdateCallback([&](knot::Scene&, float) { ++fixedCalls; });

    // Huge 1-second hitch must be clamped to maxFixedStepsPerFrame (4)
    engine.stepSimulation(1.0f);
    expect(fixedCalls == 4, "large frame hitch should clamp fixedUpdate to maxFixedStepsPerFrame");
}

void testTimeScaleAndPause() {
    knot::runtime_settings = knot::RuntimeSettings{};
    knot::Engine engine;
    knot::Scene scene;
    engine.setScene(scene);

    engine.setFixedTimeStep(0.01f);
    int fixedCalls = 0;
    float updateDtSum = 0.0f;
    int timerFires = 0;

    scene.setFixedUpdateCallback([&](knot::Scene&, float) { ++fixedCalls; });
    scene.setUpdateCallback([&](knot::Scene&, float dt) { updateDtSum += dt; });
    engine.setEventCallback([&](knot::Event& ev) {
        if (ev.type == knot::EventType::User && ev.userCode == 1) {
            ++timerFires;
        }
    });
    engine.repeat(50, 1);

    // Half speed: 100ms raw -> 50ms scaled -> 5 fixed steps, 1 timer fire
    engine.setTimeScale(0.5f);
    expect(near(engine.getTimeScale(), 0.5f), "timeScale getter should return 0.5");
    engine.stepSimulation(0.1f);
    expect(near(engine.getUnscaledDeltaTime(), 0.1f), "unscaledDeltaTime should stay 0.1s");
    expect(near(engine.getDeltaTime(), 0.05f), "scaled deltaTime should be 0.05s at 0.5x");
    expect(fixedCalls == 5, "half speed 100ms should run 5 fixed steps of 10ms");
    expect(timerFires == 1, "50ms scaled time should fire 50ms timer once");

    // Pause: preserves timeScale=0.5, freezes fixedUpdate, deltaTime, and timers
    engine.pause();
    expect(engine.isPaused(), "engine should report paused");
    expect(near(engine.getTimeScale(), 0.5f), "pause must preserve configured timeScale");
    engine.stepSimulation(0.2f);
    expect(near(engine.getUnscaledDeltaTime(), 0.2f), "unscaledDeltaTime should still advance while paused");
    expect(near(engine.getDeltaTime(), 0.0f), "scaled deltaTime must be 0 while paused");
    expect(fixedCalls == 5, "fixedUpdate must not run while paused");
    expect(timerFires == 1, "timers must not fire while paused");

    // Resume via togglePause -> timeScale is still 0.5
    engine.togglePause();
    expect(!engine.isPaused(), "togglePause should resume");
    engine.stepSimulation(0.1f);
    expect(fixedCalls == 10, "resumed 0.5x 100ms should run 5 more fixed steps");
    expect(timerFires == 2, "resumed 50ms scaled time should fire timer again");
    expect(near(updateDtSum, 0.10f), "total scaled update dt should be 0.10s");

    // Double speed + invalid scale sanitization
    engine.setTimeScale(2.0f);
    engine.stepSimulation(0.025f);
    expect(near(engine.getDeltaTime(), 0.05f), "2x speed 25ms raw should yield 50ms scaled");
    expect(fixedCalls == 15, "2x speed 25ms raw should run 5 fixed steps");

    engine.setTimeScale(-3.0f);
    expect(near(engine.getTimeScale(), 0.0f), "negative timeScale should clamp to 0");
    engine.setTimeScale(std::numeric_limits<float>::quiet_NaN());
    expect(near(engine.getTimeScale(), 0.0f), "NaN timeScale should clamp to 0");
}

void testFrameRateModeDefaults() {
    knot::RuntimeSettings rs;
    expect(rs.frame_rate_mode == knot::FrameRateMode::VSync, "default frame_rate_mode should be VSync");
    expect(rs.fps_limit == 60, "default fps_limit should be 60");
    expect(near(rs.time_scale, 1.0f), "default time_scale should be 1.0");
    expect(!rs.paused, "default paused should be false");
    expect(near(rs.fixed_time_step, 1.0f / 60.0f), "default fixed_time_step should be 1/60s");
    expect(rs.max_fixed_steps_per_frame == 8, "default max_fixed_steps_per_frame should be 8");
    expect(near(rs.particle_stretch, 0.25f), "default particle_stretch should be 0.25");
    expect(rs.profiling_auto_log, "default profiling_auto_log should be true");

    rs.frame_rate_mode = knot::FrameRateMode::FpsLimit;
    rs.fps_limit = 120;
    expect(rs.frame_rate_mode == knot::FrameRateMode::FpsLimit && rs.fps_limit == 120, "FpsLimit mode and fps_limit should be mutable");

    rs.frame_rate_mode = knot::FrameRateMode::Unlimited;
    expect(rs.frame_rate_mode == knot::FrameRateMode::Unlimited, "Unlimited mode should be selectable");
}

} // namespace

int main() {
    testFixedTimestepAccumulation();
    testSpiralOfDeathClamp();
    testTimeScaleAndPause();
    testFrameRateModeDefaults();

    if (failures > 0) {
        std::cerr << "[FAIL] time_control_test: " << failures << " assertion(s) failed\n";
        return 1;
    }
    std::cout << "[PASS] time_control_test\n";
    return 0;
}
