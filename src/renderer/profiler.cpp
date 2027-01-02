#include <knot/logger.h>
#include <knot/profiler.h>

#include <glad/gl.h>

#include <cmath>
#include <cstdio>
#include <string>

namespace knot {

const char* FrameProfiler::passName(ProfilePass pass) {
    switch (pass) {
    case ProfilePass::CullingAndGrouping:
        return "Cull+Group";
    case ProfilePass::Shadow:
        return "Shadow";
    case ProfilePass::PrePass:
        return "PrePass";
    case ProfilePass::SSAO:
        return "SSAO";
    case ProfilePass::SSGI:
        return "SSGI";
    case ProfilePass::SSR:
        return "SSR";
    case ProfilePass::ForwardOpaque:
        return "Forward";
    case ProfilePass::Particles:
        return "Particles";
    case ProfilePass::HeightFog:
        return "HeightFog";
    case ProfilePass::VolumetricFog:
        return "VolumetricFog";
    case ProfilePass::PostProcessing:
        return "Post";
    case ProfilePass::Count:
        break;
    }
    return "Unknown";
}

void FrameProfiler::beginGpu(ProfilePass pass, bool enabled) {
    if (!enabled) {
        return;
    }

    const std::size_t slotIndex = writeSlot % kQueryLatencyFrames;
    GpuQuerySlot& slot = gpuQuerySlots[slotIndex];
    const std::size_t passIndex = static_cast<std::size_t>(pass);

    if (slot.queries[passIndex] == 0) {
        glGenQueries(1, &slot.queries[passIndex]);
        if (slot.queries[passIndex] == 0) {
            return;
        }
    }

    glBeginQuery(GL_TIME_ELAPSED, slot.queries[passIndex]);
    slot.active[passIndex] = true;
    slot.inUse = true;
}

void FrameProfiler::endGpu(ProfilePass pass, bool enabled) {
    if (!enabled) {
        return;
    }

    const std::size_t slotIndex = writeSlot % kQueryLatencyFrames;
    GpuQuerySlot& slot = gpuQuerySlots[slotIndex];
    const std::size_t passIndex = static_cast<std::size_t>(pass);

    if (slot.queries[passIndex] == 0 || !slot.active[passIndex]) {
        return;
    }

    glEndQuery(GL_TIME_ELAPSED);
}

void FrameProfiler::addCpu(ProfilePass pass, float ms, bool enabled) {
    if (!enabled || !std::isfinite(ms) || ms < 0.0f) {
        return;
    }

    PassStats& stats = accum[static_cast<std::size_t>(pass)];
    stats.cpuMs += static_cast<double>(ms);
    stats.samples += 1;
}

void FrameProfiler::collectGpuResults(bool enabled) {
    if (!enabled) {
        return;
    }

    // Read the oldest completed slot (latency of kQueryLatencyFrames-1 frames) to avoid stalls.
    if (frameIndex + 1 < kQueryLatencyFrames) {
        frameIndex += 1;
        writeSlot = (writeSlot + 1) % kQueryLatencyFrames;
        return;
    }

    const std::size_t readSlotIndex = (writeSlot + 1) % kQueryLatencyFrames;
    GpuQuerySlot& slot = gpuQuerySlots[readSlotIndex];

    if (slot.inUse) {
        for (std::size_t i = 0; i < kProfilePassCount; ++i) {
            if (!slot.active[i] || slot.queries[i] == 0) {
                continue;
            }

            GLuint available = 0;
            glGetQueryObjectuiv(slot.queries[i], GL_QUERY_RESULT_AVAILABLE, &available);
            if (available == GL_FALSE) {
                // Keep slot for a later try; don't advance read pointer aggressively.
                break;
            }

            GLuint64 ns = 0;
            glGetQueryObjectui64v(slot.queries[i], GL_QUERY_RESULT, &ns);
            accum[i].gpuMs += static_cast<double>(ns) / 1000000.0;
            // samples are counted by CPU pass invocations; GPU may be missing if pass skipped.
            slot.active[i] = false;
        }

        bool anyActive = false;
        for (bool active : slot.active) {
            anyActive = anyActive || active;
        }
        if (!anyActive) {
            slot.inUse = false;
            accumulatedFrames += 1;
        }
    } else {
        accumulatedFrames += 1;
    }

    frameIndex += 1;
    writeSlot = (writeSlot + 1) % kQueryLatencyFrames;
}

ProfileSnapshot FrameProfiler::getSnapshot() const {
    ProfileSnapshot snapshot;
    const std::uint32_t frames = accumulatedFrames;
    snapshot.frames = frames;
    const double frameDiv = frames > 0 ? static_cast<double>(frames) : 1.0;

    for (std::size_t i = 0; i < kProfilePassCount; ++i) {
        const PassStats& stats = accum[i];
        ProfilePassSnapshot& out = snapshot.passes[i];
        out.name = passName(static_cast<ProfilePass>(i));
        out.cpuMs = stats.samples > 0 ? (stats.cpuMs / static_cast<double>(stats.samples)) : 0.0;
        out.gpuMs = stats.gpuMs > 0.0 ? (stats.gpuMs / frameDiv) : 0.0;
        out.samples = stats.samples;
    }

    return snapshot;
}

void FrameProfiler::reset() {
    accum.fill(PassStats{});
    for (auto& slot : gpuQuerySlots) {
        slot.active.fill(false);
        slot.inUse = false;
    }
    writeSlot = 0;
    frameIndex = 0;
    accumulatedFrames = 0;
    lastLogTimeValid = false;
}

void FrameProfiler::shutdown(bool hasContext) {
    for (auto& slot : gpuQuerySlots) {
        for (unsigned int& q : slot.queries) {
            if (q != 0 && hasContext && glDeleteQueries != nullptr) {
                glDeleteQueries(1, &q);
            }
            q = 0;
        }
        slot.active.fill(false);
        slot.inUse = false;
    }
    accum.fill(PassStats{});
    writeSlot = 0;
    frameIndex = 0;
    accumulatedFrames = 0;
    lastLogTimeValid = false;
}

void FrameProfiler::maybeLog(bool enabled) {
    if (!enabled || !autoLog) {
        return;
    }

    const auto now = std::chrono::steady_clock::now();
    if (!lastLogTimeValid) {
        lastLogTime = now;
        lastLogTimeValid = true;
        return;
    }

    const float elapsedSec = std::chrono::duration<float>(now - lastLogTime).count();
    if (elapsedSec < 1.0f && accumulatedFrames < 60) {
        return;
    }

    const std::uint32_t frames = accumulatedFrames > 0 ? accumulatedFrames : 1;
    std::string line;
    line.reserve(256);
    line += "[Profile avg ";
    line += std::to_string(frames);
    line += "f]";

    for (std::size_t i = 0; i < kProfilePassCount; ++i) {
        const PassStats& stats = accum[i];
        if (stats.samples == 0 && stats.gpuMs <= 0.0) {
            continue;
        }

        const double cpuAvg = stats.samples > 0 ? (stats.cpuMs / static_cast<double>(stats.samples)) : 0.0;
        const double gpuAvg = stats.gpuMs > 0.0 ? (stats.gpuMs / static_cast<double>(frames)) : 0.0;

        char buf[96];
        if (gpuAvg > 0.0) {
            std::snprintf(buf, sizeof(buf), " %s cpu=%.2fms gpu=%.2fms |", passName(static_cast<ProfilePass>(i)), cpuAvg, gpuAvg);
        } else {
            std::snprintf(buf, sizeof(buf), " %s cpu=%.2fms |", passName(static_cast<ProfilePass>(i)), cpuAvg);
        }
        line += buf;
    }

    if (!line.empty() && line.back() == '|') {
        line.pop_back();
    }

    log::renderer("Profiler").info(line);

    accum.fill(PassStats{});
    accumulatedFrames = 0;
    lastLogTime = now;
    lastLogTimeValid = true;
}

} // namespace knot
