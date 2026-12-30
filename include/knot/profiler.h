#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>

namespace knot {

/** @brief Identifies a timed rendering pass in the built-in frame profiler. */
enum class ProfilePass : std::uint8_t {
    CullingAndGrouping = 0,
    Shadow,
    PrePass,
    SSAO,
    SSGI,
    SSR,
    ForwardOpaque,
    Particles,
    HeightFog,
    VolumetricFog,
    PostProcessing,
    Count
};

/** @brief Number of timed passes tracked by FrameProfiler. */
inline constexpr std::size_t kProfilePassCount = static_cast<std::size_t>(ProfilePass::Count);

/** @brief Averaged CPU and GPU timings for a single rendering pass. */
struct ProfilePassSnapshot {
    const char* name = "Unknown";
    double cpuMs = 0.0;
    double gpuMs = 0.0;
    std::uint32_t samples = 0;
};

/** @brief Snapshot of accumulated per-pass CPU/GPU timings since the last reset or auto-log. */
struct ProfileSnapshot {
    std::uint32_t frames = 0;
    std::array<ProfilePassSnapshot, kProfilePassCount> passes{};
};

/** @brief Collects per-pass CPU timings and latency-buffered OpenGL GPU timer queries. */
class FrameProfiler {
public:
    /** @brief Returns the human-readable label for a profiling pass. */
    static const char* passName(ProfilePass pass);

    /** @brief Begins a GPU GL_TIME_ELAPSED query for @p pass in the current ring slot. */
    void beginGpu(ProfilePass pass, bool enabled);

    /** @brief Ends the active GPU GL_TIME_ELAPSED query for @p pass. */
    void endGpu(ProfilePass pass, bool enabled);

    /** @brief Accumulates a CPU duration in milliseconds for @p pass. */
    void addCpu(ProfilePass pass, float ms, bool enabled);

    /** @brief Polls completed GPU query results from the oldest ring slot and advances the slot index. */
    void collectGpuResults(bool enabled);

    /** @brief Logs averaged per-pass timings to stdout when auto-logging is enabled and the window elapses. */
    void maybeLog(bool enabled);

    /** @brief Returns averaged per-pass CPU/GPU timings accumulated so far. */
    ProfileSnapshot getSnapshot() const;

    /** @brief Clears accumulated pass timings and active GPU query markers without deleting query objects. */
    void reset();

    /** @brief Releases OpenGL query objects (when @p hasContext is true) and resets all accumulated state. */
    void shutdown(bool hasContext);

    /** @brief Enables or disables automatic periodic logging to stdout. */
    void setAutoLog(bool enabled) {
        autoLog = enabled;
    }

    /** @brief Reports whether automatic periodic logging is enabled. */
    bool isAutoLogEnabled() const {
        return autoLog;
    }

private:
    struct PassStats {
        double cpuMs = 0.0;
        double gpuMs = 0.0;
        std::uint32_t samples = 0;
    };

    struct GpuQuerySlot {
        std::array<unsigned int, kProfilePassCount> queries{};
        std::array<bool, kProfilePassCount> active{};
        bool inUse = false;
    };

    static constexpr std::size_t kQueryLatencyFrames = 3;

    std::array<GpuQuerySlot, kQueryLatencyFrames> gpuQuerySlots{};
    std::array<PassStats, kProfilePassCount> accum{};
    std::size_t writeSlot = 0;
    std::size_t frameIndex = 0;
    std::uint32_t accumulatedFrames = 0;
    std::chrono::steady_clock::time_point lastLogTime{};
    bool lastLogTimeValid = false;
    bool autoLog = true;
};

} // namespace knot
