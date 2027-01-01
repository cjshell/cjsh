/*
  dash_ulimit.cpp

  This file is part of cjsh, CJ's Shell

  MIT License

  Copyright (c) 2026 Caden Finley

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

#include "dash_builtins.h"

#include <sys/resource.h>

#include <cerrno>
#include <cstddef>
#include <cstring>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

#include "builtin.h"
#include "builtin_option_parser.h"
#include "error_out.h"
#include "shell_env.h"

namespace {

struct Limit {
    char option;
    int resource;
    rlim_t unit;
    std::string_view label;
};

constexpr Limit limits[] = {
    {'t', RLIMIT_CPU, 1, "time(seconds)"},
    {'f', RLIMIT_FSIZE, 512, "file(blocks)"},
    {'d', RLIMIT_DATA, 1024, "data(kbytes)"},
    {'s', RLIMIT_STACK, 1024, "stack(kbytes)"},
    {'c', RLIMIT_CORE, 512, "coredump(blocks)"},
#ifdef RLIMIT_RSS
    {'m', RLIMIT_RSS, 1024, "memory(kbytes)"},
#endif
#ifdef RLIMIT_MEMLOCK
    {'l', RLIMIT_MEMLOCK, 1024, "locked memory(kbytes)"},
#endif
#ifdef RLIMIT_NPROC
    {'p', RLIMIT_NPROC, 1, "process"},
#endif
    {'n', RLIMIT_NOFILE, 1, "nofiles"},
#ifdef RLIMIT_AS
    {'v', RLIMIT_AS, 1024, "vmemory(kbytes)"},
#endif
#ifdef RLIMIT_LOCKS
    {'w', RLIMIT_LOCKS, 1, "locks"},
#endif
#ifdef RLIMIT_RTPRIO
    {'r', RLIMIT_RTPRIO, 1, "rtprio"},
#endif
};

int limit_error(const std::string& message) {
    print_error({ErrorType::RUNTIME_ERROR, "ulimit", message, {}});
    return 2;
}

int apply_limit(const Limit& limit, char mode, bool all, const std::string* operand) {
    struct rlimit current{};
    if (getrlimit(limit.resource, &current) != 0) {
        return limit_error(std::string("error getting limit (") + std::strerror(errno) + ")");
    }
    if (!operand) {
        if (all) {
            std::cout << limit.label;
            if (limit.label.size() < 20) {
                std::cout << std::string(20 - limit.label.size(), ' ');
            }
            std::cout << ' ';
        }
        const rlim_t value = mode == 'H' ? current.rlim_max : current.rlim_cur;
        if (value == RLIM_INFINITY) {
            std::cout << "unlimited\n";
        } else {
            std::cout << value / limit.unit << '\n';
        }
        return 0;
    }

    rlim_t value = 0;
    if (*operand == "unlimited") {
        value = RLIM_INFINITY;
    } else {
        for (const char ch : *operand) {
            if (ch < '0' || ch > '9') {
                return limit_error("bad number");
            }
            value = value * 10 + (ch - '0');
        }
        value *= limit.unit;
    }
    if (mode != 'H') {
        current.rlim_cur = value;
    }
    if (mode != 'S') {
        current.rlim_max = value;
    }
    // Reject conflicting limits before a host can clamp the soft limit.
    const bool conflict = current.rlim_cur > current.rlim_max;
    if (conflict || setrlimit(limit.resource, &current) != 0) {
        return limit_error(std::string("error setting limit (") +
                           std::strerror(conflict ? EINVAL : errno) + ")");
    }
    if (limit.resource == RLIMIT_STACK) {
        cjsh_env::refresh_stack_budget();
    }
    return 0;
}

}  // namespace

int dash_ulimit(Built_ins&, const std::vector<std::string>& args) {
    bool all = false;
    char mode = 0;
    char selector = 'f';
    const auto option = [&](char flag) {
        if (flag == 'a') {
            all = true;
        } else if (flag == 'H' || flag == 'S') {
            mode = flag;
        } else {
            for (const auto& limit : limits) {
                if (limit.option == flag) {
                    selector = flag;
                    return true;
                }
            }
            return false;
        }
        return true;
    };
    size_t first = 1;
    if (!builtin_parse_short_options(args, first, "ulimit", option)) {
        return 2;
    }
    if (first + (all ? 0 : 1) < args.size()) {
        return limit_error("too many arguments");
    }
    const auto* operand = first < args.size() ? &args[first] : nullptr;
    for (const auto& limit : limits) {
        if (all || limit.option == selector) {
            if (const int status = apply_limit(limit, mode, all, operand)) {
                return status;
            }
        }
    }
    return 0;
}
