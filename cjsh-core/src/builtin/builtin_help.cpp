/*
  builtin_help.cpp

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

#include "builtin_help.h"

#include <cstddef>
#include <initializer_list>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "shell_dialect.h"
#include "shell_env.h"

namespace {

bool help_builtin_request_active = false;
bool help_option_handled = false;

// Return true if --help comes where the builtin reads its next option.
bool help_follows_options(const std::vector<std::string>& args, std::string_view options) {
    const bool plus = !options.empty() && options.front() == '+';
    if (plus) {
        options.remove_prefix(1);
    }
    for (size_t i = 1; i < args.size(); ++i) {
        const std::string_view arg = args[i];
        if (arg == "--help") {
            return true;
        }
        if (arg.size() < 2 || arg == "--") {
            return false;
        }
        const bool is_option = arg[0] == '-' || (plus && arg[0] == '+');
        if (!is_option) {
            return false;
        }
        for (size_t j = 1; j < arg.size(); ++j) {
            const size_t option = options.find(arg[j]);
            if (option == std::string_view::npos || arg[j] == ':' || arg[j] == ';') {
                return false;
            }
            const char value = option + 1 < options.size() ? options[option + 1] : '\0';
            if (value != ':' && value != ';') {
                continue;
            }
            const bool separate = j + 1 == arg.size();
            if (separate && (value == ':' || (i + 1 < args.size() && args[i + 1][0] != '-'))) {
                ++i;
            }
            break;
        }
    }
    return false;
}

bool is_help_requested(const std::vector<std::string>& args, BuiltinHelpScanMode scan_mode) {
    if (args.size() <= 1) {
        return false;
    }

    auto is_help_flag = [](const std::string& flag) { return flag == "--help"; };
    if (scan_mode == BuiltinHelpScanMode::FirstArgument) {
        return is_help_flag(args[1]);
    }

    for (size_t i = 1; i < args.size(); ++i) {
        if (args[i] == "--") {
            break;
        }
        if (is_help_flag(args[i])) {
            return true;
        }
    }

    return false;
}

template <typename Lines>
void print_help_lines(const Lines& help_lines) {
    for (const auto& line : help_lines) {
        std::cout << line << '\n';
    }
}

template <typename Lines>
bool handle_help(const std::vector<std::string>& args, const Lines& help_lines,
                 BuiltinHelpScanMode scan_mode, bool startup_guard) {
    const auto help_options = config::active_profile().help_options;
    if (!startup_guard && !help_builtin_request_active && help_options != nullptr) {
        const auto options = help_options(args.empty() ? std::string_view{} : args[0]);
        if (!options || !help_follows_options(args, *options)) {
            return false;
        }
        print_help_lines(help_lines);
        help_option_handled = true;
        return true;
    }
    if (!startup_guard && !help_builtin_request_active &&
        !config::dialect_policy().builtin.intercept_builtin_help) {
        return false;
    }
    if (!is_help_requested(args, scan_mode)) {
        return false;
    }

    if (!startup_guard || !cjsh_env::startup_active()) {
        print_help_lines(help_lines);
    }
    return true;
}

}  // namespace

bool builtin_handle_help(const std::vector<std::string>& args,
                         const std::vector<std::string>& help_lines,
                         BuiltinHelpScanMode scan_mode) {
    return handle_help(args, help_lines, scan_mode, false);
}

bool builtin_handle_help(const std::vector<std::string>& args,
                         std::initializer_list<std::string_view> help_lines,
                         BuiltinHelpScanMode scan_mode) {
    return handle_help(args, help_lines, scan_mode, false);
}

bool builtin_handle_help_with_startup_guard(const std::vector<std::string>& args,
                                            const std::vector<std::string>& help_lines,
                                            BuiltinHelpScanMode scan_mode) {
    return handle_help(args, help_lines, scan_mode, true);
}

bool builtin_handle_help_with_startup_guard(const std::vector<std::string>& args,
                                            std::initializer_list<std::string_view> help_lines,
                                            BuiltinHelpScanMode scan_mode) {
    return handle_help(args, help_lines, scan_mode, true);
}

int builtin_help_status(int status) {
    return std::exchange(help_option_handled, false) ? 2 : status;
}

ScopedBuiltinHelpRequest::ScopedBuiltinHelpRequest() : previous(help_builtin_request_active) {
    help_builtin_request_active = true;
}

ScopedBuiltinHelpRequest::~ScopedBuiltinHelpRequest() {
    help_builtin_request_active = previous;
}
