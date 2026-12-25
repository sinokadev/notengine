// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 SinokaDev
//
// Experimental temporary FBX scene demo (Amazon Lumberyard Bistro).

#include <algorithm>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <string>
#include <unordered_map>

#include <glad/gl.h>
#include <GLFW/glfw3.h>
#include <glm/gtc/matrix_transform.hpp>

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
    bool useDaySky = std::filesystem::exists(dayHdr);
    const std::string initialHdr = useDaySky ? dayHdr : duskHdr;
    if (const auto hdrResult = scene.loadHDRMap(initialHdr); !hdrResult) {
        std::cerr << "[Warning] Failed to load HDR map '" << initialHdr << "': " << hdrResult.error().message << '\n';
    }

    const std::string fbxPath = (argc > 1) ? std::string(argv[1]) : (knot::getSourceRoot() + "assets/Bistro_v5_2/BistroExterior.fbx");
    std::cout << "[Info] [Experimental FBX] Loading: " << fbxPath << " ...\n";
    const auto loadStart = std::chrono::steady_clock::now();

    const auto fbxResult = scene.loadFBX(fbxPath);
    if (!fbxResult) {
        std::cerr << "[Error] Failed to load FBX scene: " << fbxResult.error().message << '\n';
        return 1;
    }

    if (argc <= 1) {
        const std::string interiorFbxPath = knot::getSourceRoot() + "assets/Bistro_v5_2/BistroInterior.fbx";
        if (std::filesystem::exists(interiorFbxPath)) {
            const auto interiorStart = std::chrono::steady_clock::now();
            const auto beforeInterior = scene.getObjectManager().getObjects().size();
            std::cout << "[Info] [Experimental FBX] Loading: " << interiorFbxPath << " ...\n";
            if (const auto interiorResult = scene.loadFBX(interiorFbxPath); !interiorResult) {
                std::cerr << "[Warning] Failed to load interior FBX scene: " << interiorResult.error().message << '\n';
            } else {
                const double interiorSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - interiorStart).count();
                const auto added = scene.getObjectManager().getObjects().size() - beforeInterior;
                std::cout << "[Info] [Experimental FBX] Loaded " << added << " interior objects in " << interiorSeconds << "s\n";
            }
        }
    }

    const double loadSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - loadStart).count();
    const auto objectCount = scene.getObjectManager().getObjects().size();
    std::cout << "[Info] [Experimental FBX] Loaded " << objectCount << " objects in " << loadSeconds << "s\n";

    // Configure a crisp warm-afternoon directional sun angled diagonally across the street.
    const glm::vec3 sunDir = glm::normalize(glm::vec3(-0.45f, -0.72f, -0.52f));
    const glm::vec3 sunDiffuse(2.4f, 2.15f, 1.75f);
    auto dirLights = scene.getLightManager().getDirLights();
    if (dirLights.empty()) {
        auto sunLight = std::make_shared<knot::DirLight>(sunDir, glm::vec3(0.05f), sunDiffuse, glm::vec3(1.0f));
        sunLight->intensity = 2.4f;
        (void)scene.getLightManager().registerLight(sunLight);
    } else {
        for (const auto& lightPtr : scene.getLightManager().getLights()) {
            if (auto* dl = dynamic_cast<knot::DirLight*>(lightPtr.get())) {
                dl->rotation = knot::lookRotation(sunDir);
                dl->ambient = glm::vec3(0.05f);
                dl->diffuse = sunDiffuse;
                dl->color = sunDiffuse;
                dl->intensity = 2.4f;
            }
        }
    }

    // BistroInterior.fbx embeds 4 point lights with Maya-scale intensity (400.0) and unbounded radius (~100m),
    // which blows out the cafe interior and leaks light outside. Clamp them to a cozy indoor scale with
    // shadow casting so walls block light cleanly.
    const bool hadImportedPointLights = !scene.getLightManager().getPointLights().empty();
    for (const auto& lightPtr : scene.getLightManager().getLights()) {
        if (auto* pl = dynamic_cast<knot::PbrPointLight*>(lightPtr.get())) {
            pl->intensity = std::min(pl->intensity, 10.0f);
            pl->radius = 9.0f;
            pl->castsShadow = true;
        }
    }

    // BistroExterior.fbx embeds zero point lights; spawn warm point lights at physical lantern and stringlight meshes.
    {
        int shadowCasters = hadImportedPointLights ? 4 : 0;
        for (const auto& obj : scene.getObjectManager().getObjects()) {
            if (!obj || !obj->model) {
                continue;
            }
            std::string lowerName = obj->getName();
            std::transform(lowerName.begin(), lowerName.end(), lowerName.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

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
    }
    const auto pointLightCount = scene.getLightManager().getPointLights().size();
    std::cout << "[Info] [Experimental FBX] Active point lights: " << pointLightCount << '\n';

    knot::runtime_settings.sky_ibl_intensity = useDaySky ? 0.45f : 1.4f;
    knot::runtime_settings.ambient = 1.0f;
    knot::runtime_settings.exposure = 1.15f;
    knot::runtime_settings.reflection_probe = true;
    knot::runtime_settings.reflection_probe_intensity = 1.1f;
    knot::runtime_settings.tonemap_mode = knot::ToneMapMode::ACES;
    knot::runtime_settings.csm = true;
    knot::runtime_settings.ssao = true;
    knot::runtime_settings.ssr = true;
    knot::Renderer::get().setRenderScale(2.0f);

    if (const auto probeRes = scene.setReflectionProbe({2.0f, 4.0f, -15.0f}, {-30.0f, -2.0f, -55.0f}, {35.0f, 22.0f, 25.0f}, 512); !probeRes) {
        std::cerr << "[Warning] Failed to configure reflection probe: " << probeRes.error().message << '\n';
    }

    // Starting street viewpoint looking down the Bistro cafe facade.
    auto camera = std::make_shared<knot::MovingCamera>(glm::vec3(14.61f, 4.29f, -41.81f), 55.0f, 0.1f, 500.0f);
    camera->lookAtTarget(glm::vec3(4.0f, 3.2f, -10.0f));
    camera->speed = 0.01f;
    scene.setCamera(camera);

    std::unordered_map<knot::ScanCode, bool> keys;
    float lastX = 640.0f;
    float lastY = 360.0f;
    bool firstMouse = true;
    bool paused = false;
    bool godRaysEnabled = false;
    int frameCount = 0;
    int fps = 0;

    engine.repeat(1000, PRINT_FPS);

    engine.setEventCallback([&](knot::Event& ev) {
        if (ev.type == knot::KeyInput) {
            if (ev.action == knot::KeyState::PRESS) {
                if (ev.key == knot::ScanCode::ESCAPE) {
                    paused = !paused;
                    firstMouse = true;
                    glfwSetInputMode(engine.getWindow().getHandle(), GLFW_CURSOR, paused ? GLFW_CURSOR_NORMAL : GLFW_CURSOR_DISABLED);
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
                } else if (ev.key == knot::ScanCode::U) {
                    knot::runtime_settings.auto_exposure = !knot::runtime_settings.auto_exposure;
                    std::cout << "[Info] Auto Exposure: " << (knot::runtime_settings.auto_exposure ? "ON\n" : "OFF\n");
                    ev.handled = true;
                } else if (ev.key == knot::ScanCode::T) {
                    cycleToneMapMode();
                    ev.handled = true;
                }
                keys[ev.key] = true;
            } else if (ev.action == knot::KeyState::RELEASE) {
                keys[ev.key] = false;
            }
        }

        if (ev.type == knot::MouseMoved && !paused) {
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
        if (paused)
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
        knot::utility::drawText(12, 12,
                                "[Experimental FBX] Bistro | Objects: " + std::to_string(objectCount) +
                                    " | PointLights: " + std::to_string(pointLightCount) + " | FPS: " + std::to_string(fps));
        knot::utility::drawText(12, 32,
                                "ESC: Cursor | WASD/EQ+Shift | O:SSAO " + std::string(knot::runtime_settings.ssao ? "ON" : "OFF") + " C:CSM " +
                                    (knot::runtime_settings.csm ? "ON" : "OFF") + " H:SSR " + (knot::runtime_settings.ssr ? "ON" : "OFF") +
                                    " B:Bloom " + (bloomEnabled ? "ON" : "OFF") + " G:GodRays " + (godRaysEnabled ? "ON" : "OFF"));
        knot::utility::drawText(12, 52,
                                "P:Probe " + std::string(knot::runtime_settings.reflection_probe ? "ON" : "OFF") + " | R:Recapture | K:Sky " +
                                    (useDaySky ? "Day" : "Dusk") + " | F2:Shot");
        knot::utility::drawText(12, 72, "Sky IBL: " + std::to_string(knot::runtime_settings.sky_ibl_intensity));
        knot::utility::drawSlider(windowHandle, 12, 92, 192, knot::runtime_settings.sky_ibl_intensity, 0.0f, 5.0f);
        knot::utility::drawText(12, 116, "Probe intensity: " + std::to_string(knot::runtime_settings.reflection_probe_intensity));
        knot::utility::drawSlider(windowHandle, 12, 136, 192, knot::runtime_settings.reflection_probe_intensity, 0.0f, 3.0f);
        const auto ae = knot::Renderer::get().getAutoExposureDebugInfo();
        knot::utility::drawText(12, 160,
                                "U:AutoExp " + std::string(knot::runtime_settings.auto_exposure ? "ON" : "OFF") +
                                    " | Adapted:" + std::to_string(ae.adaptedExposure) + " | Target:" + std::to_string(ae.targetExposure) +
                                    " | AvgLum:" + std::to_string(ae.averageLuminance));
        if (knot::runtime_settings.auto_exposure) {
            knot::utility::drawText(12, 180, "Exp Comp: " + std::to_string(knot::runtime_settings.exposure_compensation));
            knot::utility::drawSlider(windowHandle, 12, 200, 192, knot::runtime_settings.exposure_compensation, 0.1f, 3.0f);
        } else {
            knot::utility::drawText(12, 180, "Exposure: " + std::to_string(knot::runtime_settings.exposure));
            knot::utility::drawSlider(windowHandle, 12, 200, 192, knot::runtime_settings.exposure, 0.1f, 3.0f);
        }
        knot::utility::drawText(12, 224, std::string("Tonemap: ") + toneMapModeName(knot::runtime_settings.tonemap_mode));
        if (knot::utility::drawButton(windowHandle, 12, 244, "Cycle tonemap (T)"))
            cycleToneMapMode();
    });

    engine.setStartupLoopCallback([&]() {
        if (const auto captureRes = knot::Renderer::get().captureReflectionProbe(scene); !captureRes) {
            std::cerr << "[Warning] Reflection probe capture failed: " << captureRes.error().message << '\n';
        }
    });

    engine.setScene(scene);
    return engine.run().exitCode();
}
