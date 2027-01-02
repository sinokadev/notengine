// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 SinokaDev

#include <cmath>
#include <knot/logger.h>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include <glad/gl.h>
#include <GLFW/glfw3.h>
#include <glm/gtc/matrix_transform.hpp>
#include <imgui.h>

#include <knot/engine.h>
#include <knot/post.h>
#include <knot/renderer.h>
#include <knot/resources.h>
#include <knot/scene.h>
#include <knot/state.h>
#include <knot/utility/mesh_helper.h>

#include "imgui_layer.h"

namespace {

constexpr const char* kToneMapNames[] = {
    "ACES", "AgX", "Neutral", "Reinhard", "HableFilmic", "Lottes", "Uchimura", "Linear", "SoftLegacy",
};

struct EditableObject {
    std::string name;
    std::shared_ptr<knot::Object> object;
    std::shared_ptr<knot::PbrMaterial> material;
};

} // namespace

int main() {
    knot::EngineConfig config;
    config.dir_shadow_res = 2048;

    knot::Engine engine;
    if (!engine.init(1440, 840, "Knot Engine — Dear ImGui Demo", config)) {
        return 1;
    }
    engine.getWindow().disableVsync();
    engine.setClearColor(0.08f, 0.10f, 0.14f, 1.0f);

    knot::gui::ImGuiLayer imgui;
    if (!imgui.init(engine.getWindow().getHandle())) {
        knot::log::ui("ImGui").error("Failed to initialize Dear ImGui");
        return 1;
    }

    knot::Scene scene;
    const std::string hdrPath = knot::getSourceRoot() + "assets/DaySkyHDRI001A_4K_HDR.exr";
    (void)scene.loadHDRMap(hdrPath);

    auto pbrShader = knot::ShaderManager::get().getShader("pbrShader");
    auto cubeMesh = knot::createCube();
    auto sphereMesh = knot::createSphere(32, 24);
    auto planeMesh = knot::createPlane(40.0f, 40.0f);

    std::vector<EditableObject> inspectables;

    auto groundMat = std::make_shared<knot::PbrMaterial>(pbrShader, glm::vec3(0.45f, 0.47f, 0.50f), 0.0f, 0.78f, 1.0f);
    groundMat->doubleSided = true;
    auto ground = std::make_shared<knot::Object>(planeMesh, groundMat);
    ground->rotation = glm::angleAxis(glm::radians(-90.0f), glm::vec3(1.0f, 0.0f, 0.0f));
    (void)scene.getObjectManager().registerObject(ground);
    inspectables.push_back({"Ground", ground, groundMat});

    auto heroMat = std::make_shared<knot::PbrMaterial>(pbrShader, glm::vec3(0.85f, 0.32f, 0.24f), 0.15f, 0.35f, 1.0f);
    auto heroCube = std::make_shared<knot::Object>(cubeMesh, heroMat);
    heroCube->position = glm::vec3(0.0f, 1.25f, 0.0f);
    heroCube->scale = glm::vec3(1.5f);
    (void)scene.getObjectManager().registerObject(heroCube);
    inspectables.push_back({"Hero Cube", heroCube, heroMat});

    auto metalMat = std::make_shared<knot::PbrMaterial>(pbrShader, glm::vec3(0.88f, 0.76f, 0.42f), 0.95f, 0.18f, 1.0f);
    auto orbitSphere = std::make_shared<knot::Object>(sphereMesh, metalMat);
    orbitSphere->position = glm::vec3(3.2f, 1.4f, 0.0f);
    orbitSphere->scale = glm::vec3(1.2f);
    (void)scene.getObjectManager().registerObject(orbitSphere);
    inspectables.push_back({"Orbit Sphere", orbitSphere, metalMat});

    auto blueMat = std::make_shared<knot::PbrMaterial>(pbrShader, glm::vec3(0.24f, 0.58f, 0.92f), 0.2f, 0.25f, 1.0f);
    auto sideSphere = std::make_shared<knot::Object>(sphereMesh, blueMat);
    sideSphere->position = glm::vec3(-3.0f, 1.0f, -1.5f);
    sideSphere->scale = glm::vec3(1.4f);
    (void)scene.getObjectManager().registerObject(sideSphere);
    inspectables.push_back({"Blue Sphere", sideSphere, blueMat});

    // Lights
    auto dirLight = std::make_shared<knot::DirLight>(glm::normalize(glm::vec3(-0.45f, -0.85f, -0.45f)), glm::vec3(0.06f),
                                                     glm::vec3(1.5f, 1.42f, 1.32f), glm::vec3(1.5f));
    dirLight->intensity = 1.5f;
    (void)scene.getLightManager().registerLight(dirLight);

    auto pointLight = std::make_shared<knot::PbrPointLight>(glm::vec3(2.5f, 3.2f, 2.5f), glm::vec3(1.0f, 0.78f, 0.48f), 14.0f);
    pointLight->radius = 18.0f;
    pointLight->castsShadow = true;
    (void)scene.getLightManager().registerLight(pointLight);

    // Default rendering settings
    knot::runtime_settings.shadow = true;
    knot::runtime_settings.csm = true;
    knot::runtime_settings.pcss = true;
    knot::runtime_settings.ssao = true;
    knot::runtime_settings.ssr = true;
    knot::runtime_settings.profiling = true;
    knot::Renderer::get().setProfileAutoLog(false);

    // Camera (cursor starts unlocked so you can interact with ImGui immediately; hold RMB or press ESC to fly).
    auto camera = std::make_shared<knot::MovingCamera>(glm::vec3(0.0f, 4.2f, 9.5f), 55.0f, 0.1f, 250.0f);
    camera->lookAtTarget(glm::vec3(0.0f, 1.2f, 0.0f));
    camera->speed = 0.008f;
    scene.setCamera(camera);

    std::unordered_map<knot::ScanCode, bool> keys;
    bool cursorLocked = false;
    bool rightMouseDragging = false;
    bool firstMouse = true;
    float lastX = 720.0f;
    float lastY = 420.0f;

    float simTime = 0.0f;
    int fixedStepCount = 0;
    int selectedObject = 1;
    bool showImGuiDemo = false;
    bool bloomEnabled = false;
    float sunElevationDeg = 52.0f;
    float sunAzimuthDeg = -135.0f;

    auto applySunDirection = [&]() {
        const float elev = glm::radians(sunElevationDeg);
        const float azim = glm::radians(sunAzimuthDeg);
        const glm::vec3 toSun(std::cos(elev) * std::cos(azim), std::sin(elev), std::cos(elev) * std::sin(azim));
        dirLight->rotation = knot::lookRotation(glm::normalize(-toSun));
    };
    applySunDirection();

    engine.setEventCallback([&](knot::Event& ev) {
        if (ev.type == knot::KeyInput) {
            if (ev.action == knot::KeyState::PRESS) {
                if (ev.key == knot::ScanCode::ESCAPE) {
                    cursorLocked = !cursorLocked;
                    firstMouse = true;
                    glfwSetInputMode(engine.getWindow().getHandle(), GLFW_CURSOR, cursorLocked ? GLFW_CURSOR_DISABLED : GLFW_CURSOR_NORMAL);
                    ev.handled = true;
                } else if (ev.key == knot::ScanCode::SPACE && !imgui.wantsCaptureKeyboard()) {
                    engine.togglePause();
                    ev.handled = true;
                }
                keys[ev.key] = true;
            } else if (ev.action == knot::KeyState::RELEASE) {
                keys[ev.key] = false;
            }
        } else if (ev.type == knot::MouseButton && ev.mouseButton == knot::MouseKey::BUTTON_RIGHT) {
            if (ev.action == knot::KeyState::PRESS && !imgui.wantsCaptureMouse()) {
                rightMouseDragging = true;
                firstMouse = true;
            } else if (ev.action == knot::KeyState::RELEASE) {
                rightMouseDragging = false;
            }
        } else if (ev.type == knot::MouseMoved && (cursorLocked || rightMouseDragging)) {
            if (firstMouse) {
                lastX = static_cast<float>(ev.x);
                lastY = static_cast<float>(ev.y);
                firstMouse = false;
            }
            camera->rotate(static_cast<float>(ev.x) - lastX, lastY - static_cast<float>(ev.y));
            lastX = static_cast<float>(ev.x);
            lastY = static_cast<float>(ev.y);
            ev.handled = true;
        }
    });

    scene.setFixedUpdateCallback([&](knot::Scene&, float fixedDt) {
        ++fixedStepCount;
        simTime += fixedDt;

        heroCube->rotation = glm::angleAxis(simTime * 0.9f, glm::normalize(glm::vec3(0.3f, 1.0f, 0.2f)));
        orbitSphere->position.x = std::cos(simTime * 1.1f) * 3.4f;
        orbitSphere->position.z = std::sin(simTime * 1.1f) * 3.4f;
        orbitSphere->position.y = 1.3f + std::sin(simTime * 2.2f) * 0.35f;
    });

    scene.setUpdateCallback([&](knot::Scene&, float) {
        if (!cursorLocked && !rightMouseDragging && imgui.wantsCaptureKeyboard()) {
            return;
        }

        const float moveDt = engine.getUnscaledDeltaTime();
        const float speedMul = keys[knot::ScanCode::LSHIFT] ? 3.5f : 1.0f;
        glm::vec3 moveDir(0.0f);
        if (keys[knot::ScanCode::W])
            moveDir += camera->getFront();
        if (keys[knot::ScanCode::S])
            moveDir -= camera->getFront();
        if (keys[knot::ScanCode::A])
            moveDir -= camera->getRight();
        if (keys[knot::ScanCode::D])
            moveDir += camera->getRight();
        if (keys[knot::ScanCode::E])
            moveDir += camera->getUp();
        if (keys[knot::ScanCode::Q])
            moveDir -= camera->getUp();

        if (glm::length(moveDir) > 0.0f) {
            camera->move(glm::normalize(moveDir) * speedMul, moveDt);
        }
    });

    // Render Dear ImGui directly inside Engine's render loop callback (after scene rendering, before swap).
    engine.setRenderLoopCallback([&](float) {
        imgui.beginFrame();

        // 1. Engine & Time Controls
        ImGui::SetNextWindowPos(ImVec2(16, 16), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2(330, 0), ImGuiCond_FirstUseEver);
        if (ImGui::Begin("Knot Engine Controls")) {
            const float unscaledDt = engine.getUnscaledDeltaTime();
            const float fps = unscaledDt > 1e-5f ? (1.0f / unscaledDt) : 0.0f;
            ImGui::Text("FPS: %.1f (%.2f ms)", fps, unscaledDt * 1000.0f);
            ImGui::Text("ESC: cursor lock | RMB drag: look | WASD+QE: move");

            {
                auto& rs = knot::runtime_settings;
                int mode = static_cast<int>(rs.frame_rate_mode);
                if (ImGui::RadioButton("Off", &mode, static_cast<int>(knot::FrameRateMode::Unlimited))) {
                    rs.frame_rate_mode = knot::FrameRateMode::Unlimited;
                }
                ImGui::SameLine();
                if (ImGui::RadioButton("VSync", &mode, static_cast<int>(knot::FrameRateMode::VSync))) {
                    rs.frame_rate_mode = knot::FrameRateMode::VSync;
                }
                ImGui::SameLine();
                if (ImGui::RadioButton("FPS Limit", &mode, static_cast<int>(knot::FrameRateMode::FpsLimit))) {
                    rs.frame_rate_mode = knot::FrameRateMode::FpsLimit;
                }
                if (rs.frame_rate_mode == knot::FrameRateMode::FpsLimit) {
                    ImGui::SliderInt("Target FPS", &rs.fps_limit, 15, 240);
                }
            }
            ImGui::Separator();

            if (ImGui::CollapsingHeader("Time & Fixed Timestep", ImGuiTreeNodeFlags_DefaultOpen)) {
                bool paused = engine.isPaused();
                if (ImGui::Button(paused ? "Resume (Space)" : "Pause (Space)")) {
                    engine.togglePause();
                }
                ImGui::SameLine();
                ImGui::Text(engine.isPaused() ? "PAUSED" : "RUNNING");

                float timeScale = engine.getTimeScale();
                if (ImGui::SliderFloat("Time Scale", &timeScale, 0.0f, 3.0f, "%.2fx")) {
                    engine.setTimeScale(timeScale);
                }

                float fixedHz = 1.0f / engine.getFixedTimeStep();
                if (ImGui::SliderFloat("FixedUpdate Hz", &fixedHz, 15.0f, 120.0f, "%.0f Hz")) {
                    engine.setFixedTimeStep(1.0f / fixedHz);
                }
                ImGui::Text("Scaled dt: %.4fs | Fixed steps: %d | Alpha: %.2f", engine.getDeltaTime(), fixedStepCount,
                            engine.getFixedInterpolationAlpha());
            }

            if (ImGui::CollapsingHeader("Rendering & Shadows", ImGuiTreeNodeFlags_DefaultOpen)) {
                auto& rs = knot::runtime_settings;
                ImGui::Checkbox("Shadow", &rs.shadow);
                ImGui::SameLine();
                ImGui::Checkbox("CSM", &rs.csm);
                ImGui::SameLine();
                ImGui::Checkbox("PCSS", &rs.pcss);

                ImGui::SliderFloat("CSM Max Dist", &rs.dir_shadow_max_distance, 20.0f, 300.0f, "%.0f m");
                ImGui::SliderFloat("PCSS Light Size", &rs.pcss_light_size, 0.001f, 0.03f, "%.4f");

                ImGui::Checkbox("SSAO", &rs.ssao);
                ImGui::SameLine();
                ImGui::Checkbox("SSR", &rs.ssr);
                ImGui::SameLine();
                ImGui::Checkbox("SSGI", &rs.ssgi);

                ImGui::Checkbox("Volumetric Fog", &rs.volumetric_fog);
                ImGui::SameLine();
                ImGui::Checkbox("Skymap", &rs.skymap);
                ImGui::SameLine();
                ImGui::Checkbox("Atmo Sky", &rs.atmospheric_scattering);
                ImGui::ColorEdit3("Clear Color", &rs.clear_color.x);

                if (ImGui::Checkbox("Bloom", &bloomEnabled)) {
                    if (bloomEnabled) {
                        (void)knot::post::enableBloom();
                    } else {
                        (void)knot::post::disableBloom();
                    }
                }
                ImGui::SameLine();
                ImGui::Checkbox("Auto Exposure", &rs.auto_exposure);
                if (!rs.auto_exposure) {
                    ImGui::SliderFloat("Exposure", &rs.exposure, 0.1f, 3.0f, "%.2f");
                }

                int tm = static_cast<int>(rs.tonemap_mode);
                if (ImGui::Combo("Tonemap", &tm, kToneMapNames, IM_ARRAYSIZE(kToneMapNames))) {
                    rs.tonemap_mode = static_cast<knot::ToneMapMode>(tm);
                }

                bool sunChanged = false;
                sunChanged |= ImGui::SliderFloat("Sun Elevation", &sunElevationDeg, 5.0f, 85.0f, "%.1f deg");
                sunChanged |= ImGui::SliderFloat("Sun Azimuth", &sunAzimuthDeg, -180.0f, 180.0f, "%.1f deg");
                if (sunChanged) {
                    applySunDirection();
                }
            }

            ImGui::Separator();
            ImGui::Checkbox("Show ImGui Demo Window", &showImGuiDemo);
        }
        ImGui::End();

        // 2. Scene Object Inspector
        ImGui::SetNextWindowPos(ImVec2(16, 470), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2(330, 0), ImGuiCond_FirstUseEver);
        if (ImGui::Begin("Scene Inspector")) {
            for (int i = 0; i < static_cast<int>(inspectables.size()); ++i) {
                if (ImGui::Selectable(inspectables[i].name.c_str(), selectedObject == i)) {
                    selectedObject = i;
                }
            }
            ImGui::Separator();
            auto& item = inspectables[static_cast<std::size_t>(selectedObject)];
            ImGui::DragFloat3("Position", &item.object->position.x, 0.05f);
            ImGui::DragFloat3("Scale", &item.object->scale.x, 0.05f, 0.05f, 50.0f);

            glm::vec3 albedo = item.material->baseAlbedo;
            if (ImGui::ColorEdit3("Albedo", &albedo.x)) {
                item.material->setAlbedoColor(albedo);
            }
            float roughness = item.material->baseRoughness;
            if (ImGui::SliderFloat("Roughness", &roughness, 0.04f, 1.0f)) {
                item.material->setRoughness(roughness);
            }
            float metallic = item.material->baseMetallic;
            if (ImGui::SliderFloat("Metallic", &metallic, 0.0f, 1.0f)) {
                item.material->setMetallic(metallic);
            }
        }
        ImGui::End();

        // 3. Live FrameProfiler Table
        ImGui::SetNextWindowPos(ImVec2(1070, 16), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2(354, 0), ImGuiCond_FirstUseEver);
        if (ImGui::Begin("Frame Profiler")) {
            const auto snap = knot::Renderer::get().getProfileSnapshot();
            if (ImGui::Button("Reset Stats")) {
                knot::Renderer::get().resetProfileStats();
            }
            ImGui::SameLine();
            ImGui::Text("Frames: %u", snap.frames);

            if (ImGui::BeginTable("ProfilerTable", 3, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
                ImGui::TableSetupColumn("Pass");
                ImGui::TableSetupColumn("CPU (ms)");
                ImGui::TableSetupColumn("GPU (ms)");
                ImGui::TableHeadersRow();

                double totalCpu = 0.0;
                double totalGpu = 0.0;
                for (const auto& p : snap.passes) {
                    if (p.samples == 0 && p.gpuMs <= 0.0) {
                        continue;
                    }
                    totalCpu += p.cpuMs;
                    totalGpu += p.gpuMs;
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(p.name);
                    ImGui::TableNextColumn();
                    ImGui::Text("%.2f", p.cpuMs);
                    ImGui::TableNextColumn();
                    ImGui::Text("%.2f", p.gpuMs);
                }

                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted("TOTAL");
                ImGui::TableNextColumn();
                ImGui::Text("%.2f", totalCpu);
                ImGui::TableNextColumn();
                ImGui::Text("%.2f", totalGpu);

                ImGui::EndTable();
            }
        }
        ImGui::End();

        if (showImGuiDemo) {
            ImGui::ShowDemoWindow(&showImGuiDemo);
        }

        imgui.endFrame();
    });

    engine.setScene(scene);
    const int exitCode = engine.run().exitCode();
    imgui.shutdown();
    return exitCode;
}
