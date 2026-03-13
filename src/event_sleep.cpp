#include <getopt.h>

#include <iostream>
#include <numeric>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "event_sleeper.h"

struct Options {
    std::optional<EventSleeper::duration_t> delay;
    std::optional<EventSleeper::Event> delay_event;
    int pid = -1;
    std::vector<int> cpus;
    bool exclude_kernel = false;
};

/**
 * Convert a string representation of a CPU range into a vector of CPU numbers.
 *
 * @param str Comma separated list of CPU numbers and ranges, i.e., integers
 * and integer ranges separated by commas (e.g., "0,2,4-6").
 * @return The corresponding vector of CPU numbers (e.g., {0, 2, 4, 5, 6}).
 */
std::vector<int> str_to_cpu_vector(const std::string &str) {
    auto throw_format_error = [&str](const std::string &suffix = "") {
        throw std::invalid_argument("Invalid CPU list format: " + str +
                                    ". Expected format: comma-separated list of CPU "
                                    "numbers or ranges (e.g., 0,2,4-6)." +
                                    suffix);
    };

    for (char c : str) {
        if (!std::isdigit(c) && c != ',' && c != '-') {
            throw_format_error();
        }
    }

    std::vector<std::vector<std::string>> tokens;

    std::istringstream stream1(str);
    std::string token1;

    while (std::getline(stream1, token1, ',')) {
        tokens.emplace_back();

        std::istringstream stream2(token1);
        std::string token2;

        while (std::getline(stream2, token2, '-')) {
            tokens.back().push_back(token2);
        }

        if (!stream2.str().empty() && stream2.str().back() == '-') {
            tokens.back().push_back("");
        }
    }

    if (!stream1.str().empty() && stream1.str().back() == ',') {
        tokens.back().push_back("");
    }

    std::vector<int> cpus;
    try {
        for (const auto &range : tokens) {
            if (range.size() == 1) {
                cpus.push_back(std::stoi(range[0]));
            }
            else if (range.size() == 2) {
                int start = std::stoi(range[0]);
                int end = std::stoi(range[1]);

                if (start > end) {
                    throw std::invalid_argument(
                        "Invalid CPU range: " + range[0] + "-" + range[1] +
                        ". Start must be less than or equal to end.");
                }

                for (int i = start; i <= end; ++i) {
                    cpus.push_back(i);
                }
            }
            else {
                throw_format_error();
            }
        }
    }
    catch (const std::exception &e) {
        throw_format_error(" Error: " + std::string(e.what()));
    }

    // Sort and remove duplicates.
    std::sort(cpus.begin(), cpus.end());
    cpus.erase(std::unique(cpus.begin(), cpus.end()), cpus.end());

    return cpus;
}

/**
 * Print usage information for the program.
 */
void help(std::string_view program_name) {
    const auto delay_events =
        std::accumulate(std::next(EventSleeper::event_to_str.begin()),
                        EventSleeper::event_to_str.end(),
                        std::string{EventSleeper::event_to_str[0]},
                        [](std::string acc, std::string_view val) {
                            return std::move(acc) + ", " + std::string{val};
                        });

    std::cout
        << "Usage: " << program_name << " [OPTIONS]\n\n"
        << "Options:\n"
        << " -e, --event <event>     The event used for the delay. "
                                    "Possible values: " << delay_events << ".\n"
        << "                         If the event is a wall-time event, the pid "
                                    "and cpu list are ignored. [REQUIRED]\n"
        << " -d, --delay <duration>  Number of events to sleep for. [REQUIRED]\n"
        << " -p, --pid <pid>         PID of the process to monitor: "
                                    "-1 for all processes and its children, and "
                                    "> 0 for a specific process. "
                                    "(Default: -1)\n"
        << " -c, --cpus <cpu_list>   Comma-separated list of CPUs to monitor (e.g., 0,2,4-6).\n"
        << "                         Only applicable for perf events. If not set, all CPUs are monitored.\n"
        << "     --exclude-kernel    Exclude kernel events. Only applicable for perf events.\n"
        << " -h, --help              Show this help message and exit.\n";
}

Options parse_arguments(int argc, char *argv[]) {
    Options options;

    enum { OPT_EXCLUDE_KERNEL = 256 };

    static struct option long_options[] = {
        {         "event", required_argument, nullptr, 'e'},
        {         "delay", required_argument, nullptr, 'd'},
        {           "pid", required_argument, nullptr, 'p'},
        {          "cpus", required_argument, nullptr, 'c'},
        {"exclude-kernel",       no_argument, nullptr, 'k'},
        {          "help",       no_argument, nullptr, 'h'},
        {         nullptr,                 0, nullptr,   0}
    };

    int opt;
    while ((opt = getopt_long(argc, argv, "e:d:p:c:h", long_options, nullptr)) != -1) {
        switch (opt) {
            case 'e':
                try {
                    options.delay_event = EventSleeper::str_to_event.at(optarg);
                }
                catch (const std::out_of_range &) {
                    throw std::invalid_argument("Invalid event type: " + std::string(optarg));
                }
                break;
            case 'd':
                if (optarg[0] == '-') {
                    throw std::invalid_argument("Delay must be a non-negative integer");
                }
                options.delay = std::stoull(optarg);
                break;
            case 'p':
                options.pid = std::stoi(optarg);
                break;
            case 'c':
                options.cpus = str_to_cpu_vector(optarg);
                break;
            case 'k':
                options.exclude_kernel = true;
                break;
            case 'h':
                help(argv[0]);
                std::exit(0);
            default:
                help(argv[0]);
                std::exit(1);
        }
    }

    // Check for unexpected positional arguments
    if (optind < argc) {
        throw std::invalid_argument("Unexpected positional argument: " +
                                    std::string(argv[optind]));
    }

    if (!options.delay_event) {
        throw std::invalid_argument("Missing required argument: --event");
    }
    if (!options.delay) {
        throw std::invalid_argument("Missing required argument: --delay");
    }

    if (options.pid == 0) {
        throw std::invalid_argument(
            "Invalid PID: 0. PID must be -1 for all processes or a positive integer for "
            "a specific process.");
    }
    else if (options.pid < -1) {
        throw std::invalid_argument("Invalid PID: " + std::to_string(options.pid) +
                                    ". PID must be -1 for all processes or a positive "
                                    "integer for a specific process.");
    }

    // Print all provided options for debugging.
    // std::cout << "Parsed options:\n";
    // std::cout << "  Event: "
    //           << EventSleeper::event_to_str[std::to_underlying(*options.delay_event)]
    //           << "\n";
    // std::cout << "  Delay: " << *options.delay << "\n";
    // std::cout << "  PID: " << options.pid << "\n";
    // std::cout << "  CPUs: " << (options.cpus.empty() ? "all" : "") << "\n";
    // for (const auto &cpu : options.cpus) {
    //     std::cout << "    " << cpu << "\n";
    // }
    // std::cout << "  Exclude kernel: " << (options.exclude_kernel ? "yes" : "no") << "\n";

    return options;
}

int main(int argc, char *argv[]) {
    Options options;

    try {
        options = parse_arguments(argc, argv);
    }
    catch (const std::exception &e) {
        std::cerr << "Error parsing arguments: " << e.what() << std::endl;
        help(argv[0]);
        return 1;
    }

    try {
        EventSleeper sleeper(*options.delay_event,
                             options.pid,
                             false,
                             options.exclude_kernel,
                             options.cpus);
        sleeper.start(*options.delay);
        sleeper.wait(std::nullopt);
    }
    catch (const std::exception &e) {
        std::cerr << "Error: " << e.what() << std::endl;
        return 1;
    }

    return 0;
}