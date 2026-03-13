#include "event_sleeper.h"

#include <fcntl.h>
#include <linux/perf_event.h>
#include <poll.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>

#include <cassert>
#include <cstring>
#include <thread>

const std::map<std::string, EventSleeper::Event> EventSleeper::str_to_event = []() {
    std::map<std::string, EventSleeper::Event> m;
    for (size_t i = 0; i < event_to_str.size(); ++i) {
        m.emplace(event_to_str[i], static_cast<EventSleeper::Event>(i));
    }
    return m;
}();

namespace {

struct PerfEvent {
    perf_type_id type;
    perf_hw_id id;
};

struct PerfReadFormat {
    uint64_t value;
    uint64_t time_enabled;
    uint64_t time_running;
};

/**
 * Open a perf event counter for the specific process and CPU.
 *
 * @param pevent The PerfEvent to open.
 * @param pid The PID of the process to monitor. PID == 0 -> this process.
 * PID > 0 -> specific process. PID < 0 -> all processes.
 * @param enable_on_exec Whether to automatically enable the counter on exec()
 * of child processes.
 * @param cpu The CPU to monitor. CPU == -1 -> all CPUs.
 * @param exclude_kernel Whether to exclude kernel space events.
 * @return The return value of perf_event_open syscall, which is a file
 * descriptor for the opened perf event counter, or -1 on error.
 */
int open_perf_counter(const PerfEvent &pevent,
                      int pid,
                      bool enable_on_exec,
                      int cpu,
                      bool exclude_kernel) {
    struct perf_event_attr pe;
    std::memset(&pe, 0, sizeof(pe));

    pe.size = sizeof(pe);

    pe.type = pevent.type;
    pe.config = pevent.id;

    // Children (and other threads) inherit.
    pe.inherit = 1;

    // Do not start measuring events immediately.
    pe.disabled = 1;

    // Automatically enable the counter on child processes (just after exec()).
    pe.enable_on_exec = enable_on_exec;

    // Measure kernel and hypervisor?
    pe.exclude_kernel = exclude_kernel;
    pe.exclude_hv = 1;

    // To determine if the counter was multiplexed when read.
    pe.read_format = PERF_FORMAT_TOTAL_TIME_ENABLED | PERF_FORMAT_TOTAL_TIME_RUNNING;

    return syscall(__NR_perf_event_open, &pe, pid, cpu, -1, 0);
}

/**
 * Transform a duration_t in number of (time) events to nanoseconds.
 *
 * @param event The event type.
 * @param nevents The duration in number of events.
 * @return nevents in nanoseconds, based on the event type.
 */
EventSleeper::duration_t nevents_to_ns(EventSleeper::Event event,
                                       EventSleeper::duration_t nevents) {
    switch (event) {
        case EventSleeper::Event::WallSeconds:
            return nevents * 1000000000ULL;
        case EventSleeper::Event::WallMilliseconds:
            return nevents * 1000000ULL;
        case EventSleeper::Event::WallMicroseconds:
            return nevents * 1000ULL;
        case EventSleeper::Event::WallNanoseconds:
            return nevents;
        default:
            throw std::invalid_argument("Invalid wall time event type");
    }
}

/**
 * Get the PerfEvent corresponding to the given event.
 *
 * @param event The event type.
 * @return The corresponding perf event.
 */
PerfEvent get_perf_event(EventSleeper::Event event) {
    switch (event) {
        case EventSleeper::Event::Instructions:
            return {PERF_TYPE_HARDWARE, PERF_COUNT_HW_INSTRUCTIONS};
        default:
            throw std::invalid_argument("Invalid perf event type");
    }
}

}  // namespace

EventSleeper::EventSleeper(Event event,
                           int pid,
                           bool children_only,
                           bool exclude_kernel,
                           std::vector<int> cpus,
                           duration_t poll_freq_ns)
    : event_(event) {
    poll_freq_ns_ = poll_freq_ns;

    if (is_wall_time_event()) {
        return;  // Nothing to configure.
    }
    else {
        if (pid == -1 && cpus.empty()) {
            throw std::invalid_argument("If PID == -1, the CPU list cannot be empty.");
        }

        if (pid != 0 && children_only) {
            throw std::invalid_argument("If PID != 0, children_only cannot be true.");
        }

        if (cpus.empty()) {
            cpus.push_back(-1);  // Monitor all CPUs.
        }

        for (const auto cpu : cpus) {
            const auto fd = open_perf_counter(
                get_perf_event(event), pid, children_only, cpu, exclude_kernel);

            if (fd == -1) {
                if (errno == ESRCH) {
                    throw std::runtime_error("No such process with PID " +
                                             std::to_string(pid));
                }
                else if (errno == EACCES) {
                    throw std::runtime_error(
                        "Permission denied to monitor the specified event. "
                        "Try running as root or adjusting perf_event_paranoid.");
                }
                else {
                    throw std::runtime_error("Failed to open perf event counter: " +
                                             std::string(std::strerror(errno)));
                }
            }

            fds_.push_back(fd);
        }

        if (!children_only) {
            for (const int &fd : fds_) {
                if (ioctl(fd, PERF_EVENT_IOC_ENABLE, 0) == -1) {
                    throw std::runtime_error("Failed to enable perf event counter: " +
                                             std::string(std::strerror(errno)));
                }
            }
        }
    }
}

EventSleeper::~EventSleeper() {
    for (const int &fd : fds_) {
        close(fd);
    }
}

void EventSleeper::start(duration_t duration) {
    start_called_ = true;

    if (is_wall_time_event()) {
        // Always measure time events in nanoseconds.
        target_nevents_ = nevents_to_ns(event_, duration);
        start_time_ = std::chrono::steady_clock::now();
    }
    else {
        target_nevents_ = duration;
        start_perf_cnt_ = 0;

        for (const int &fd : fds_) {
            PerfReadFormat rf;

            if (read(fd, &rf, sizeof(rf)) != sizeof(rf)) {
                throw std::system_error(errno,
                                        std::generic_category(),
                                        "Failed to read perf event counter");
            }

            start_perf_cnt_ += rf.value;
        }
    }
}

bool EventSleeper::wait(std::optional<duration_t> timeout_ns) {
    if (!start_called_) {
        throw std::runtime_error("start() must be called before wait().");
    }

    const bool no_hang = timeout_ns.has_value();
    duration_t nevents = 0;

    if (is_wall_time_event()) {
        const auto now = std::chrono::steady_clock::now();

        nevents = std::chrono::duration_cast<std::chrono::nanoseconds>(now - start_time_)
                      .count();

        if (nevents < target_nevents_) {
            duration_t sleep_ns = target_nevents_ - nevents;

            if (no_hang) {
                sleep_ns = std::min(sleep_ns, *timeout_ns);
            }

            std::this_thread::sleep_for(std::chrono::nanoseconds(sleep_ns));

            nevents += sleep_ns;
        }
    }
    else {
        assert(!fds_.empty());

        const auto start = std::chrono::steady_clock::now();

        while (true) {
            // The real counter is in the PMU counters that are going to be read.
            nevents = 0;

            for (const auto &fd : fds_) {
                // Read the counter values.
                PerfReadFormat rf;
                if (read(fd, &rf, sizeof(rf)) != sizeof(rf)) {
                    throw std::system_error(errno,
                                            std::generic_category(),
                                            "Failed to read perf event counter");
                }

                if (rf.time_running < rf.time_enabled) {
                    throw std::runtime_error(
                        "Counter was multiplexed, which is not supported by "
                        "EventSleeper.");
                }

                nevents += rf.value;
            }

            if (nevents < start_perf_cnt_) {
                throw std::runtime_error("Perf counter was reset or overflowed.");
            }

            nevents -= start_perf_cnt_;

            if (nevents >= target_nevents_) {
                break;  // Target reached.
            }

            const auto now = std::chrono::steady_clock::now();
            const duration_t diff =
                std::chrono::duration_cast<std::chrono::nanoseconds>(now - start).count();

            if (no_hang && diff >= *timeout_ns) {
                break;  // Timeout reached.
            }

            // Sleep for a while before polling again.
            duration_t sleep_ns = poll_freq_ns_;

            if (no_hang) {
                sleep_ns = std::min(sleep_ns, *timeout_ns - diff);
            }

            std::this_thread::sleep_for(std::chrono::nanoseconds(sleep_ns));
        }
    }

    return nevents >= target_nevents_;
}
