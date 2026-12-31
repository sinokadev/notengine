// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 SinokaDev
//
// Experimental temporary FBX scene demo (Amazon Lumberyard Bistro).

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <string>
#include <unordered_map>

#include <glad/gl.h>
#include <GLFW/glfw3.h>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <nlohmann/json.hpp>

#include <knot/engine.h>
#include <knot/post.h>
#include <knot/renderer.h>
#include <knot/resources.h>
#include <knot/scene.h>
#include <knot/state.h>
#include <knot/utility.h>
#include <knot/utility/debug_ui.h>

enum UserEvent : uint32_t { PRINT_FPS };

namespace {

const char* toneMapModeName(knot::ToneMapMode mode) {
    switch (mode) {
    case knot::ToneMapMode::ACES:
        return "ACES";
    case knot::ToneMapMode::AgX:
        return "AgX";
    case knot::ToneMapMode::Neutral:
        return "Neutral";
    case knot::ToneMapMode::Reinhard:
        return "Reinhard";
    case knot::ToneMapMode::HableFilmic:
        return "HableFilmic";
    case knot::ToneMapMode::Lottes:
        return "Lottes";
    case knot::ToneMapMode::Uchimura:
        return "Uchimura";
    case knot::ToneMapMode::Linear:
        return "Linear";
    case knot::ToneMapMode::SoftLegacy:
        return "SoftLegacy";
    }
    return "Unknown";
}

void cycleToneMapMode() {
    const int next = (static_cast<int>(knot::runtime_settings.tonemap_mode) + 1) % 9;
    knot::runtime_settings.tonemap_mode = static_cast<knot::ToneMapMode>(next);
    std::cout << "[Info] Tonemap mode: " << toneMapModeName(knot::runtime_settings.tonemap_mode) << '\n';
}

} // namespace

int main(int argc, char** argv) {
    knot::EngineConfig config;
    config.camera_near_plane = 0.1f;
    config.camera_far_plane = 500.0f;
    config.dir_shadow_res = 2048;

    knot::Engine engine;
    if (!engine.init(1280, 720, "Experimental FBX Scene Demo — Bistro", config)) {
        return 1;
    }
    // Keep the swap interval from capping measured frame rate to 60 Hz.
    glfwSwapInterval(0);

    knot::post::BloomOptions bloomOptions;
    bloomOptions.threshold = 1.8f;
    bloomOptions.knee = 0.35f;
    bloomOptions.intensity = 0.025f;
    bloomOptions.filterRadius = 0.0025f;
    (void)knot::post::enableBloom(bloomOptions);
    bool bloomEnabled = true;

    engine.setClearColor(0.06f, 0.08f, 0.12f, 1.0f);
    glfwSetInputMode(engine.getWindow().getHandle(), GLFW_CURSOR, GLFW_CURSOR_DISABLED);

    knot::Scene scene;

    const std::string dayHdr = knot::getSourceRoot() + "assets/DaySkyHDRI001A_4K_HDR.exr";
    const std::string duskHdr = knot::getSourceRoot() + "assets/Bistro_v5_2/san_giuseppe_bridge_4k.hdr";
    bool useDaySky = false;
    const std::string initialHdr = useDaySky ? dayHdr : duskHdr;
    const std::string fbxPath = (argc > 1) ? std::string(argv[1]) : (knot::getSourceRoot() + "assets/Bistro_v5_2/BistroExterior.fbx");
    const bool loadInterior = (argc <= 1);
    const std::string interiorFbxPath = knot::getSourceRoot() + "assets/Bistro_v5_2/BistroInterior.fbx";

    float sunElevationDeg = 32.870582580566406f;
    float sunAzimuthDeg = 33.25927734375f;
    const auto computeSunDirection = [](float elevationDeg, float azimuthDeg) {
        const float elevRad = glm::radians(elevationDeg);
        const float azimRad = glm::radians(azimuthDeg);
        // Light travels from sun toward origin, so light direction is -toSun.
        const glm::vec3 toSun(std::cos(elevRad) * std::cos(azimRad), std::sin(elevRad), std::cos(elevRad) * std::sin(azimRad));
        return glm::normalize(-toSun);
    };
    const glm::vec3 sunDir = computeSunDirection(sunElevationDeg, sunAzimuthDeg);
    const glm::vec3 sunBaseTint(1.0f, 2.15f / 2.4f, 1.75f / 2.4f);
    float sunIntensity = 2.7560222148895264f;

    std::size_t objectCount = 0;
    std::size_t pointLightCount = 0;
    const auto loadStart = std::chrono::steady_clock::now();
    std::cout << "[Info] [Experimental FBX] Loading asynchronously: " << fbxPath << " ...\n";

    (void)engine.loadSceneAsync(
        scene,
        [&scene, fbxPath, interiorFbxPath, loadInterior, initialHdr, sunDir, sunBaseTint, &sunIntensity, &objectCount, &pointLightCount,
         loadStart](knot::LoadingTask& task) -> knot::VoidResult {
            task.setStage("Loading HDR sky");
            task.setCurrentAsset(std::filesystem::path(initialHdr).filename().string());
            task.enqueueMainThread([&scene, initialHdr]() -> knot::VoidResult {
                if (const auto hdrResult = scene.loadHDRMap(initialHdr); !hdrResult) {
                    std::cerr << "[Warning] Failed to load HDR map '" << initialHdr << "': " << hdrResult.error().message << '\n';
                }
                return {};
            });

            if (const auto fbxResult = scene.loadFBXAsync(task, fbxPath); !fbxResult) {
                return fbxResult;
            }

            if (loadInterior && std::filesystem::exists(interiorFbxPath)) {
                if (const auto interiorResult = scene.loadFBXAsync(task, interiorFbxPath); !interiorResult) {
                    std::cerr << "[Warning] Failed to load interior FBX scene: " << interiorResult.error().message << '\n';
                }
            }

            task.setStage("Configuring Bistro lights");
            task.setCurrentAsset("Sun & lanterns");
            task.enqueueMainThread([&scene, sunDir, sunBaseTint, &sunIntensity, &objectCount, &pointLightCount, loadStart]() -> knot::VoidResult {
                const double loadSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - loadStart).count();
                objectCount = scene.getObjectManager().getObjects().size();
                std::cout << "[Info] [Experimental FBX] Loaded " << objectCount << " objects in " << loadSeconds << "s\n";

                const glm::vec3 sunDiffuse = sunBaseTint * sunIntensity;
                auto dirLights = scene.getLightManager().getDirLights();
                if (dirLights.empty()) {
                    auto sunLight = std::make_shared<knot::DirLight>(sunDir, glm::vec3(0.05f), sunDiffuse, glm::vec3(1.0f));
                    sunLight->intensity = sunIntensity;
                    (void)scene.getLightManager().registerLight(sunLight);
                } else {
                    for (const auto& lightPtr : scene.getLightManager().getLights()) {
                        if (auto* dl = dynamic_cast<knot::DirLight*>(lightPtr.get())) {
                            dl->rotation = knot::lookRotation(sunDir);
                            dl->ambient = glm::vec3(0.05f);
                            dl->diffuse = sunDiffuse;
                            dl->color = sunDiffuse;
                            dl->intensity = sunIntensity;
                        }
                    }
                }

                const bool hadImportedPointLights = !scene.getLightManager().getPointLights().empty();
                for (const auto& lightPtr : scene.getLightManager().getLights()) {
                    if (auto* pl = dynamic_cast<knot::PbrPointLight*>(lightPtr.get())) {
                        pl->intensity = std::min(pl->intensity, 10.0f);
                        pl->radius = 9.0f;
                        pl->castsShadow = true;
                    }
                }

                int shadowCasters = hadImportedPointLights ? 4 : 0;
                for (const auto& obj : scene.getObjectManager().getObjects()) {
                    if (!obj || !obj->model) {
                        continue;
                    }
                    std::string lowerName = obj->getName();
                    std::transform(lowerName.begin(), lowerName.end(), lowerName.begin(),
                                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

                    const bool isLantern = lowerName.find("lantern") != std::string::npos;
                    const bool isStringLight = lowerName.find("stringlight") != std::string::npos;
                    if (!isLantern && !isStringLight) {
                        continue;
                    }

                    glm::vec3 worldCenter = glm::vec3(obj->getWorldMatrix() * glm::vec4(obj->model->boundsCenter, 1.0f));
                    if (isLantern) {
                        worldCenter.y -= 0.25f;
                        auto pl = std::make_shared<knot::PbrPointLight>(worldCenter, glm::vec3(1.0f, 0.72f, 0.38f), 18.0f);
                        pl->radius = 14.0f;
                        pl->castsShadow = (shadowCasters < 4);
                        if (pl->castsShadow) {
                            ++shadowCasters;
                        }
                        (void)scene.getLightManager().registerLight(pl);
                    } else {
                        worldCenter.y -= 0.3f;
                        auto pl = std::make_shared<knot::PbrPointLight>(worldCenter, glm::vec3(1.0f, 0.80f, 0.50f), 12.0f);
                        pl->radius = 16.0f;
                        pl->castsShadow = false;
                        (void)scene.getLightManager().registerLight(pl);
                    }
                }
                pointLightCount = scene.getLightManager().getPointLights().size();
                std::cout << "[Info] [Experimental FBX] Active point lights: " << pointLightCount << '\n';
                return {};
            });

            return {};
        },
        [&scene, &engine](knot::VoidResult res) {
            if (!res) {
                std::cerr << "[Error] Failed to load FBX scene: " << res.error().message << '\n';
                engine.quit();
                return;
            }
            if (const auto captureRes = knot::Renderer::get().captureReflectionProbe(scene); !captureRes) {
                std::cerr << "[Warning] Reflection probe capture failed: " << captureRes.error().message << '\n';
            }
        });

    knot::runtime_settings.sky_ibl_intensity = useDaySky ? 0.45f : 1.4f;
    knot::runtime_settings.ambient = 1.0f;
    knot::runtime_settings.auto_exposure = true;
    knot::runtime_settings.exposure = 1.15f;
    knot::runtime_settings.exposure_compensation = 1.0f;
    knot::runtime_settings.reflection_probe = true;
    knot::runtime_settings.reflection_probe_intensity = 1.1f;
    knot::runtime_settings.tonemap_mode = knot::ToneMapMode::ACES;
    knot::runtime_settings.shadow = true;
    knot::runtime_settings.csm = true;
    knot::runtime_settings.pcss = true;
    knot::runtime_settings.ssao = true;
    knot::runtime_settings.ssgi = true;
    knot::runtime_settings.ssr = true;
    knot::runtime_settings.volumetric_fog = true;
    knot::runtime_settings.volumetric_fog_density = 0.001095580984838307f;
    knot::runtime_settings.volumetric_fog_anisotropy = 0.5f;
    knot::runtime_settings.volumetric_fog_max_distance = 80.0f;
    knot::runtime_settings.volumetric_fog_steps = 32;
    knot::runtime_settings.profiling = true;
    // 2x SSAA: render each dimension at twice the framebuffer resolution.
    if (const auto scaleResult = knot::Renderer::get().setRenderScale(2.0f); !scaleResult) {
        std::cerr << "[Warning] Failed to apply 2x SSAA render scale: " << scaleResult.error().message << '\n';
    }

    if (const auto probeRes = scene.setReflectionProbe({2.0f, 4.0f, -15.0f}, {-30.0f, -2.0f, -55.0f}, {35.0f, 22.0f, 25.0f}, 512); !probeRes) {
        std::cerr << "[Warning] Failed to configure reflection probe: " << probeRes.error().message << '\n';
    }

    // Starting street viewpoint looking down the Bistro cafe facade.
    auto camera = std::make_shared<knot::MovingCamera>(glm::vec3(-20.163379669189453f, 7.33669900894165f, 0.8846718072891235f), 55.0f, 0.1f, 500.0f);
    camera->rotation = glm::normalize(glm::quat(-0.9888084530830383f, 0.06765492260456085f, 0.13265909254550934f, 0.00907385628670454f));
    camera->speed = 0.01f;
    scene.setCamera(camera);

    std::unordered_map<knot::ScanCode, bool> keys;
    float lastX = 640.0f;
    float lastY = 360.0f;
    bool firstMouse = true;
    bool godRaysEnabled = false;
    bool fxaaEnabled = false;
    bool smaaEnabled = true;
    bool vignetteEnabled = false;
    bool dofEnabled = true;
    bool dofAutoFocus = true;
    bool motionBlurEnabled = true;
    bool lensFlareEnabled = false;
    knot::post::DepthOfFieldOptions dofOptions;
    dofOptions.autoFocus = dofAutoFocus;
    dofOptions.focusRange = 12.0f;
    dofOptions.maxBlur = 2.0f;
    (void)knot::post::enableDepthOfField(dofOptions);
    (void)knot::post::enableMotionBlur();
    float renderScale = knot::Renderer::get().getRenderScale();
    bool renderScalePending = false;
    bool settingsPanelVisible = true;
    int frameCount = 0;
    int fps = 0;
    std::chrono::steady_clock::time_point copyToastUntil{};

    auto copyGoldenSnapshot = [&]() {
        auto* windowHandle = engine.getWindow().getHandle();
        int fbW = 1280;
        int fbH = 720;
        glfwGetFramebufferSize(windowHandle, &fbW, &fbH);

        const glm::vec3 camFront = camera->getFront();
        const auto& rs = knot::runtime_settings;
        nlohmann::json snap = {
            {"scene", "bistro"},
            {"fbx_path", fbxPath},
            {"resolution",
             {
                 {"width", fbW},
                 {"height", fbH},
                 {"render_scale", knot::Renderer::get().getRenderScale()},
             }},
            {"camera",
             {
                 {"position", {camera->position.x, camera->position.y, camera->position.z}},
                 {"rotation_wxyz", {camera->rotation.w, camera->rotation.x, camera->rotation.y, camera->rotation.z}},
                 {"front", {camFront.x, camFront.y, camFront.z}},
                 {"fov", camera->fov},
                 {"near", camera->nearPlane},
                 {"far", camera->farPlane},
             }},
            {"sky",
             {
                 {"use_day_sky", useDaySky},
                 {"hdr_path", useDaySky ? dayHdr : duskHdr},
             }},
            {"sun",
             {
                 {"elevation_deg", sunElevationDeg},
                 {"azimuth_deg", sunAzimuthDeg},
                 {"intensity", sunIntensity},
             }},
            {"post",
             {
                 {"bloom", bloomEnabled},
                 {"bloom_threshold", bloomOptions.threshold},
                 {"bloom_knee", bloomOptions.knee},
                 {"bloom_intensity", bloomOptions.intensity},
                 {"bloom_filter_radius", bloomOptions.filterRadius},
                 {"god_rays", godRaysEnabled},
                 {"fxaa", fxaaEnabled},
                 {"smaa", smaaEnabled},
                 {"vignette", vignetteEnabled},
                 {"dof", dofEnabled},
                 {"dof_auto_focus", dofAutoFocus},
                 {"dof_max_blur", dofOptions.maxBlur},
                 {"dof_focus_range", dofOptions.focusRange},
                 {"motion_blur", motionBlurEnabled},
                 {"lens_flare", lensFlareEnabled},
             }},
            {"runtime_settings",
             {
                 {"shadow", rs.shadow},
                 {"csm", rs.csm},
                 {"pcss", rs.pcss},
                 {"pcss_light_size", rs.pcss_light_size},
                 {"pcss_blocker_samples", rs.pcss_blocker_samples},
                 {"pcss_pcf_samples", rs.pcss_pcf_samples},
                 {"shadow_pcf_steps", rs.shadow_pcf_steps},
                 {"ssao", rs.ssao},
                 {"ssgi", rs.ssgi},
                 {"ssr", rs.ssr},
                 {"ssr_full_resolution", rs.ssr_full_resolution},
                 {"refraction", rs.refraction},
                 {"height_fog", rs.height_fog},
                 {"volumetric_fog", rs.volumetric_fog},
                 {"volumetric_fog_density", rs.volumetric_fog_density},
                 {"volumetric_fog_anisotropy", rs.volumetric_fog_anisotropy},
                 {"volumetric_fog_max_distance", rs.volumetric_fog_max_distance},
                 {"volumetric_fog_steps", rs.volumetric_fog_steps},
                 {"atmospheric_scattering", rs.atmospheric_scattering},
                 {"skymap", rs.skymap},
                 {"reflection_probe", rs.reflection_probe},
                 {"reflection_probe_intensity", rs.reflection_probe_intensity},
                 {"sky_ibl_intensity", rs.sky_ibl_intensity},
                 {"ambient", rs.ambient},
                 {"auto_exposure", rs.auto_exposure},
                 {"exposure", rs.exposure},
                 {"exposure_compensation", rs.exposure_compensation},
                 {"tonemap_mode", toneMapModeName(rs.tonemap_mode)},
                 {"color_grading", rs.color_grading},
                 {"color_grading_contrast", rs.color_grading_contrast},
                 {"color_grading_temperature", rs.color_grading_temperature},
                 {"color_grading_saturation", rs.color_grading_saturation},
             }},
        };

        const std::string jsonStr = snap.dump(2);
        glfwSetClipboardString(windowHandle, jsonStr.c_str());
        copyToastUntil = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        std::cout << "\n--- GOLDEN SNAPSHOT BEGIN ---\n" << jsonStr << "\n--- GOLDEN SNAPSHOT END ---\n";
    };

    auto updateSunLight = [&]() {
        const glm::vec3 lightDir = computeSunDirection(sunElevationDeg, sunAzimuthDeg);
        const glm::vec3 scaledDiffuse = sunBaseTint * sunIntensity;
        for (const auto& lightPtr : scene.getLightManager().getLights()) {
            if (auto* dl = dynamic_cast<knot::DirLight*>(lightPtr.get())) {
                dl->rotation = knot::lookRotation(lightDir);
                dl->intensity = sunIntensity;
                dl->diffuse = scaledDiffuse;
                dl->color = scaledDiffuse;
            }
        }
    };

    engine.repeat(1000, PRINT_FPS);

    engine.setEventCallback([&](knot::Event& ev) {
        if (ev.type == knot::KeyInput) {
            if (ev.action == knot::KeyState::PRESS) {
                if (ev.key == knot::ScanCode::ESCAPE) {
                    const bool freeze = engine.getTimeScale() > 0.0f;
                    engine.setTimeScale(freeze ? 0.0f : 1.0f);
                    firstMouse = true;
                    glfwSetInputMode(engine.getWindow().getHandle(), GLFW_CURSOR, freeze ? GLFW_CURSOR_NORMAL : GLFW_CURSOR_DISABLED);
                    ev.handled = true;
                } else if (ev.key == knot::ScanCode::F1) {
                    settingsPanelVisible = !settingsPanelVisible;
                    ev.handled = true;
                } else if (ev.key == knot::ScanCode::O) {
                    knot::runtime_settings.ssao = !knot::runtime_settings.ssao;
                    ev.handled = true;
                } else if (ev.key == knot::ScanCode::C) {
                    knot::runtime_settings.csm = !knot::runtime_settings.csm;
                    ev.handled = true;
                } else if (ev.key == knot::ScanCode::G) {
                    godRaysEnabled = !godRaysEnabled;
                    if (godRaysEnabled) {
                        (void)knot::post::enableGodRays();
                    } else {
                        (void)knot::post::disableGodRays();
                    }
                    ev.handled = true;
                } else if (ev.key == knot::ScanCode::B) {
                    bloomEnabled = !bloomEnabled;
                    if (bloomEnabled) {
                        (void)knot::post::enableBloom(bloomOptions);
                    } else {
                        (void)knot::post::disableBloom();
                    }
                    ev.handled = true;
                } else if (ev.key == knot::ScanCode::H) {
                    knot::runtime_settings.ssr = !knot::runtime_settings.ssr;
                    ev.handled = true;
                } else if (ev.key == knot::ScanCode::K) {
                    useDaySky = !useDaySky;
                    const std::string& nextHdr = useDaySky ? dayHdr : duskHdr;
                    if (std::filesystem::exists(nextHdr)) {
                        if (const auto hdrRes = scene.loadHDRMap(nextHdr); hdrRes) {
                            knot::runtime_settings.sky_ibl_intensity = useDaySky ? 0.45f : 1.4f;
                            (void)knot::Renderer::get().captureReflectionProbe(scene);
                            std::cout << "[Info] Sky switched to " << (useDaySky ? "Sunny Day" : "Dusk") << '\n';
                        } else {
                            std::cerr << "[Warning] Failed to switch HDR map: " << hdrRes.error().message << '\n';
                        }
                    }
                    ev.handled = true;
                } else if (ev.key == knot::ScanCode::P) {
                    knot::runtime_settings.reflection_probe = !knot::runtime_settings.reflection_probe;
                    std::cout << "[Info] Local reflection probe " << (knot::runtime_settings.reflection_probe ? "ON\n" : "OFF\n");
                    ev.handled = true;
                } else if (ev.key == knot::ScanCode::R) {
                    if (const auto captureRes = knot::Renderer::get().captureReflectionProbe(scene); captureRes) {
                        std::cout << "[Info] Reflection probe recaptured\n";
                    } else {
                        std::cerr << "[Warning] Reflection probe capture failed: " << captureRes.error().message << '\n';
                    }
                    ev.handled = true;
                } else if (ev.key == knot::ScanCode::F2) {
                    const std::string path = knot::getSourceRoot() + "screenshot/bistro.png";
                    if (const auto res = engine.saveScreenshot(path, 3840, 2160); res) {
                        std::cout << "[Info] Screenshot saved: " << path << '\n';
                    } else {
                        std::cerr << "[Error] Failed to save screenshot: " << res.error().message << '\n';
                    }
                    ev.handled = true;
                } else if (ev.key == knot::ScanCode::F3) {
                    copyGoldenSnapshot();
                    ev.handled = true;
                } else if (ev.key == knot::ScanCode::U) {
                    knot::runtime_settings.auto_exposure = !knot::runtime_settings.auto_exposure;
                    std::cout << "[Info] Auto Exposure: " << (knot::runtime_settings.auto_exposure ? "ON\n" : "OFF\n");
                    ev.handled = true;
                } else if (ev.key == knot::ScanCode::T) {
                    cycleToneMapMode();
                    ev.handled = true;
                } else if (ev.key == knot::ScanCode::NUM_1) {
                    knot::runtime_settings.atmospheric_scattering = !knot::runtime_settings.atmospheric_scattering;
                    std::cout << "[Info] [Exp] Atmospheric Scattering: " << (knot::runtime_settings.atmospheric_scattering ? "ON\n" : "OFF\n");
                    ev.handled = true;
                } else if (ev.key == knot::ScanCode::NUM_2) {
                    knot::runtime_settings.volumetric_fog = !knot::runtime_settings.volumetric_fog;
                    std::cout << "[Info] [Exp] Volumetric Fog: " << (knot::runtime_settings.volumetric_fog ? "ON\n" : "OFF\n");
                    ev.handled = true;
                } else if (ev.key == knot::ScanCode::NUM_3) {
                    knot::runtime_settings.color_grading = !knot::runtime_settings.color_grading;
                    std::cout << "[Info] [Exp] Color Grading: " << (knot::runtime_settings.color_grading ? "ON\n" : "OFF\n");
                    ev.handled = true;
                }
                keys[ev.key] = true;
            } else if (ev.action == knot::KeyState::RELEASE) {
                keys[ev.key] = false;
            }
        }

        if (ev.type == knot::MouseMoved && engine.getTimeScale() > 0.0f) {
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

        if (ev.type == knot::EventType::User && ev.userCode == PRINT_FPS) {
            fps = frameCount;
            frameCount = 0;
            ev.handled = true;
        }
    });

    scene.setUpdateCallback([&](knot::Scene&, float dt) {
        ++frameCount;
        if (dt <= 0.0f)
            return;

        const float speedMul = keys[knot::ScanCode::LSHIFT] ? 4.0f : 1.0f;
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

        if (glm::length(moveDir) > 0.0f)
            camera->move(glm::normalize(moveDir) * speedMul, dt);
    });

    engine.setRenderLoopCallback([&](float) {
        auto* windowHandle = engine.getWindow().getHandle();
        auto toggleLabel = [](const char* name, bool on) { return std::string(name) + (on ? ": ON " : ": OFF"); };

        knot::utility::drawText(12, 12,
                                "[Experimental FBX] Bistro | Objects: " + std::to_string(objectCount) +
                                    " | PointLights: " + std::to_string(pointLightCount) + " | FPS: " + std::to_string(fps));
        knot::utility::drawText(12, 30,
                                settingsPanelVisible ? "F1: Hide settings | ESC: Cursor | WASD/EQ+Shift | F2: Shot | F3: Copy Golden"
                                                     : "F1: Show settings | ESC: Cursor | WASD/EQ+Shift | F2: Shot | F3: Copy Golden");
        if (std::chrono::steady_clock::now() < copyToastUntil) {
            knot::utility::drawText(12, 48, "[Copied Golden Snapshot JSON to clipboard & stdout]");
        }

        if (renderScalePending && glfwGetMouseButton(windowHandle, GLFW_MOUSE_BUTTON_LEFT) != GLFW_PRESS) {
            if (const auto scaleResult = knot::Renderer::get().setRenderScale(renderScale); !scaleResult) {
                renderScale = knot::Renderer::get().getRenderScale();
                std::cerr << "[Warning] Failed to update render scale: " << scaleResult.error().message << '\n';
            }
            renderScalePending = false;
        }
        if (!settingsPanelVisible) {
            return;
        }

        // --- Left column: Sliders & Tonemap ---
        int y = 54;
        knot::utility::drawText(12, y, "Render Scale: " + std::to_string(renderScale) + "x (2x = 4x pixels)");
        if (knot::utility::drawSlider(windowHandle, 12, y + 18, 192, renderScale, 0.5f, 2.0f)) {
            renderScalePending = true;
        }
        y += 42;

        knot::utility::drawText(12, y, "Sky IBL: " + std::to_string(knot::runtime_settings.sky_ibl_intensity));
        knot::utility::drawSlider(windowHandle, 12, y + 18, 192, knot::runtime_settings.sky_ibl_intensity, 0.0f, 5.0f);
        y += 42;

        knot::utility::drawText(12, y, "Probe intensity: " + std::to_string(knot::runtime_settings.reflection_probe_intensity));
        knot::utility::drawSlider(windowHandle, 12, y + 18, 192, knot::runtime_settings.reflection_probe_intensity, 0.0f, 3.0f);
        y += 42;

        const auto ae = knot::Renderer::get().getAutoExposureDebugInfo();
        knot::utility::drawText(12, y, "AutoExp Adapted: " + std::to_string(ae.adaptedExposure));
        y += 18;
        if (knot::runtime_settings.auto_exposure) {
            knot::utility::drawText(12, y, "Exp Comp: " + std::to_string(knot::runtime_settings.exposure_compensation));
            knot::utility::drawSlider(windowHandle, 12, y + 18, 192, knot::runtime_settings.exposure_compensation, 0.1f, 3.0f);
        } else {
            knot::utility::drawText(12, y, "Exposure: " + std::to_string(knot::runtime_settings.exposure));
            knot::utility::drawSlider(windowHandle, 12, y + 18, 192, knot::runtime_settings.exposure, 0.1f, 3.0f);
        }
        y += 42;

        knot::utility::drawText(12, y, std::string("Tonemap: ") + toneMapModeName(knot::runtime_settings.tonemap_mode));
        if (knot::utility::drawButton(windowHandle, 12, y + 18, "Cycle Tonemap (T)")) {
            cycleToneMapMode();
        }
        y += 46;

        if (knot::runtime_settings.color_grading) {
            knot::utility::drawText(12, y, "CG Contrast: " + std::to_string(knot::runtime_settings.color_grading_contrast));
            knot::utility::drawSlider(windowHandle, 12, y + 18, 192, knot::runtime_settings.color_grading_contrast, 0.5f, 1.6f);
            y += 42;
            knot::utility::drawText(12, y, "CG Temp: " + std::to_string(knot::runtime_settings.color_grading_temperature));
            knot::utility::drawSlider(windowHandle, 12, y + 18, 192, knot::runtime_settings.color_grading_temperature, -0.5f, 0.5f);
            y += 42;
            knot::utility::drawText(12, y, "CG Sat: " + std::to_string(knot::runtime_settings.color_grading_saturation));
            knot::utility::drawSlider(windowHandle, 12, y + 18, 192, knot::runtime_settings.color_grading_saturation, 0.0f, 2.0f);
        }

        // --- Right column 1 (x = 240): Experimental & Lighting/Shadow toggles ---
        const int col1 = 240;
        int by = 54;
        const int rowStep = 22;

        knot::utility::drawText(col1, by, "-- Experimental --");
        by += 20;
        if (knot::utility::drawButton(windowHandle, col1, by, toggleLabel("1:AtmoSky", knot::runtime_settings.atmospheric_scattering)))
            knot::runtime_settings.atmospheric_scattering = !knot::runtime_settings.atmospheric_scattering;
        by += rowStep;
        if (knot::utility::drawButton(windowHandle, col1, by, toggleLabel("2:VolFog", knot::runtime_settings.volumetric_fog)))
            knot::runtime_settings.volumetric_fog = !knot::runtime_settings.volumetric_fog;
        by += rowStep;
        if (knot::utility::drawButton(windowHandle, col1, by, toggleLabel("3:ColorGrade", knot::runtime_settings.color_grading)))
            knot::runtime_settings.color_grading = !knot::runtime_settings.color_grading;
        by += rowStep;
        if (knot::utility::drawButton(windowHandle, col1, by, toggleLabel("DOF", dofEnabled))) {
            dofEnabled = !dofEnabled;
            if (dofEnabled) {
                dofOptions.autoFocus = dofAutoFocus;
                (void)knot::post::enableDepthOfField(dofOptions);
            } else {
                (void)knot::post::disableDepthOfField();
            }
        }
        by += rowStep;
        if (knot::utility::drawButton(windowHandle, col1, by, toggleLabel("DOF Auto", dofAutoFocus))) {
            dofAutoFocus = !dofAutoFocus;
            if (dofEnabled) {
                dofOptions.autoFocus = dofAutoFocus;
                (void)knot::post::enableDepthOfField(dofOptions);
            }
        }
        by += rowStep + 2;
        knot::utility::drawText(col1, by, "DOF Max Blur: " + std::to_string(dofOptions.maxBlur) + " px");
        bool dofOptionsChanged = knot::utility::drawSlider(windowHandle, col1, by + 18, 192, dofOptions.maxBlur, 0.0f, 6.0f);
        by += 42;
        knot::utility::drawText(col1, by, "DOF Focus Range: " + std::to_string(dofOptions.focusRange) + " m");
        dofOptionsChanged |= knot::utility::drawSlider(windowHandle, col1, by + 18, 192, dofOptions.focusRange, 2.0f, 24.0f);
        if (dofOptionsChanged && dofEnabled) {
            dofOptions.autoFocus = dofAutoFocus;
            (void)knot::post::enableDepthOfField(dofOptions);
        }
        by += 42;
        if (knot::utility::drawButton(windowHandle, col1, by, toggleLabel("MotionBlur", motionBlurEnabled))) {
            motionBlurEnabled = !motionBlurEnabled;
            if (motionBlurEnabled) {
                (void)knot::post::enableMotionBlur();
            } else {
                (void)knot::post::disableMotionBlur();
            }
        }
        by += rowStep;
        if (knot::utility::drawButton(windowHandle, col1, by, toggleLabel("LensFlare", lensFlareEnabled))) {
            lensFlareEnabled = !lensFlareEnabled;
            if (lensFlareEnabled) {
                (void)knot::post::enableLensFlare();
            } else {
                (void)knot::post::disableLensFlare();
            }
        }
        by += rowStep + 8;

        knot::utility::drawText(col1, by, "-- Lighting / Env --");
        by += 20;
        if (knot::utility::drawButton(windowHandle, col1, by, toggleLabel("Shadow", knot::runtime_settings.shadow)))
            knot::runtime_settings.shadow = !knot::runtime_settings.shadow;
        by += rowStep;
        if (knot::utility::drawButton(windowHandle, col1, by, toggleLabel("C:CSM", knot::runtime_settings.csm)))
            knot::runtime_settings.csm = !knot::runtime_settings.csm;
        by += rowStep;
        if (knot::utility::drawButton(windowHandle, col1, by, toggleLabel("PCSS", knot::runtime_settings.pcss)))
            knot::runtime_settings.pcss = !knot::runtime_settings.pcss;
        by += rowStep;
        if (knot::utility::drawButton(windowHandle, col1, by, toggleLabel("Skymap", knot::runtime_settings.skymap)))
            knot::runtime_settings.skymap = !knot::runtime_settings.skymap;
        by += rowStep;
        if (knot::utility::drawButton(windowHandle, col1, by, toggleLabel("P:Probe", knot::runtime_settings.reflection_probe)))
            knot::runtime_settings.reflection_probe = !knot::runtime_settings.reflection_probe;
        by += rowStep;
        if (knot::utility::drawButton(windowHandle, col1, by, toggleLabel("U:AutoExp", knot::runtime_settings.auto_exposure)))
            knot::runtime_settings.auto_exposure = !knot::runtime_settings.auto_exposure;
        by += rowStep;
        if (knot::utility::drawButton(windowHandle, col1, by, std::string("K:HDR ") + (useDaySky ? "Day" : "Dusk"))) {
            useDaySky = !useDaySky;
            const std::string& nextHdr = useDaySky ? dayHdr : duskHdr;
            if (std::filesystem::exists(nextHdr)) {
                if (const auto hdrRes = scene.loadHDRMap(nextHdr); hdrRes) {
                    knot::runtime_settings.sky_ibl_intensity = useDaySky ? 0.45f : 1.4f;
                    (void)knot::Renderer::get().captureReflectionProbe(scene);
                }
            }
        }
        by += rowStep;
        if (knot::utility::drawButton(windowHandle, col1, by, "R:Recapture Probe")) {
            (void)knot::Renderer::get().captureReflectionProbe(scene);
        }

        // --- Right column 2 (x = 430): Screen-Space & Post-Processing toggles ---
        const int col2 = 430;
        int cy = 54;

        knot::utility::drawText(col2, cy, "-- Screen Space --");
        cy += 20;
        if (knot::utility::drawButton(windowHandle, col2, cy, toggleLabel("O:SSAO", knot::runtime_settings.ssao)))
            knot::runtime_settings.ssao = !knot::runtime_settings.ssao;
        cy += rowStep;
        if (knot::utility::drawButton(windowHandle, col2, cy, toggleLabel("SSGI", knot::runtime_settings.ssgi)))
            knot::runtime_settings.ssgi = !knot::runtime_settings.ssgi;
        cy += rowStep;
        if (knot::utility::drawButton(windowHandle, col2, cy, toggleLabel("H:SSR", knot::runtime_settings.ssr)))
            knot::runtime_settings.ssr = !knot::runtime_settings.ssr;
        cy += rowStep;
        if (knot::utility::drawButton(windowHandle, col2, cy, toggleLabel("HeightFog", knot::runtime_settings.height_fog)))
            knot::runtime_settings.height_fog = !knot::runtime_settings.height_fog;
        cy += rowStep;
        if (knot::utility::drawButton(windowHandle, col2, cy, toggleLabel("Refraction", knot::runtime_settings.refraction)))
            knot::runtime_settings.refraction = !knot::runtime_settings.refraction;
        cy += rowStep + 8;

        knot::utility::drawText(col2, cy, "-- Post Process --");
        cy += 20;
        if (knot::utility::drawButton(windowHandle, col2, cy, toggleLabel("B:Bloom", bloomEnabled))) {
            bloomEnabled = !bloomEnabled;
            if (bloomEnabled) {
                (void)knot::post::enableBloom(bloomOptions);
            } else {
                (void)knot::post::disableBloom();
            }
        }
        cy += rowStep;
        if (knot::utility::drawButton(windowHandle, col2, cy, toggleLabel("G:GodRays", godRaysEnabled))) {
            godRaysEnabled = !godRaysEnabled;
            if (godRaysEnabled) {
                (void)knot::post::enableGodRays();
            } else {
                (void)knot::post::disableGodRays();
            }
        }
        cy += rowStep;
        if (knot::utility::drawButton(windowHandle, col2, cy, toggleLabel("FXAA", fxaaEnabled))) {
            fxaaEnabled = !fxaaEnabled;
            if (fxaaEnabled) {
                (void)knot::post::enableFxaa();
            } else {
                (void)knot::post::disableFxaa();
            }
        }
        cy += rowStep;
        if (knot::utility::drawButton(windowHandle, col2, cy, toggleLabel("SMAA", smaaEnabled))) {
            smaaEnabled = !smaaEnabled;
            if (smaaEnabled) {
                (void)knot::post::enableSmaa();
            } else {
                (void)knot::post::disableSmaa();
            }
        }
        cy += rowStep;
        if (knot::utility::drawButton(windowHandle, col2, cy, toggleLabel("Vignette", vignetteEnabled))) {
            vignetteEnabled = !vignetteEnabled;
            if (vignetteEnabled) {
                (void)knot::post::enableVignette();
            } else {
                (void)knot::post::disableVignette();
            }
        }

        // --- Column 3 (x = 610): Directional Light & Volumetric Fog sliders ---
        const int col3 = 610;
        int dy = 54;

        knot::utility::drawText(col3, dy, "-- DirLight --");
        dy += 20;
        knot::utility::drawText(col3, dy, "Sun Elev (deg): " + std::to_string(static_cast<int>(sunElevationDeg)));
        if (knot::utility::drawSlider(windowHandle, col3, dy + 18, 192, sunElevationDeg, -5.0f, 80.0f)) {
            updateSunLight();
        }
        dy += 42;

        knot::utility::drawText(col3, dy, "Sun Azim (deg): " + std::to_string(static_cast<int>(sunAzimuthDeg)));
        if (knot::utility::drawSlider(windowHandle, col3, dy + 18, 192, sunAzimuthDeg, -180.0f, 180.0f)) {
            updateSunLight();
        }
        dy += 42;

        knot::utility::drawText(col3, dy, "Sun Intensity: " + std::to_string(sunIntensity));
        if (knot::utility::drawSlider(windowHandle, col3, dy + 18, 192, sunIntensity, 0.0f, 8.0f)) {
            updateSunLight();
        }
        dy += 48;

        knot::utility::drawText(col3, dy, "-- Volumetric Fog --");
        dy += 20;
        knot::utility::drawText(col3, dy, "Haze Density: " + std::to_string(knot::runtime_settings.volumetric_fog_density));
        knot::utility::drawSlider(windowHandle, col3, dy + 18, 192, knot::runtime_settings.volumetric_fog_density, 0.0f, 0.03f);
        dy += 42;

        knot::utility::drawText(col3, dy, "Anisotropy (g): " + std::to_string(knot::runtime_settings.volumetric_fog_anisotropy));
        knot::utility::drawSlider(windowHandle, col3, dy + 18, 192, knot::runtime_settings.volumetric_fog_anisotropy, 0.0f, 0.95f);
        dy += 42;

        knot::utility::drawText(col3, dy, "Max Distance: " + std::to_string(static_cast<int>(knot::runtime_settings.volumetric_fog_max_distance)));
        knot::utility::drawSlider(windowHandle, col3, dy + 18, 192, knot::runtime_settings.volumetric_fog_max_distance, 10.0f, 250.0f);
        dy += 48;

        knot::utility::drawText(col3, dy, "-- Golden Test --");
        dy += 20;
        if (knot::utility::drawButton(windowHandle, col3, dy, "F3: Copy Golden JSON")) {
            copyGoldenSnapshot();
        }
    });

    return engine.run().exitCode();
}
