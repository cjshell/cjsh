/*
  dash_kill.cpp

  This file is part of cjsh, CJ's Shell

  MIT License

  Copyright (c) 2027 Caden Finley

  Permission is hereby granted, free of charge, to any person obtaining a copy
  of this software and associated documentation files (the "Software"), to deal
  in the Software without restriction, including without limitation the rights
  to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
  copies of the Software, and to permit persons to whom the Software is
  furnished to do so, subject to the following conditions:

  The above copyright notice and this permission notice shall be included in all
  copies or substantial portions of the Software.

  THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
  IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
  FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
  AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
  LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
  OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
  SOFTWARE.
*/

#include "dash_signals.h"

#include <array>
#include <csignal>
#include <cstddef>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "dash_builtins.h"
#include "error_out.h"
#include "job_control.h"
#include "job_control_commands.h"
#include "numeric_utils.h"
#include "signal_handler.h"
#include "string_utils.h"

std::string dash_signal_name(int number) {
    if (number == 0) {
        return "EXIT";
    }
#ifdef SIGSTKFLT
    if (number == SIGSTKFLT) {
        return std::to_string(number);
    }
#endif
#if defined(SIGRTMIN) && defined(SIGRTMAX)
    if (number >= SIGRTMIN && number <= SIGRTMAX) {
        const int from_min = number - SIGRTMIN;
        const int from_max = SIGRTMAX - number;
        if (from_min <= from_max) {
            return from_min == 0 ? "RTMIN" : "RTMIN+" + std::to_string(from_min);
        }
        return from_max == 0 ? "RTMAX" : "RTMAX-" + std::to_string(from_max);
    }
#endif
    return SignalHandler::signal_to_name(number, true);
}

std::optional<int> dash_signal_number(std::string_view name) {
    if (name.empty()) {
        return std::nullopt;
    }
    if (name.front() >= '0' && name.front() <= '9') {
        int number = 0;
        if (numeric_utils::parse_int_in_range(name, 0, NSIG - 1, number)) {
            return number;
        }
        return std::nullopt;
    }
    // Only the names that trap prints are valid. This also selects the real-time spelling.
    static const auto names = [] {
        std::array<std::string, NSIG> result;
        for (int i = 0; i < NSIG; ++i) {
            result[static_cast<size_t>(i)] = dash_signal_name(i);
        }
        return result;
    }();
    const auto upper = string_utils::to_upper_copy(std::string(name));
    for (size_t i = 0; i < names.size(); ++i) {
        if (upper == names[i]) {
            return static_cast<int>(i);
        }
    }
    return std::nullopt;
}

namespace {

int error(const std::string& message) {
    print_error({ErrorType::INVALID_ARGUMENT, "kill", message, {}});
    return 2;
}

int usage() {
    return error(
        "Usage: kill [-s sigspec | -signum | -sigspec] [pid | job]... or\n"
        "kill -l [exitstatus]");
}

std::optional<int> kill_signal(std::string_view name) {
    const auto number = dash_signal_number(name);
    // Only trap accepts EXIT. Both commands accept zero.
    if (number == 0 && name.front() != '0') {
        return std::nullopt;
    }
    return number;
}

int list_signal(const std::string& argument) {
    int number = 0;
    if (!dash_nonnegative_number(argument, number)) {
        return error("Illegal number: " + argument);
    }
    if (number >= 128) {
        number -= 128;
    }
    if (number == 0 || number >= NSIG) {
        return error("invalid signal number or exit status: " + argument);
    }
    std::cout << dash_signal_name(number) << '\n';
    return 0;
}

int send_signal(int signal, const std::string& target) {
    if (!target.empty() && target.front() == '%') {
        return send_kill_target(signal, target, true);
    }
    const bool group = !target.empty() && target.front() == '-';
    std::string_view operand = target;
    if (group) {
        operand.remove_prefix(1);
    }
    int pid = 0;
    if (!dash_nonnegative_number(operand, pid)) {
        return error("Illegal number: " + std::string(operand));
    }
    return send_kill_target(signal, std::to_string(group ? -pid : pid));
}

}  // namespace

int dash_kill(Built_ins&, const std::vector<std::string>& args) {
    size_t first = 1;
    bool list = false;
    std::optional<int> signal;
    // A leading signal name ends option parsing, even before a double dash.
    if (first < args.size() && args[first].size() > 1 && args[first].front() == '-') {
        signal = kill_signal(std::string_view(args[first]).substr(1));
    }
    if (signal) {
        ++first;
    } else {
        // Validate each -s argument before reading later options.
        while (first < args.size() && args[first].size() > 1 && args[first].front() == '-') {
            std::string_view options = args[first++];
            if (options == "--") {
                break;
            }
            options.remove_prefix(1);
            while (!options.empty()) {
                const char option = options.front();
                options.remove_prefix(1);
                if (option == 'l') {
                    list = true;
                    continue;
                }
                if (option != 's') {
                    return error(std::string("Illegal option -") + option);
                }
                if (options.empty()) {
                    if (first == args.size()) {
                        return error("No arg for -s option");
                    }
                    options = args[first++];
                }
                signal = kill_signal(options);
                if (!signal) {
                    return error("invalid signal number or name: " + std::string(options));
                }
                break;
            }
        }
    }
    if (list) {
        if (first != args.size()) {
            return signal ? usage() : list_signal(args[first]);
        }
        std::cout << "0\n";
        for (int i = 1; i < NSIG; ++i) {
            std::cout << dash_signal_name(i) << '\n';
        }
        return 0;
    }
    if (first == args.size()) {
        return usage();
    }

    JobManager::instance().update_job_statuses();
    int status = 0;
    for (; first < args.size(); ++first) {
        const int result = send_signal(signal.value_or(SIGTERM), args[first]);
        if (result == 2) {
            return result;
        }
        if (result != 0) {
            status = result;
        }
    }
    return status;
}
