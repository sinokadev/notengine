// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <algorithm>
#include <any>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <utility>
#include <vector>

namespace knot {
/**
 * @brief Represents a scheduled user event.
 *
 * Timer tasks are internally used by Engine::after() and Engine::repeat()
 * to schedule user events.
 */
struct TimerTask {
    /**
     * @brief The application-defined event code.
     */
    std::uint32_t eventCode;

    /**
     * @brief Data passed to the event callback when the timer fires.
     */
    std::any eventData;

    /**
     * @brief Time remaining until the next event trigger, in milliseconds.
     */
    int time;

    /**
     * @brief The interval between repeated triggers, in milliseconds.
     */
    int interval;

    /**
     * @brief The unique identifier of the timer task.
     */
    int id;
};

namespace detail {

class TimerQueue {
public:
    int after(int delay, std::uint32_t code, std::any data = {}) {
        const int id = nextId++;
        oneShots.emplace(id, TimerTask{code, std::move(data), delay, 0, id});
        return id;
    }

    int repeat(int interval, std::uint32_t code, std::any data = {}) {
        const int safeInterval = std::max(1, interval);
        const int id = nextId++;
        repeats.emplace(id, TimerTask{code, std::move(data), safeInterval, safeInterval, id});
        return id;
    }

    bool cancel(int id) {
        return oneShots.erase(id) != 0 || repeats.erase(id) != 0;
    }

    void clear() {
        oneShots.clear();
        repeats.clear();
    }

    template <typename Dispatch> void advance(int elapsedMs, Dispatch dispatch) {
        const int clampedElapsed = std::max(0, elapsedMs);
        // Freeze both lists before the first callback can schedule another timer.
        const auto dueOnce = collectDue(oneShots, clampedElapsed);
        const auto dueRepeat = collectDue(repeats, clampedElapsed);

        // Look up each ID again so an earlier callback can cancel a later event.
        for (int id : dueOnce) {
            auto node = oneShots.extract(id);
            if (!node.empty()) {
                dispatch(node.mapped().eventCode, std::move(node.mapped().eventData));
            }
        }
        for (int id : dueRepeat) {
            if (auto task = reschedule(id)) {
                dispatch(task->eventCode, std::move(task->eventData));
            }
        }
    }

private:
    // Increasing IDs preserve registration order within each kind of timer.
    using Tasks = std::map<int, TimerTask>;

    static std::vector<int> collectDue(Tasks& tasks, int elapsedMs) {
        std::vector<int> due;
        constexpr int kMinRemaining = std::numeric_limits<int>::min() / 2;
        for (auto& [id, task] : tasks) {
            if (task.time < kMinRemaining + elapsedMs) {
                task.time = kMinRemaining;
            } else {
                task.time -= elapsedMs;
            }
            if (task.time <= 0) {
                due.push_back(id);
            }
        }
        return due;
    }

    std::optional<TimerTask> reschedule(int id) {
        auto it = repeats.find(id);
        if (it == repeats.end()) {
            return std::nullopt;
        }
        const int interval = std::max(1, it->second.interval);
        it->second.time += interval;
        if (it->second.time <= 0) {
            // Preserve sub-interval phase without unbounded negative drift or catch-up bursts.
            const int remainder = it->second.time % interval;
            it->second.time = remainder + interval;
        }
        return it->second;
    }

    Tasks oneShots;
    Tasks repeats;
    int nextId = 1;
};

} // namespace detail
} // namespace knot
