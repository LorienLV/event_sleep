#pragma once

#include <stdint.h>

#include <array>
#include <chrono>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

/**
 * Event-based sleeper that can sleep until a specified number of events have occurred.
 *
 */

class EventSleeper {
public:
    using duration_t = uint64_t;

    enum Event {
        // Time events.
        WallSeconds,
        WallMilliseconds,
        WallMicroseconds,
        WallNanoseconds,
        // Perf events.
        Instructions
    };

    static constexpr auto event_to_str = std::to_array<std::string_view>(
        {[std::to_underlying(Event::WallSeconds)] = "wall-seconds",
         [std::to_underlying(Event::WallMilliseconds)] = "wall-milliseconds",
         [std::to_underlying(Event::WallMicroseconds)] = "wall-microseconds",
         [std::to_underlying(Event::WallNanoseconds)] = "wall-nanoseconds",
         [std::to_underlying(Event::Instructions)] = "instructions"});

    static const std::map<std::string, Event> str_to_event;

    /**
     * Create a new EventSleeper instance.
     *
     * @param event The event to monitor.
     * @param pid The PID of the process to monitor. If -1, monitor all processes.
     * If 0, monitor the current process and its children, > 0 for a specific process.
     * @param children_only Whether to monitor only child processes of the given
     * PID. Throws an exception if PID != 0 and children_only is true. If
     * monitoring a perf counter, this will enable the counter on exec() of any
     * newly created child process.
     * @param exclude_kernel Whether to exclude kernel events. Only applicable
     * for perf events.
     * @param cpus The list of CPUs to monitor. If empty, all CPUs will be
     * monitored. Only applicable for perf events.
     * @param poll_freq_ns How often the event is polled for updates (nanoseconds).
     * This is only used for perf events. This is useful when the measured perf
     * event is expected to grow very fast and the user wants more precision.
     */
    EventSleeper(Event event,
                 int pid,
                 bool children_only,
                 bool exclude_kernel,
                 std::vector<int> cpus = {},
                 duration_t poll_freq_ns = 10000);

    /**
     * Destructor. Closes any open file descriptors.
     *
     */
    ~EventSleeper();

    // Disable copies.
    EventSleeper(const EventSleeper &) = delete;
    EventSleeper &operator=(const EventSleeper &) = delete;

    /**
     * After calling this function, wait() will return true after at least
     * @p duration events have occurred.
     */
    void start(duration_t duration);

    /**
     * Block execution until at least duration events have occurred sine the call
     * to start() or the timeout expires.
     *
     * This function can be called multiple times after start is called. It will
     * return true if duration events have occurred and false otherwise (for
     * example on timeout).
     *
     * @param timeout_ns Timeout duration in nanoseconds. If the optional is not
     * set, the function will block until duration events have occurred.
     * @return True if duration events have occurred, false if timed out without
     * reaching the required duration.
     */
    bool wait(std::optional<duration_t> timeout_ns);

private:
    /**
     * Returns true if the event is a time event.
     *
     * @return True of the event is a time event, false otherwise.
     */
    bool is_wall_time_event() {
        return std::to_underlying(event_) <= std::to_underlying(Event::WallNanoseconds);
    }

    /**
     * Returns true if the event is a perf event.
     *
     * @return True if the event is a perf event, false otherwise.
     */
    bool is_perf_event() { return !is_wall_time_event(); }

    bool start_called_ = false;

    Event event_;
    duration_t target_nevents_ = 0;

    // For perf events.
    std::vector<int> fds_;
    duration_t start_perf_cnt_ = 0;
    duration_t poll_freq_ns_ = 0;

    // For time events.
    std::chrono::steady_clock::time_point start_time_;
};