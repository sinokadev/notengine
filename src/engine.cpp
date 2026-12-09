#include <knot/engine.h>
#include <knot/manager.h>
#include <knot/version.h>

#include <glad/gl.h>
#include <GLFW/glfw3.h>

#include "splash.h"

#include <iostream>

namespace knot {

Engine::~Engine() {
    shutdown();
}

bool Engine::init(int width, int height, const std::string& title, const EngineConfig& config, const std::string& sourceRoot) {
    if (initialized) {
        std::cerr << "[Error] Engine is already initialized" << std::endl;
        return false;
    }

    std::string configError;
    if (!validateEngineConfig(config, &configError)) {
        std::cerr << "[Error] Invalid EngineConfig: " << configError << std::endl;
        return false;
    }

    EngineConfigStore::instance = config;
    configActive = true;

    this->width = width;
    this->height = height;
    this->title = title;

    std::cout << "[Info] Not Engine v" << GAME_VERSION_STRING << " by sinoka.dev and Not Engine Community" << std::endl;

    std::cout << "[Info] Init..." << std::endl;

    if (!sourceRoot.empty()) {
        setSourceRoot(sourceRoot);
    } else {
        getSourceRoot();
    }

    if (!window.init(width, height, title)) {
        return false;
    }

    if (!window.active()) {
        shutdown();
        return false;
    }

    if (!Renderer::get().init(window.getProcAddress())) {
        shutdown();
        return false;
    }

    auto fxaaSource = std::make_shared<ShaderSource>(getEngineRoot() + "shaders/postprocess.vert", getEngineRoot() + "shaders/fxaa.frag");
    auto fxaaShader = ShaderManager::get().createShader(fxaaSource, "engine.postprocess.fxaa");
    if (!fxaaShader || !Renderer::get().addPostProcessShader(fxaaShader)) {
        std::cerr << "[Error] Failed to initialize the FXAA post-processing pass." << std::endl;
        shutdown();
        return false;
    }

    window.setResizeCallback([this](int framebufferWidth, int framebufferHeight) {
        this->width = framebufferWidth;
        this->height = framebufferHeight;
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

    Renderer::get().beginFrame(window.getFramebufferWidth(), window.getFramebufferHeight());

    window.enableVsync();
    initialized = true;

    if (!window.active()) {
        return true;
    }

    const int initialFrames = 2;
    for (int i = 0; i < initialFrames; ++i) {
        glClearColor(clearColor.x, clearColor.y, clearColor.z, clearColor.w);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

        Renderer::get().beginFrame(window.getFramebufferWidth(), window.getFramebufferHeight());
        utility::drawLoadingSplash(window.getFramebufferWidth(), window.getFramebufferHeight());

        window.loop();
    }

    return true;
}

int Engine::run() {
    if (!initialized) {
        std::cerr << "[Error] Engine is not initialized" << std::endl;
        return 1;
    }

    if (!scene) {
        std::cerr << "[Error] Engine cannot run without a Scene registered." << std::endl;
        return 1;
    }

    lastFrame = glfwGetTime();
    while (!window.isClose() && !shouldQuit) {
        const double currentFrame = glfwGetTime();
        deltaTime = fixedDeltaTime > 0.0f ? fixedDeltaTime : static_cast<float>(currentFrame - lastFrame);
        lastFrame = currentFrame;

        millisecondRemainder += deltaTime * 1000.0f;
        deltaTimeMs = static_cast<int>(millisecondRemainder);
        millisecondRemainder -= static_cast<float>(deltaTimeMs);

        update();
        processTimer();
        render();
        window.loop();
        setMakingMusic(true);
    }

    shutdown();

    return 0;
}

void Engine::shutdown() {
    if (scene) {
        scene->shutdown();
        scene = nullptr;
    }

    Renderer::get().shutdown();
    ShaderManager::get().shutdown();

    eventCallback = nullptr;
    renderLoopCallback = nullptr;
    afterTimerTasks.clear();
    repeatTimerTasks.clear();

    deltaTime = 0.0f;
    millisecondRemainder = 0.0f;
    deltaTimeMs = 0;
    lastFrame = 0.0;

    window.shutdown();

    initialized = false;

    if (configActive) {
        EngineConfigStore::instance = EngineConfig{};
        configActive = false;
    }
}

bool Engine::init(int width, int height, const std::string& title, const std::string& sourceRoot, const EngineConfig& config) {
    return init(width, height, title, config, sourceRoot);
}

bool Engine::saveScreenshot(const std::string& path, int width, int height) {
    if (!initialized) {
        return false;
    }

    return Renderer::get().saveScreenshot(path, width, height);
}

void Engine::quit() {
    shouldQuit = true;
}

void Engine::update() {
    scene->update(deltaTime);
}

void Engine::render() {
    glClearColor(clearColor.x, clearColor.y, clearColor.z, clearColor.w);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    Renderer::get().beginFrame(window.getFramebufferWidth(), window.getFramebufferHeight());
    Renderer::get().renderScene(*scene, getAspectRatio());
    if (renderLoopCallback) {
        renderLoopCallback(deltaTime);
    }
}

void Engine::processTimer() {
    // after
    for (int i = 0; i < afterTimerTasks.size();) {
        afterTimerTasks[i].time -= deltaTimeMs;
        if (afterTimerTasks[i].time <= 0) {
            pushUserEvent(afterTimerTasks[i].eventCode, afterTimerTasks[i].eventData);
            afterTimerTasks.erase(afterTimerTasks.begin() + i);
        } else {
            i++;
        }
    }

    // repeat
    for (int i = 0; i < repeatTimerTasks.size(); i++) {
        repeatTimerTasks[i].time -= deltaTimeMs;
        if (repeatTimerTasks[i].time <= 0) {
            pushUserEvent(repeatTimerTasks[i].eventCode, repeatTimerTasks[i].eventData);
            repeatTimerTasks[i].time += repeatTimerTasks[i].interval;
        }
    }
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

bool Engine::setScene(Scene& s) {
    scene = &s;
    return true;
}

int Engine::after(int interval, uint32_t eventCode, std::any eventData) {
    TimerTask afterTimerTask;
    afterTimerTask.time = interval;
    afterTimerTask.interval = 0;
    afterTimerTask.eventCode = eventCode;
    afterTimerTask.eventData = eventData;
    afterTimerTask.id = nextTimerTaskId++;
    afterTimerTasks.push_back(afterTimerTask);

    return afterTimerTask.id;
}

int Engine::repeat(int interval, uint32_t eventCode, std::any eventData) {
    TimerTask repeatTimerTask;
    repeatTimerTask.time = interval;
    repeatTimerTask.interval = interval;
    repeatTimerTask.eventCode = eventCode;
    repeatTimerTask.eventData = eventData;
    repeatTimerTask.id = nextTimerTaskId++;
    repeatTimerTasks.push_back(repeatTimerTask);

    return repeatTimerTask.id;
}

bool Engine::cancelTimer(int id) {
    for (auto it = afterTimerTasks.begin(); it != afterTimerTasks.end(); ++it) {
        if (it->id == id) {
            afterTimerTasks.erase(it);
            return true;
        }
    }

    for (auto it = repeatTimerTasks.begin(); it != repeatTimerTasks.end(); ++it) {
        if (it->id == id) {
            repeatTimerTasks.erase(it);
            return true;
        }
    }

    return false;
}

} // namespace knot
