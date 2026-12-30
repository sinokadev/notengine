#include <algorithm>
#include <chrono>
#include <cmath>
#include <optional>
#include <thread>

#include <knot/audio.h>
#include <knot/engine.h>
#include <knot/manager.h>
#include <knot/post.h>

#include <glad/gl.h>
#include <GLFW/glfw3.h>

#include "splash.h"

namespace knot {

namespace utility {
void shutdownDebugUi();
}

Engine::~Engine() {
    shutdown();
}

VoidResult Engine::init(int width, int height, const std::string& title, const EngineConfig& config, const std::string& sourceRoot) {
    if (initialized) {
        return std::unexpected(make_error(ErrorCode::AlreadyExists, "Engine is already initialized"));
    }

    std::string configError;
    if (!validateEngineConfig(config, &configError)) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Invalid EngineConfig: " + configError));
    }

    EngineConfigStore::instance = config;
    configActive = true;
    shouldQuit = false;

    this->width = width;
    this->height = height;
    this->title = title;

    if (!sourceRoot.empty()) {
        setSourceRoot(sourceRoot);
    } else {
        getSourceRoot();
    }

    auto windowResult = window.init(width, height, title);
    if (!windowResult) {
        shutdown();
        return windowResult;
    }

    auto contextResult = window.active();
    if (!contextResult) {
        shutdown();
        return contextResult;
    }

    auto rendererResult = Renderer::get().init(window.getProcAddress());
    if (!rendererResult) {
        shutdown();
        return rendererResult;
    }

    auto smaaResult = post::enableSmaa();
    if (!smaaResult) {
        shutdown();
        return smaaResult;
    }

    window.setResizeCallback([this](int framebufferWidth, int framebufferHeight) {
        this->width = framebufferWidth;
        this->height = framebufferHeight;
        if (this->eventCallback) {
            knot::Event e;
            e.type = knot::WindowResize;
            e.width = framebufferWidth;
            e.height = framebufferHeight;
            this->eventCallback(e);
        }
    });

    window.setKeyInputCallback([this](ScanCode code, KeyState action) {
        if (this->eventCallback) {
            knot::Event e;
            e.type = knot::KeyInput;
            e.key = code;
            e.action = action;
            this->eventCallback(e);
        }
    });

    window.setMousePositionCallback([this](double xpos, double ypos) {
        if (this->eventCallback) {
            knot::Event e;
            e.type = knot::MouseMoved;
            e.x = xpos;
            e.y = ypos;
            this->eventCallback(e);
        }
    });

    window.setMouseButtonCallback([this](MouseKey button, KeyState action) {
        if (this->eventCallback) {
            knot::Event e;
            e.type = knot::MouseButton;
            e.mouseButton = button;
            e.action = action;
            this->eventCallback(e);
        }
    });

    Renderer::get().beginFrame(window.getFramebufferWidth(), window.getFramebufferHeight(), deltaTime);

    window.enableVsync();
    initialized = true;

    contextResult = window.active();
    if (!contextResult) {
        shutdown();
        return contextResult;
    }

    const int initialFrames = 2;
    for (int i = 0; i < initialFrames; ++i) {
        const glm::vec4& bg = runtime_settings.clear_color;
        glClearColor(bg.x, bg.y, bg.z, bg.w);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

        Renderer::get().beginFrame(window.getFramebufferWidth(), window.getFramebufferHeight(), deltaTime);
        utility::drawLoadingSplash(window.getFramebufferWidth(), window.getFramebufferHeight());

        window.loop();
    }

    return {};
}

VoidResult Engine::run() {
    if (!initialized) {
        return std::unexpected(make_error(ErrorCode::NotInitialized, "Engine is not initialized"));
    }

    if (!scene) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Engine cannot run without a Scene registered"));
    }

    std::optional<FrameRateMode> appliedFrameRateMode;
    auto syncFrameRateMode = [&]() {
        const FrameRateMode mode = runtime_settings.frame_rate_mode;
        if (appliedFrameRateMode.has_value() && *appliedFrameRateMode == mode) {
            return;
        }
        appliedFrameRateMode = mode;
        glfwSwapInterval(mode == FrameRateMode::VSync ? 1 : 0);
    };

    lastFrame = glfwGetTime();
    while (!window.isClose() && !shouldQuit) {
        const auto frameStart = std::chrono::steady_clock::now();
        syncFrameRateMode();

        const double currentFrame = glfwGetTime();
        const float fixedDtOverride =
            (std::isfinite(runtime_settings.fixed_delta_time) && runtime_settings.fixed_delta_time > 0.0f) ? runtime_settings.fixed_delta_time : 0.0f;
        const float rawDt = fixedDtOverride > 0.0f ? fixedDtOverride : static_cast<float>(currentFrame - lastFrame);
        lastFrame = currentFrame;

        stepSimulation(rawDt);
        auto renderResult = render();
        if (!renderResult) {
            shutdown();
            return renderResult;
        }
        if (startupLoopCallback) {
            auto callback = std::move(startupLoopCallback);
            startupLoopCallback = nullptr;
            callback();
        }
        window.loop();

        // Enforce mutually exclusive frame pacing mode (VSync / FpsLimit / Unlimited).
        syncFrameRateMode();
        if (runtime_settings.frame_rate_mode == FrameRateMode::FpsLimit) {
            const int targetFps = std::max(1, runtime_settings.fps_limit);
            const auto targetDuration =
                std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(1.0 / static_cast<double>(targetFps)));
            const auto deadline = frameStart + targetDuration;

            const auto now = std::chrono::steady_clock::now();
            if (deadline > now) {
                const auto sleepMargin = std::chrono::microseconds(1500);
                if (deadline - now > sleepMargin) {
                    std::this_thread::sleep_until(deadline - sleepMargin);
                }
                while (std::chrono::steady_clock::now() < deadline) {
                    std::this_thread::yield();
                }
            }
        }
    }

    shutdown();

    return {};
}

void Engine::shutdown() {
    if (!initialized && !configActive && !scene) {
        shouldQuit = false;
        return;
    }

    if (scene) {
        scene->shutdown();
        scene = nullptr;
    }

    if (initialized) {
        Renderer::get().shutdown();
        ShaderManager::get().shutdown();
        utility::shutdownDebugUi();
        utility::shutdownLoadingSplash();
    }

    Audio::get().shutdown();

    eventCallback = nullptr;
    renderLoopCallback = nullptr;
    startupLoopCallback = nullptr;
    timers.clear();

    unscaledDeltaTime = 0.0f;
    deltaTime = 0.0f;
    fixedAccumulator = 0.0f;
    fixedInterpolationAlpha = 0.0f;
    unscaledMillisecondRemainder = 0.0f;
    unscaledDeltaTimeMs = 0;
    millisecondRemainder = 0.0f;
    deltaTimeMs = 0;
    lastFrame = 0.0;
    shouldQuit = false;

    window.shutdown();

    initialized = false;

    if (configActive) {
        EngineConfigStore::instance = EngineConfig{};
        configActive = false;
    }
}

VoidResult Engine::init(int width, int height, const std::string& title, const std::string& sourceRoot, const EngineConfig& config) {
    return init(width, height, title, config, sourceRoot);
}

VoidResult Engine::saveScreenshot(const std::string& path, int width, int height) {
    if (!initialized) {
        return std::unexpected(make_error(ErrorCode::NotInitialized, "Engine is not initialized"));
    }

    if (path.empty() || width <= 0 || height <= 0) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Invalid screenshot parameters"));
    }

    const int fbWidth = window.getFramebufferWidth();
    const int fbHeight = window.getFramebufferHeight();
    const bool rerenderAtTargetResolution = (width != fbWidth || height != fbHeight);

    TextureDesc desc;
    desc.width = width;
    desc.height = height;
    desc.format = TextureFormat::RGBA8;
    desc.generateMipmaps = false;
    desc.minFilter = TextureFilter::Linear;
    desc.magFilter = TextureFilter::Linear;
    auto target = Texture::createEmpty(desc);
    if (!target) {
        return std::unexpected(make_error(ErrorCode::OpenGLError, "Failed to create screenshot texture"));
    }

    if (rerenderAtTargetResolution) {
        if (!scene) {
            return std::unexpected(make_error(ErrorCode::InvalidArgument, "Cannot render a high-resolution screenshot without an active scene"));
        }
        if (auto res = Renderer::get().renderToTexture(*scene, target); !res) {
            return res;
        }
    } else {
        if (auto res = Renderer::get().readFramebufferToTexture(target); !res) {
            return res;
        }
    }

    return target->saveToFile(path);
}

void Engine::setTimeScale(float scale) {
    if (!std::isfinite(scale) || scale <= 0.0f) {
        runtime_settings.time_scale = 0.0f;
        return;
    }
    runtime_settings.time_scale = scale;
}

void Engine::setFixedTimeStep(float seconds) {
    if (!std::isfinite(seconds) || seconds < 0.0001f) {
        runtime_settings.fixed_time_step = 0.0001f;
        return;
    }
    runtime_settings.fixed_time_step = seconds;
}

void Engine::setMaxFixedStepsPerFrame(int maxSteps) {
    runtime_settings.max_fixed_steps_per_frame = std::max(1, maxSteps);
}

void Engine::stepSimulation(float rawDeltaSeconds) {
    const float safeTimeScale =
        (std::isfinite(runtime_settings.time_scale) && runtime_settings.time_scale > 0.0f) ? runtime_settings.time_scale : 0.0f;
    const float safeFixedStep =
        (std::isfinite(runtime_settings.fixed_time_step) && runtime_settings.fixed_time_step >= 0.0001f) ? runtime_settings.fixed_time_step : 0.0001f;
    const int safeMaxSteps = std::max(1, runtime_settings.max_fixed_steps_per_frame);

    unscaledDeltaTime = (std::isfinite(rawDeltaSeconds) && rawDeltaSeconds > 0.0f) ? rawDeltaSeconds : 0.0f;
    deltaTime = runtime_settings.paused ? 0.0f : (unscaledDeltaTime * safeTimeScale);

    unscaledMillisecondRemainder += unscaledDeltaTime * 1000.0f;
    unscaledDeltaTimeMs = static_cast<int>(unscaledMillisecondRemainder);
    unscaledMillisecondRemainder -= static_cast<float>(unscaledDeltaTimeMs);

    millisecondRemainder += deltaTime * 1000.0f;
    deltaTimeMs = static_cast<int>(millisecondRemainder);
    millisecondRemainder -= static_cast<float>(deltaTimeMs);

    if (scene && deltaTime > 0.0f) {
        const float maxAccum = safeFixedStep * static_cast<float>(safeMaxSteps);
        fixedAccumulator = std::min(fixedAccumulator + deltaTime, maxAccum);

        int steps = 0;
        while (fixedAccumulator + 1e-6f >= safeFixedStep && steps < safeMaxSteps) {
            scene->fixedUpdate(safeFixedStep);
            fixedAccumulator = std::max(0.0f, fixedAccumulator - safeFixedStep);
            ++steps;
        }
    }

    fixedInterpolationAlpha = std::clamp(fixedAccumulator / safeFixedStep, 0.0f, 1.0f);

    if (scene) {
        update();
    }
    processTimer();
}

void Engine::quit() {
    shouldQuit = true;
}

void Engine::update() {
    scene->update(deltaTime);
}

VoidResult Engine::render() {
    const int framebufferWidth = window.getFramebufferWidth();
    const int framebufferHeight = window.getFramebufferHeight();
    if (framebufferWidth <= 0 || framebufferHeight <= 0) {
        return {};
    }

    const glm::vec4& bg = runtime_settings.clear_color;
    glClearColor(bg.x, bg.y, bg.z, bg.w);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    Renderer::get().beginFrame(framebufferWidth, framebufferHeight, deltaTime);
    auto renderResult = Renderer::get().renderScene(*scene, getAspectRatio());
    if (!renderResult) {
        return renderResult;
    }
    if (renderLoopCallback) {
        renderLoopCallback(deltaTime);
    }
    return {};
}

void Engine::processTimer() {
    timers.advance(deltaTimeMs, [this](uint32_t code, std::any data) { pushUserEvent(code, std::move(data)); });
}

float Engine::getAspectRatio() const {
    const int framebufferWidth = window.getFramebufferWidth();
    const int framebufferHeight = window.getFramebufferHeight();
    if (framebufferWidth <= 0 || framebufferHeight <= 0) {
        return -1.0f;
    }

    return static_cast<float>(framebufferWidth) / static_cast<float>(framebufferHeight);
}

Window& Engine::getWindow() {
    return window;
}

void Engine::setScene(Scene& s) {
    scene = &s;
}

int Engine::after(int interval, uint32_t eventCode, std::any eventData) {
    return timers.after(interval, eventCode, std::move(eventData));
}

int Engine::repeat(int interval, uint32_t eventCode, std::any eventData) {
    return timers.repeat(interval, eventCode, std::move(eventData));
}

bool Engine::cancelTimer(int id) {
    return timers.cancel(id);
}

} // namespace knot
