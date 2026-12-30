// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 SinokaDev

#include <iostream>
#include <string>
#include <unordered_map>
#include <vector>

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

enum class AntiAliasingMode : int { SMAA = 0, FXAA = 1, SSAA = 2, Disabled = 3 };

const char* antiAliasingModeName(AntiAliasingMode mode) {
    switch (mode) {
    case AntiAliasingMode::SMAA:
        return "SMAA";
    case AntiAliasingMode::FXAA:
        return "FXAA";
    case AntiAliasingMode::SSAA:
        return "SSAA (2x)";
    case AntiAliasingMode::Disabled:
        return "Disabled";
    }
    return "Unknown";
}

void applyAntiAliasingMode(AntiAliasingMode mode) {
    (void)knot::post::disableSmaa();
    (void)knot::post::disableFxaa();

    const float scale = (mode == AntiAliasingMode::SSAA) ? 2.0f : 1.0f;
    if (const auto res = knot::Renderer::get().setRenderScale(scale); !res) {
        std::cerr << "[Error] Failed to set render scale: " << res.error().message << '\n';
    }

    if (mode == AntiAliasingMode::SMAA) {
        if (const auto res = knot::post::enableSmaa(); !res) {
            std::cerr << "[Error] Failed to enable SMAA: " << res.error().message << '\n';
        }
    } else if (mode == AntiAliasingMode::FXAA) {
        if (const auto res = knot::post::enableFxaa(); !res) {
            std::cerr << "[Error] Failed to enable FXAA: " << res.error().message << '\n';
        }
    }

    std::cout << "[Info] AA mode: " << antiAliasingModeName(mode) << " (" << knot::Renderer::get().getRenderWidth() << "x"
              << knot::Renderer::get().getRenderHeight() << ")\n";
}

} // namespace

int main() {
    knot::Engine engine;

    if (!engine.init(1280, 720, "glTF Scene Demo — Sponza")) {
        return 1;
    }

    engine.setClearColor(0.05f, 0.05f, 0.08f, 1.0f);
    glfwSetInputMode(engine.getWindow().getHandle(), GLFW_CURSOR, GLFW_CURSOR_DISABLED);

    knot::Scene scene;

    knot::runtime_settings.ambient = 2.0f; // pls dont change this just trust me...
    knot::runtime_settings.reflection_probe = true;
    knot::runtime_settings.reflection_probe_intensity = 4.0f;
    knot::runtime_settings.sky_ibl_intensity = 0.04f;
    knot::runtime_settings.exposure = 2.0f;
    knot::runtime_settings.tonemap_mode = knot::ToneMapMode::Neutral;
    knot::runtime_settings.profiling = true;

    auto camera = std::make_shared<knot::MovingCamera>(glm::vec3(0.0f, 2.0f, 0.0f), 60.0f, 0.05f, 500.0f);
    camera->speed = 0.008f;
    scene.setCamera(camera);

    // Configure the reflection probe around the Sponza central corridor.
    if (!scene.setReflectionProbe({0.0f, 3.5f, 0.0f}, {-15.0f, 0.0f, -8.0f}, {15.0f, 14.0f, 8.0f}, 512)) {
        std::cerr << "[Error] Failed to configure the reflection probe\n";
        return 1;
    }
    if (const auto probeColor = scene.setProbeSolidColor(glm::vec3(0.784f, 0.718f, 0.533f)); !probeColor) {
        std::cerr << "[Warning] Failed to set probe solid color: " << probeColor.error().message << '\n';
    }

    std::cout << "[Info] Loading Sponza scene asynchronously...\n";
    (void)engine.loadSceneAsync(
        scene,
        [&scene](knot::LoadingTask& task) -> knot::VoidResult {
            task.setStage("Loading HDR environment");
            task.setCurrentAsset("DaySkyHDRI001A_4K_HDR.exr");
            task.enqueueMainThread([&scene]() -> knot::VoidResult {
                (void)scene.loadHDRMap(knot::getSourceRoot() + "assets/DaySkyHDRI001A_4K_HDR.exr");
                return {};
            });

            if (auto res = scene.loadGLTFAsync(task, knot::getSourceRoot() + "assets/Sponza/glTF/Sponza.gltf"); !res) {
                return res;
            }

            task.setStage("Configuring lights");
            task.setCurrentAsset("Sponza lights");
            task.enqueueMainThread([&scene]() -> knot::VoidResult {
                auto sunLight =
                    std::make_shared<knot::DirLight>(glm::vec3(-0.4f, -1.0f, -0.3f), glm::vec3(0.05f), glm::vec3(1.0f, 0.97f, 0.9f), glm::vec3(1.0f));
                sunLight->intensity = 2.0f;
                (void)scene.getLightManager().registerLight(sunLight);

                const std::vector<glm::vec3> lightPositions = {
                    {0.0f, 5.0f, 0.0f}, {8.0f, 3.0f, 0.0f}, {-8.0f, 3.0f, 0.0f}, {0.0f, 3.0f, 4.0f}, {0.0f, 3.0f, -4.0f},
                };
                for (const auto& pos : lightPositions) {
                    auto pl = std::make_shared<knot::PbrPointLight>(pos, glm::vec3(1.0f, 0.9f, 0.75f), 20.0f);
                    (void)scene.getLightManager().registerLight(pl);
                }
                return {};
            });

            return {};
        },
        [&scene, &engine](knot::VoidResult res) {
            if (!res) {
                std::cerr << "[Error] Failed to load Sponza.gltf: " << res.error().message << '\n';
                engine.quit();
                return;
            }
            std::cout << "[Info] Loaded " << scene.getObjectManager().getObjects().size() << " objects\n";
            if (auto capRes = knot::Renderer::get().captureReflectionProbe(scene); !capRes) {
                std::cerr << "[Warning] Probe capture failed; rendering with global IBL only: " << capRes.error().message << '\n';
            }
        });
    std::unordered_map<knot::ScanCode, bool> keys;
    float lastX = 640.0f;
    float lastY = 360.0f;
    bool firstMouse = true;
    int frameCount = 0;
    int fps = 0;
    AntiAliasingMode aaMode = AntiAliasingMode::SMAA;

    const auto setAAMode = [&](AntiAliasingMode mode) {
        aaMode = mode;
        applyAntiAliasingMode(aaMode);
    };

    const auto cycleAAMode = [&]() {
        const int next = (static_cast<int>(aaMode) + 1) % 4;
        setAAMode(static_cast<AntiAliasingMode>(next));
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
                }

                if (ev.key == knot::ScanCode::F) {
                    const auto& objs = scene.getObjectManager().getObjects();
                    std::cout << "[Info] Object count: " << objs.size() << "\n";
                    const auto groups = scene.getObjectManager().getGroups();
                    std::cout << "[Info] Groups (" << groups.size() << "):\n";
                    for (const auto& g : groups) {
                        std::cout << "  - " << g << "\n";
                    }
                    ev.handled = true;
                }

                if (ev.key == knot::ScanCode::F2) {
                    const std::string path = knot::getSourceRoot() + "screenshot/ss.png";
                    if (engine.saveScreenshot(path, 3840, 2160)) {
                        std::cout << "[Info] Screenshot saved: " << path << "\n";
                    } else {
                        std::cerr << "[Error] Failed to save screenshot: " << path << "\n";
                    }
                    ev.handled = true;
                }

                if (ev.key == knot::ScanCode::G) {
                    knot::runtime_settings.ssgi = !knot::runtime_settings.ssgi;
                    std::cout << "SSGI: " << knot::runtime_settings.ssgi << '\n';
                    ev.handled = true;
                }

                if (ev.key == knot::ScanCode::V) {
                    knot::runtime_settings.ssgi_debug_view = !knot::runtime_settings.ssgi_debug_view;
                    if (knot::runtime_settings.ssgi_debug_view)
                        knot::runtime_settings.ssgi = true;
                    std::cout << "SSGI-only view: " << (knot::runtime_settings.ssgi_debug_view ? "ON (V to return)" : "OFF") << '\n';
                    ev.handled = true;
                }

                if (ev.key == knot::ScanCode::H) {
                    knot::runtime_settings.ssr = !knot::runtime_settings.ssr;
                    std::cout << "SSR: " << (knot::runtime_settings.ssr ? "ON" : "OFF") << " (H)\n";
                    ev.handled = true;
                }

                if (ev.key == knot::ScanCode::P) {
                    knot::runtime_settings.reflection_probe = !knot::runtime_settings.reflection_probe;
                    std::cout << "[Info] Local reflection probe " << (knot::runtime_settings.reflection_probe ? "ON\n" : "OFF\n");
                    ev.handled = true;
                }

                if (ev.key == knot::ScanCode::R) {
                    auto captureResult = knot::Renderer::get().captureReflectionProbe(scene);
                    if (captureResult) {
                        std::cout << "[Info] Reflection probe recaptured\n";
                    } else {
                        std::cerr << "[Error] Reflection probe capture failed: " << captureResult.error().message << '\n';
                    }
                    ev.handled = true;
                }

                if (ev.key == knot::ScanCode::U) {
                    knot::runtime_settings.auto_exposure = !knot::runtime_settings.auto_exposure;
                    std::cout << "[Info] Auto Exposure: " << (knot::runtime_settings.auto_exposure ? "ON\n" : "OFF\n");
                    ev.handled = true;
                }

                if (ev.key == knot::ScanCode::T) {
                    cycleToneMapMode();
                    ev.handled = true;
                }

                if (ev.key == knot::ScanCode::M) {
                    cycleAAMode();
                    ev.handled = true;
                }

                if (ev.key == knot::ScanCode::NUM_1) {
                    setAAMode(AntiAliasingMode::SMAA);
                    ev.handled = true;
                }

                if (ev.key == knot::ScanCode::NUM_2) {
                    setAAMode(AntiAliasingMode::FXAA);
                    ev.handled = true;
                }

                if (ev.key == knot::ScanCode::NUM_3) {
                    setAAMode(AntiAliasingMode::SSAA);
                    ev.handled = true;
                }

                if (ev.key == knot::ScanCode::NUM_4) {
                    setAAMode(AntiAliasingMode::Disabled);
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
        knot::utility::drawText(12, 12, "FPS: " + std::to_string(fps));
        knot::utility::drawText(12, 32, "SSGI only: " + std::string(knot::runtime_settings.ssgi_debug_view ? "ON (V)" : "OFF (V)"));
        knot::utility::drawText(12, 52, "SSR: " + std::string(knot::runtime_settings.ssr ? "ON (H)" : "OFF (H)"));
        knot::utility::drawText(12, 72, "Reflection probe: " + std::string(knot::runtime_settings.reflection_probe ? "ON (P)" : "OFF (P)"));
        knot::utility::drawText(12, 92, "Probe intensity: " + std::to_string(knot::runtime_settings.reflection_probe_intensity));
        knot::utility::drawSlider(windowHandle, 12, 112, 192, knot::runtime_settings.reflection_probe_intensity, 0.0f, 2.0f);
        const auto ae = knot::Renderer::get().getAutoExposureDebugInfo();
        knot::utility::drawText(12, 136,
                                "AutoExp: " + std::string(knot::runtime_settings.auto_exposure ? "ON (U)" : "OFF (U)") +
                                    " | Adapted: " + std::to_string(ae.adaptedExposure) + " | Target: " + std::to_string(ae.targetExposure));
        if (knot::runtime_settings.auto_exposure) {
            knot::utility::drawText(12, 156, "Exp Comp: " + std::to_string(knot::runtime_settings.exposure_compensation));
            knot::utility::drawSlider(windowHandle, 12, 176, 192, knot::runtime_settings.exposure_compensation, 0.1f, 3.0f);
        } else {
            knot::utility::drawText(12, 156, "Exposure: " + std::to_string(knot::runtime_settings.exposure));
            knot::utility::drawSlider(windowHandle, 12, 176, 192, knot::runtime_settings.exposure, 0.1f, 4.0f);
        }
        knot::utility::drawText(12, 200, std::string("Tonemap: ") + toneMapModeName(knot::runtime_settings.tonemap_mode));
        if (knot::utility::drawButton(windowHandle, 12, 220, "Cycle tonemap (T)"))
            cycleToneMapMode();
        knot::utility::drawText(12, 252,
                                std::string("AA: ") + antiAliasingModeName(aaMode) + " [" + std::to_string(knot::Renderer::get().getRenderWidth()) +
                                    "x" + std::to_string(knot::Renderer::get().getRenderHeight()) + "] (M / 1:SMAA 2:FXAA 3:SSAA 4:OFF)");
        if (knot::utility::drawButton(windowHandle, 12, 272, "Cycle AA (M)"))
            cycleAAMode();
    });

    return engine.run().exitCode();
}
