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

// Return the index of --help if it comes where the builtin reads its next option. Otherwise,
// return 0.
size_t find_help_option(const std::vector<std::string>& args) {
    const auto help_options = config::active_profile().help_options;
    if (help_options == nullptr || args.size() < 2) {
        return 0;
    }
    const auto accepted = help_options(args[0]);
    if (!accepted) {
        return 0;
    }
    std::string_view options = *accepted;
    const bool plus = !options.empty() && options.front() == '+';
    if (plus) {
        options.remove_prefix(1);
    }
    for (size_t i = 1; i < args.size(); ++i) {
        const std::string_view arg = args[i];
        if (arg == "--help") {
            return i;
        }
        if (arg.size() < 2 || arg == "--") {
            return 0;
        }
        const bool is_option = arg[0] == '-' || (plus && arg[0] == '+');
        if (!is_option) {
            return 0;
        }
        for (size_t j = 1; j < arg.size(); ++j) {
            const size_t option = options.find(arg[j]);
            if (option == std::string_view::npos || arg[j] == ':' || arg[j] == ';') {
                return 0;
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
    return 0;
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
    if (!startup_guard && !help_builtin_request_active &&
        config::active_profile().help_options != nullptr) {
        if (find_help_option(args) == 0) {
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

std::vector<std::string> builtin_options_before_help(const std::vector<std::string>& args) {
    const size_t help = find_help_option(args);
    return help > 1 ? std::vector<std::string>(args.begin(),
                                               args.begin() + static_cast<std::ptrdiff_t>(help))
                    : std::vector<std::string>{};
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
