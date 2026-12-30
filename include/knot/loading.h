#pragma once

#include <atomic>
#include <chrono>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>

#include <glm/vec4.hpp>
#include <knot/error.h>
#include <knot/texture.h>

namespace knot {

/** @brief Snapshot of the current asynchronous loading state passed to ILoadingScreen::render(). */
struct LoadingProgress {
    /** @brief Normalized progress in [0.0, 1.0]. */
    float progress = 0.0f;
    /** @brief High-level loading stage label (e.g. "Parsing scene", "Uploading textures"). */
    std::string stage;
    /** @brief Name or path of the asset currently being processed. */
    std::string currentAsset;
    /** @brief Number of completed items in the current task. */
    int completedItems = 0;
    /** @brief Total number of items in the current task (0 if indeterminate). */
    int totalItems = 0;
    /** @brief Seconds elapsed since the loading task started. */
    float elapsedSeconds = 0.0f;
};

/**
 * @brief Interface for customizable loading screens rendered while Engine::loadSceneAsync() runs.
 *
 * Both the built-in DefaultLoadingScreen preset and user-authored loading screens
 * implement this exact interface.
 */
class ILoadingScreen {
public:
    virtual ~ILoadingScreen() = default;

    /** @brief Invoked once on the main thread when entering the loading state. */
    virtual void onEnter() {
    }

    /** @brief Invoked once per frame on the main thread while loading is in progress. */
    virtual void render(const LoadingProgress& progress, int framebufferWidth, int framebufferHeight) = 0;

    /** @brief Invoked once on the main thread when exiting the loading state. */
    virtual void onExit() {
    }
};

/** @brief Convenience callback signature for lightweight custom loading screens. */
using LoadingScreenCallback = std::function<void(const LoadingProgress&, int framebufferWidth, int framebufferHeight)>;

/** @brief Configuration options for the built-in DefaultLoadingScreen preset. */
struct DefaultLoadingScreenOptions {
    /** @brief Draws the centered logo (customLogo if provided, otherwise the built-in Knot logo). */
    bool showLogo = true;
    /** @brief Draws the horizontal progress bar below the logo. */
    bool showProgressBar = true;
    /** @brief Draws the stage label and percentage text using the built-in debug font. */
    bool showStageText = true;
    /** @brief Optional custom logo texture; null uses the embedded engine logo. */
    std::shared_ptr<Texture> customLogo;
    /** @brief Fullscreen background clear color. */
    glm::vec4 backgroundColor{0.06f, 0.07f, 0.09f, 1.0f};
    /** @brief Progress bar background track color. */
    glm::vec4 barBackgroundColor{0.18f, 0.20f, 0.24f, 1.0f};
    /** @brief Progress bar filled portion color. */
    glm::vec4 barFillColor{0.35f, 0.72f, 1.0f, 1.0f};
    /** @brief Progress bar width as a fraction of framebuffer width in (0, 1]. */
    float barWidthRatio = 0.45f;
    /** @brief Progress bar height in pixels. */
    float barHeightPx = 10.0f;
};

/**
 * @brief Built-in loading screen preset displaying a logo and progress bar.
 *
 * Implemented strictly through ILoadingScreen so it uses the same lifecycle and
 * rendering contract as any user-defined loading screen.
 */
class DefaultLoadingScreen final : public ILoadingScreen {
public:
    explicit DefaultLoadingScreen(DefaultLoadingScreenOptions options = {});
    ~DefaultLoadingScreen() override;

    DefaultLoadingScreen(const DefaultLoadingScreen&) = delete;
    DefaultLoadingScreen& operator=(const DefaultLoadingScreen&) = delete;

    void onEnter() override;
    void render(const LoadingProgress& progress, int framebufferWidth, int framebufferHeight) override;
    void onExit() override;

private:
    void ensureResources();
    void releaseResources();

    DefaultLoadingScreenOptions options;
    unsigned int logoProgram = 0;
    unsigned int barProgram = 0;
    unsigned int quadVao = 0;
    unsigned int embeddedLogoTex = 0;
    int embeddedLogoWidth = 0;
    int embeddedLogoHeight = 0;
    bool resourcesAttempted = false;
};

/**
 * @brief Thread-safe coordination handle passed to an Engine::loadSceneAsync() worker function.
 *
 * Worker threads update progress metadata and enqueue main-thread GPU/scene commit
 * callbacks via enqueueMainThread(). The engine's main loop pumps those callbacks
 * within a per-frame time budget while keeping the loading screen responsive.
 */
class LoadingTask {
public:
    LoadingTask();

    /** @brief Updates the current loading stage label (thread-safe). */
    void setStage(std::string stage);

    /** @brief Updates the current asset label (thread-safe). */
    void setCurrentAsset(std::string asset);

    /** @brief Sets the normalized progress in [0.0, 1.0] (thread-safe). */
    void setProgress(float normalizedProgress);

    /** @brief Sets completed and total item counts (thread-safe).
     *  When @p total > 0, also updates progress to @c completed / total. */
    void setItemCounts(int completed, int total);

    /** @brief Schedules a callback to execute on the main thread (with an active OpenGL context). */
    void enqueueMainThread(std::function<VoidResult()> work);

    /** @brief Requests cancellation of the worker task (thread-safe). */
    void cancel();

    /** @brief Reports whether cancellation has been requested (thread-safe). */
    bool isCancelled() const;

    /** @brief Returns a thread-safe snapshot of the current LoadingProgress. */
    LoadingProgress snapshotProgress() const;

    /** @brief Reports whether any main-thread commit callbacks are waiting to run. */
    bool hasPendingMainThreadWork() const;

    /**
     * @brief Executes queued main-thread commit callbacks up to @p budgetMs milliseconds.
     *
     * Always executes at least one callback if the queue is non-empty so forward
     * progress is guaranteed even on slow frames.
     *
     * @param budgetMs Maximum time budget in milliseconds for this frame.
     * @return Success, or the first error returned by a queued commit callback.
     */
    VoidResult pumpMainThread(double budgetMs = 5.0);

private:
    mutable std::mutex mutex;
    LoadingProgress progressState;
    std::deque<std::function<VoidResult()>> mainThreadQueue;
    std::atomic<bool> cancelled{false};
    std::chrono::steady_clock::time_point startTime;
};

/** @brief Wraps a LoadingScreenCallback into an ILoadingScreen implementation. */
std::unique_ptr<ILoadingScreen> makeLoadingScreen(LoadingScreenCallback callback);

} // namespace knot
