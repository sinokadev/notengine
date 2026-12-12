// SPDX-License-Identifier: Apache-2.0

#include <knot/detail/timer_queue.h>

#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

namespace {

void check(bool ok, const char* message) {
    if (!ok) {
        std::cerr << "[FAIL] " << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

void testCancellation() {
    knot::detail::TimerQueue timers;
    std::vector<std::uint32_t> events;
    const int first = timers.repeat(5, 1, std::string("payload"));
    const int second = timers.repeat(5, 2);
    timers.repeat(5, 3);
    const int once = timers.after(5, 4);
    const int skipped = timers.after(5, 5);
    const int skippedRepeat = timers.repeat(5, 6);

    auto dispatch = [&](std::uint32_t code, std::any data) {
        events.push_back(code);
        if (code == 4) {
            check(!timers.cancel(once), "one-shot was still pending inside its callback");
            check(timers.cancel(skipped), "could not cancel the next one-shot");
            check(timers.cancel(skippedRepeat), "could not cancel a repeat from a one-shot");
        } else if (code == 1) {
            check(timers.cancel(first), "repeat could not cancel itself");
            check(!timers.cancel(first), "repeat was canceled twice");
            check(timers.cancel(second), "could not cancel the next repeat");
            check(std::any_cast<std::string>(data) == "payload", "self-cancellation lost the payload");
        }
    };

    timers.advance(5, dispatch);
    timers.advance(5, dispatch);
    check(events == std::vector<std::uint32_t>{4, 1, 3, 3}, "cancellation altered unrelated timers or dispatch order");
}

void testSchedulingDuringDispatch() {
    knot::detail::TimerQueue timers;
    std::vector<std::uint32_t> events;
    timers.after(1, 1);
    const int last = timers.repeat(1, 2);

    auto dispatch = [&](std::uint32_t code, std::any data) {
        events.push_back(code);
        if (code == 1) {
            timers.after(0, 3);
            timers.repeat(4, 4, 42);
        } else if (code == 2) {
            check(timers.cancel(last), "could not cancel the last due repeat");
            timers.repeat(1, 5);
        } else if (code == 4) {
            check(std::any_cast<int>(data) == 42, "repeat lost its payload");
        }
    };

    timers.advance(10, dispatch);
    check(events == std::vector<std::uint32_t>{1, 2}, "new timers ran in their creation frame");
    timers.advance(3, dispatch);
    check(events == std::vector<std::uint32_t>{1, 2, 3, 5}, "new timers did not start on the next frame");
    timers.advance(2, dispatch);
    timers.advance(3, dispatch);
    check(events == std::vector<std::uint32_t>{1, 2, 3, 5, 4, 5, 4, 5}, "repeat lost elapsed time or changed order");
}

} // namespace

int main() {
    testCancellation();
    testSchedulingDuringDispatch();
    std::cout << "[PASS] Timer callback tests\n";
    return EXIT_SUCCESS;
}
