/*
  dash_directory.cpp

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

#include "dash_builtins.h"

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "builtin.h"
#include "builtin_option_parser.h"
#include "cd_command.h"
#include "error_out.h"
#include "interpreter.h"
#include "readonly_command.h"
#include "shell.h"
#include "shell_env.h"

namespace {

bool directory_options(const std::vector<std::string>& args, size_t& first, bool& logical) {
    return builtin_parse_short_options(args, first, args.front(), [&](char option) {
        logical = option == 'L';
        return logical || option == 'P';
    });
}

std::string logical_target(std::string current, const std::filesystem::path& target) {
    // Dash normalizes only the operand. An inherited PWD can include dots and repeated slashes.
    auto normalized = normalize_logical_directory(target);
    if (target.is_absolute()) {
        return normalized;
    }
    const size_t root = current.rfind("//", 0) == 0 ? 2 : 1;
    if (current.size() > root && current.back() == '/') {
        current.pop_back();
    }
    std::string_view suffix = normalized;
    while (suffix == ".." || suffix.substr(0, 3) == "../") {
        current.resize(std::max(root, current.rfind('/')));
        suffix.remove_prefix(suffix.size() == 2 ? 2 : 3);
    }
    if (!suffix.empty() && suffix != ".") {
        if (current.size() > root) {
            current += '/';
        }
        current += suffix;
    }
    return current;
}

bool export_directory(Built_ins& state, const std::string& command, const std::string& name,
                      const std::string& value) {
    if (!readonly_manager_can_assign(name, command)) {
        return false;
    }
    auto* owner = state.owner_shell();
    auto* interpreter = owner->get_interpreter();
    if (interpreter->is_local_variable(name)) {
        interpreter->mark_local_as_exported(name);
    } else {
        cjsh_env::mark_exported(name);
    }
    return cjsh_env::set_shell_or_local_variable_value(owner, name, value);
}

void report_getcwd_error(const std::string& command, const std::error_code& error) {
    if (error) {
        print_error({ErrorType::RUNTIME_ERROR, command, "getcwd() failed: " + error.message(), {}});
    }
}

}  // namespace

int dash_cd(Built_ins& state, const std::vector<std::string>& args) {
    size_t first = 1;
    bool logical = true;
    if (!directory_options(args, first, logical)) {
        return 2;
    }
    const bool previous = first < args.size() && args[first] == "-";
    std::string directory;
    if (first == args.size() || previous) {
        directory = cjsh_env::get_shell_variable_value(previous ? "OLDPWD" : "HOME");
    } else {
        directory = args[first];
    }

    // Dash searches CDPATH before it replaces an empty operand with ".".
    auto target = find_cdpath_target(directory, ".", true);
    const bool print = previous || !target.empty();
    if (directory.empty()) {
        directory = ".";
    }
    if (target.empty()) {
        target = directory;
    }
    const auto current = state.get_current_directory();
    if (current.empty() && target.is_relative()) {
        logical = false;
    }
    if (logical) {
        target = logical_target(current, target);
    }

    std::string next;
    std::error_code error;
    if (!enter_directory(target, logical, next, error)) {
        print_error({ErrorType::RUNTIME_ERROR, args.front(), "can't cd to " + directory, {}});
        return 2;
    }

    // A readonly variable stops subsequent updates. The process has already changed directory.
    if (!export_directory(state, args.front(), "OLDPWD", current)) {
        return 2;
    }
    report_getcwd_error(args.front(), error);
    state.record_directory_change(next);
    if (!logical) {
        state.physical_directory_cache() = next;
    }
    if (!export_directory(state, args.front(), "PWD", next)) {
        return 2;
    }
    if (print) {
        std::cout << next << '\n';
    }
    return run_directory_hooks(state.owner_shell(), current != next).value_or(0);
}

int dash_pwd(Built_ins& state, const std::vector<std::string>& args) {
    size_t first = 1;
    bool logical = true;
    if (!directory_options(args, first, logical)) {
        return 2;
    }

    const auto current = state.get_current_directory();
    auto& physical = state.physical_directory_cache();
    if (!logical && physical.empty()) {
        // The first physical lookup after a logical change also restores the logical PWD.
        std::error_code error;
        physical = std::filesystem::current_path(error).string();
        report_getcwd_error("pwd", error);
        if (!export_directory(state, "pwd", "PWD", current)) {
            return 2;
        }
    }
    std::cout << (logical ? current : physical) << '\n';
    return 0;
}
