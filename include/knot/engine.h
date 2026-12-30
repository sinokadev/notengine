#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <thread>

#include <knot/error.h>
#include <knot/loading.h>
#include <knot/renderer.h>
#include <knot/state.h>
#include <knot/window.h>
#include <knot/scene.h>
#include <knot/event.h>
#include <knot/detail/timer_queue.h>

namespace knot {
/**
 * @brief This is the master class for the not engine.
 *
 * It manages the game loop and provides related functionalities,
 * primarily handling application window management, renderer management, scene rendering, event handling, and timer tasks.
 *
 * An Engine must be initialized with init() and have a Scene registered
 * with setScene() before run() is called.
 */
class Engine {
public:
    /**
     * @brief Callback invoked once per frame.
     *
     * The callback is executed after the scene has been rendered.
     *
     * @param deltaTime The elapsed time since the previous frame, in seconds.
     */
    using RenderLoopCallback = std::function<void(float)>;

    /**
     * @brief Callback invoked once after the first rendered frame in run().
     */
    using StartupLoopCallback = std::function<void()>;

    Engine() = default;

    /**
     * @brief Destroys the engine.
     *
     * Automatically calls shutdown() to release engine resources.
     */
    ~Engine();

    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;
    Engine(Engine&&) = delete;
    Engine& operator=(Engine&&) = delete;

    /**
     * @brief Initializes the engine.
     *
     * Validates @p config and initializes the process-wide read-only EngineConfig
     * singleton, then creates the application window and renderer, configures input
     * callbacks, enables VSync, and prepares the engine for the main loop.
     *
     * If sourceRoot is empty, the engine uses the CMake-configured source root,
     * or the process working directory when none was configured.
     *
     * @param width The initial window width in pixels.
     * @param height The initial window height in pixels.
     * @param title The title of the application window.
     * @param config Startup engine configuration validated and stored as read-only for this run.
     * @param sourceRoot The game source root used to locate game-owned files.
     *
     * @return Success or an initialization error.
     */
    VoidResult init(int width, int height, const std::string& title, const EngineConfig& config = {}, const std::string& sourceRoot = "");

    /**
     * @brief Initializes the engine with an explicit game source root and startup configuration.
     *
     * @param width The initial window width in pixels.
     * @param height The initial window height in pixels.
     * @param title The title of the application window.
     * @param sourceRoot The game source root used to locate game-owned files.
     * @param config Startup engine configuration validated and stored as read-only for this run.
     *
     * @return Success or an initialization error.
     */
    VoidResult init(int width, int height, const std::string& title, const std::string& sourceRoot, const EngineConfig& config = {});

    /**
     * @brief Runs the main engine loop.
     *
     * The engine updates the active scene, processes timer tasks,
     * renders the scene, and processes window events once per frame.
     *
     * A Scene must be registered with setScene() before calling this method.
     *
     * @return Success or a runtime precondition error.
     */
    VoidResult run();

    /**
     * @brief Shuts down the engine.
     *
     * Releases scene resources, renderer resources, audio resources, timer tasks,
     * callbacks, and finally the window and OpenGL context.
     *
     * Calling shutdown() on an already shut down engine has no effect.
     *
     * This function executes automatically before run() terminates, so there is no need to run it manually.
     */
    void shutdown();

    /**
     * @brief Saves the just-rendered scene to an image file at the requested resolution.
     *
     * Call from the render loop callback to capture the current frame before
     * the window swaps its buffers. When the requested resolution matches the
     * window framebuffer, the default framebuffer is read back directly via
     * Renderer::readFramebufferToTexture(). Otherwise, the scene is rendered
     * again at the requested size via Renderer::renderToTexture(). Output format
     * is determined by the file extension (via Texture::saveToFile()).
     *
     * @param path Output image path (`.png`, `.jpg`/`.jpeg`, `.bmp`, `.tga`, `.hdr`, `.exr`).
     * @param width Output image width in pixels.
     * @param height Output image height in pixels.
     * @return Success or a capture/save error.
     */
    VoidResult saveScreenshot(const std::string& path, int width, int height);

    /**
     * @brief Sets the callback executed during the render loop.
     *
     * The callback is called after the active scene has been rendered.
     *
     * @param callback The callback to execute once per frame.
     */
    void setRenderLoopCallback(RenderLoopCallback callback) {
        renderLoopCallback = std::move(callback);
    }

    /**
     * @brief Sets a one-shot callback executed after the first frame is rendered.
     *
     * @param callback The callback to execute once after the first render() call in run().
     */
    void setStartupLoopCallback(StartupLoopCallback callback) {
        startupLoopCallback = std::move(callback);
    }

    /**
     * @brief Gets the application window.
     *
     * @return A reference to the engine's Window instance.
     */
    Window& getWindow();

    /**
     * @brief Gets the scaled simulation delta time since the previous frame.
     *
     * Equals @c 0.0f while paused, and @c getUnscaledDeltaTime() * getTimeScale() otherwise.
     *
     * @return The scaled frame delta time in seconds.
     */
    float getDeltaTime() const {
        return deltaTime;
    }

    /**
     * @brief Gets the unscaled real-time delta since the previous frame.
     *
     * Unaffected by setTimeScale() and setPaused().
     *
     * @return The unscaled frame delta time in seconds.
     */
    float getUnscaledDeltaTime() const {
        return unscaledDeltaTime;
    }

    /**
     * @brief Sets the simulation time scale multiplier.
     *
     * Values <= 0 or non-finite clamp to 0.0f (freezes scaled simulation time without changing the pause flag).
     * Affects deltaTime, fixedUpdate() accumulation, timers (after/repeat), and renderer time uniforms.
     *
     * @param scale Non-negative time multiplier (1.0f = real time, 0.5f = half speed, 2.0f = double speed).
     */
    void setTimeScale(float scale);

    /** @brief Returns the configured simulation time scale multiplier. */
    float getTimeScale() const {
        return runtime_settings.time_scale;
    }

    /** @brief Pauses or resumes simulation time without altering the configured time scale. */
    void setPaused(bool value) {
        runtime_settings.paused = value;
    }

    /** @brief Pauses simulation time (deltaTime becomes 0 and fixedUpdate/timers stop advancing). */
    void pause() {
        runtime_settings.paused = true;
    }

    /** @brief Resumes simulation time using the previously configured time scale. */
    void resume() {
        runtime_settings.paused = false;
    }

    /** @brief Toggles the simulation pause state. */
    void togglePause() {
        runtime_settings.paused = !runtime_settings.paused;
    }

    /** @brief Reports whether simulation time is currently paused. */
    bool isPaused() const {
        return runtime_settings.paused;
    }

    /**
     * @brief Sets the fixed simulation timestep used by Scene::fixedUpdate().
     *
     * @param seconds Fixed step interval in seconds (clamped to >= 0.0001f; default 1/60s).
     */
    void setFixedTimeStep(float seconds);

    /** @brief Returns the fixed simulation timestep in seconds. */
    float getFixedTimeStep() const {
        return runtime_settings.fixed_time_step;
    }

    /**
     * @brief Sets the maximum number of fixedUpdate() substeps allowed per frame.
     *
     * Caps catch-up work after frame stalls to prevent a spiral of death.
     *
     * @param maxSteps Maximum substeps per frame (clamped to >= 1; default 8).
     */
    void setMaxFixedStepsPerFrame(int maxSteps);

    /** @brief Returns the maximum number of fixedUpdate() substeps per frame. */
    int getMaxFixedStepsPerFrame() const {
        return runtime_settings.max_fixed_steps_per_frame;
    }

    /**
     * @brief Returns the normalized remainder of the fixed-timestep accumulator in [0, 1].
     *
     * Useful for interpolating rendered transforms between the previous and current fixedUpdate() states.
     */
    float getFixedInterpolationAlpha() const {
        return fixedInterpolationAlpha;
    }

    /**
     * @brief Advances simulation time, fixedUpdate() accumulator, Scene::update(), and timers by @p rawDeltaSeconds.
     *
     * Called automatically once per frame inside run(). Can also be called directly in deterministic tests.
     *
     * @param rawDeltaSeconds Unscaled frame delta in seconds.
     */
    void stepSimulation(float rawDeltaSeconds);

    /**
     * @brief Pins the frame delta used by the main loop.
     *
     * Zero, the default, keeps the wall-clock delta. A positive value replaces
     * it with a constant, which makes a run reproducible: the same fixed delta
     * and the same frame count leave the scene in the same state, so headless
     * captures can be compared pixel by pixel. Timer tasks (after/repeat) also
     * advance by the fixed delta.
     *
     * @param seconds Fixed frame delta in seconds, or 0 to restore real time.
     */
    void setFixedDeltaTime(float seconds) {
        runtime_settings.fixed_delta_time = seconds > 0.0f ? seconds : 0.0f;
    }

    /** @brief Returns the fixed frame delta, or 0 when the loop uses real time. */
    float getFixedDeltaTime() const {
        return runtime_settings.fixed_delta_time;
    }

    /**
     * @brief Gets the scaled elapsed time since the previous frame in milliseconds.
     *
     * Sub-millisecond remainders are carried across frames so high frame
     * rates still advance integer millisecond clocks.
     *
     * @return The scaled frame delta time in milliseconds.
     */
    int getDeltaTimeMs() const {
        return deltaTimeMs;
    }

    /**
     * @brief Gets the unscaled elapsed time since the previous frame in milliseconds.
     *
     * @return The unscaled frame delta time in milliseconds.
     */
    int getUnscaledDeltaTimeMs() const {
        return unscaledDeltaTimeMs;
    }

    /**
     * @brief Gets the current framebuffer aspect ratio.
     *
     * The aspect ratio is calculated from the framebuffer dimensions
     * rather than the logical window size.
     *
     * @return The framebuffer width-to-height ratio.
     *
     * @retval -1.0f If the framebuffer width or height is zero or negative.
     */
    float getAspectRatio() const;

    /**
     * @brief Sets a custom loading screen rendered during loadSceneAsync().
     *
     * Passing nullptr restores the built-in DefaultLoadingScreen preset.
     */
    void setLoadingScreen(std::unique_ptr<ILoadingScreen> screen);

    /**
     * @brief Sets a lightweight callback-based loading screen rendered during loadSceneAsync().
     */
    void setLoadingScreen(LoadingScreenCallback callback);

    /**
     * @brief Starts an asynchronous scene load / scene transition.
     *
     * Runs @p workerTask on a background thread while the main loop renders the
     * active ILoadingScreen (defaulting to DefaultLoadingScreen) and pumps
     * main-thread GPU/scene commits queued via LoadingTask::enqueueMainThread()
     * within a per-frame time budget. On success, replaces the active scene with
     * @p targetScene before invoking @p onComplete on the main thread.
     *
     * May be called either before run() (to show the loading screen on startup)
     * or at runtime for seamless scene transitions.
     *
     * @param targetScene Destination scene that becomes active when loading succeeds.
     * @param workerTask Background task performing CPU loading and queuing main-thread commits.
     * @param onComplete Optional main-thread completion callback receiving the load result.
     * @return Success if the async load started, or InvalidArgument / AlreadyExists on error.
     */
    VoidResult loadSceneAsync(Scene& targetScene, std::function<VoidResult(LoadingTask&)> workerTask,
                              std::function<void(VoidResult)> onComplete = {});

    /** @brief Reports whether an asynchronous scene load is currently active. */
    bool isLoading() const {
        return loadingState != nullptr;
    }

    /**
     * @brief Pumps one iteration of the active async load's main-thread commit queue.
     *
     * Called automatically each frame by run() while loading; also callable directly
     * in deterministic CPU tests.
     *
     * @param budgetMs Maximum time budget in milliseconds for main-thread commits.
     * @return true if loading is still in progress; false if idle or just finished.
     */
    bool pumpAsyncLoading(double budgetMs = 5.0);

    /**
     * @brief Sets the active scene.
     *
     * The scene is updated and rendered during the engine's main loop.
     *
     * @param s The scene to register as the active scene.
     *
     * The scene is stored for the next run(); this operation cannot fail.
     */
    void setScene(Scene& s);

    /**
     * @brief Sets the renderer clear color.
     *
     * The specified color is used to clear the color buffer at the
     * beginning of each frame.
     *
     * @param r Red component in the range [0, 1].
     * @param g Green component in the range [0, 1].
     * @param b Blue component in the range [0, 1].
     * @param a Alpha component in the range [0, 1].
     */
    void setClearColor(float r, float g, float b, float a) {
        runtime_settings.clear_color = {r, g, b, a};
    }

    /**
     * @brief Sets the event callback.
     *
     * The callback receives keyboard, mouse, and user-defined events
     * generated by the engine.
     *
     * @param callback The callback used to handle events.
     */
    void setEventCallback(std::function<void(Event&)> callback) {
        eventCallback = std::move(callback);
    }

    /**
     * @brief Pushes a user-defined event.
     *
     * Creates an event of type EventType::User and immediately invokes
     * the registered event callback if one exists.
     *
     * @param userCode The application-defined event code.
     * @param data Optional data associated with the event.
     */
    void pushUserEvent(uint32_t userCode, std::any data = {}) {
        knot::Event event;
        event.type = knot::EventType::User;
        event.userCode = userCode;
        event.userData = std::move(data);

        if (eventCallback) {
            eventCallback(event);
        }
    }

    /**
     * @brief Schedules a one-time user event.
     *
     * The event is triggered once after the specified interval.
     * The interval is measured in milliseconds. Timers scheduled from a timer
     * callback start counting down on the next frame.
     *
     * @param interval The delay before the event is triggered, in milliseconds.
     * @param eventCode The application-defined event code.
     * @param eventData Optional data associated with the event.
     *
     * @return The unique ID assigned to the timer task.
     */
    int after(int interval, uint32_t eventCode, std::any eventData = {});

    /**
     * @brief Schedules a repeating user event.
     *
     * The event is triggered repeatedly using the specified interval.
     * The interval is measured in milliseconds. Timers scheduled from a timer
     * callback start counting down on the next frame.
     *
     * @param interval The time between event triggers, in milliseconds.
     * @param eventCode The application-defined event code.
     * @param eventData Optional data associated with the event.
     *
     * @return The unique ID assigned to the timer task.
     */
    int repeat(int interval, uint32_t eventCode, std::any eventData = {});

    /**
     * @brief Cancels a scheduled timer task by its ID.
     *
     * A callback can cancel a timer due later in the same frame. One-time
     * timers have already been removed when their callbacks run. Repeating
     * timers can cancel themselves.
     *
     * @param id The unique ID returned by after() or repeat().
     * @return true if the timer task was found and removed, false otherwise.
     */
    bool cancelTimer(int id);

    /**
     * @brief Requests the engine to stop running.
     *
     * The main loop exits after the current iteration finishes.
     */
    void quit();

private:
    Window window;

    int width = 0;
    int height = 0;
    std::string title;
    bool shouldQuit = false;

    bool initialized = false;
    bool configActive = false;
    float unscaledDeltaTime = 0.0f;
    float deltaTime = 0.0f;
    float fixedAccumulator = 0.0f;
    float fixedInterpolationAlpha = 0.0f;
    float unscaledMillisecondRemainder = 0.0f;
    int unscaledDeltaTimeMs = 0;
    float millisecondRemainder = 0.0f;
    int deltaTimeMs = 0;
    double lastFrame = 0.0;

    Scene* scene = nullptr;

    void update();
    VoidResult render();
    void processTimer();
    void cancelAndJoinAsyncLoading();

    struct AsyncLoadingState {
        Scene* targetScene = nullptr;
        std::unique_ptr<LoadingTask> task;
        std::function<void(VoidResult)> onComplete;
        std::thread worker;
        std::atomic<bool> workerDone{false};
        std::mutex resultMutex;
        VoidResult workerResult;
        VoidResult mainThreadResult;
        bool screenEntered = false;
    };

    std::unique_ptr<ILoadingScreen> loadingScreen;
    std::unique_ptr<AsyncLoadingState> loadingState;

    std::function<void(Event&)> eventCallback = nullptr;

    RenderLoopCallback renderLoopCallback;
    StartupLoopCallback startupLoopCallback;

    detail::TimerQueue timers;
};
} // namespace knot
