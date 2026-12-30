/*
  shell_parameters.cpp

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

#include <unistd.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "builtin.h"
#include "dialect_array_writer.h"
#include "dialect_profile.h"
#include "interpreter.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"
#include "variable_manager.h"

const std::vector<std::string_view>& VariableManager::dynamic_names() {
    static const std::vector<std::string_view> names = {
        "BASHOPTS", "BASHPID",       "BASH_COMMAND", "BASH_LINENO", "BASH_SOURCE", "BASH_SUBSHELL",
        "DIRSTACK", "EPOCHREALTIME", "EPOCHSECONDS", "FUNCNAME",    "HISTCMD",     "LINENO",
        "RANDOM",   "SECONDS",       "SHELLOPTS",    "SRANDOM"};
    return names;
}

namespace {

bool dynamic(std::string_view name) {
    return name == "BASHPID" || name == "BASH_SUBSHELL" || name == "SHELLOPTS" ||
           name == "BASHOPTS" || name == "BASH_COMMAND" || name == "BASH_VERSINFO" ||
           name == "SRANDOM" || name == "EPOCHSECONDS" || name == "EPOCHREALTIME" ||
           name == "DIRSTACK" || name == "HOSTTYPE";
}

bool assignable(std::string_view name) {
    return name == "BASH_SUBSHELL" || name == "SRANDOM" || name == "BASH_COMMAND";
}

bool has_scalar(const VariableManager&, std::string_view name) {
    return name == "EPOCHSECONDS" || name == "EPOCHREALTIME" || name == "BASHPID" ||
           name == "SHELLOPTS" || name == "BASHOPTS";
}

bool has_array(const VariableManager&, std::string_view name) {
    return name == "DIRSTACK" || name == "FUNCNAME" || name == "BASH_SOURCE" ||
           name == "BASH_LINENO" || name == "BASH_VERSINFO";
}

bool requires_elements(std::string_view name) {
    return name != "BASH_VERSINFO" && name != "DIRSTACK";
}

std::string read_scalar(const VariableManager& variables, std::string_view name) {
    if (name == "BASHPID") {
        return std::to_string(getpid());
    }
    if (name == "BASH_SUBSHELL") {
        return std::to_string(variables.subshell_level());
    }
    if (name == "BASH_COMMAND") {
        return variables.command_text();
    }
    if (name == "SRANDOM") {
        return std::to_string(std::random_device{}());
    }
    if (name == "EPOCHSECONDS") {
        const auto secs = std::chrono::duration_cast<std::chrono::seconds>(
                              std::chrono::system_clock::now().time_since_epoch())
                              .count();
        return std::to_string(secs);
    }
    if (name == "EPOCHREALTIME") {
        const auto usecs = std::chrono::duration_cast<std::chrono::microseconds>(
                               std::chrono::system_clock::now().time_since_epoch())
                               .count();
        const long long secs = usecs / 1'000'000LL;
        const long long rem = std::abs(usecs % 1'000'000LL);
        char buf[64];
        (void)std::snprintf(buf, sizeof(buf), "%lld.%06lld", secs, rem);
        return std::string(buf);
    }
    if (name == "SHELLOPTS" || name == "BASHOPTS") {
        const bool want_shopt = (name == "BASHOPTS");
        std::vector<std::string> enabled;
        if (shell != nullptr) {
            for (const auto& desc : get_shell_option_descriptors()) {
                if (desc.shopt != want_shopt || !desc.available()) {
                    continue;
                }
                if (shell->get_shell_option(desc.option)) {
                    enabled.emplace_back(desc.name);
                }
            }
            if (!want_shopt && config::is_posix_mode()) {
                enabled.emplace_back("posix");
            }
        }
        std::sort(enabled.begin(), enabled.end());
        std::string joined;
        for (size_t i = 0; i < enabled.size(); ++i) {
            if (i > 0) {
                joined.push_back(':');
            }
            joined += enabled[i];
        }
        return joined;
    }
    return {};
}

std::vector<std::string> read_array(const VariableManager& variables, std::string_view name) {
    if (name == "BASH_VERSINFO") {
        std::string machtype = variables.get_global_scalar_value("MACHTYPE");
        if (machtype.empty()) {
            machtype = "unknown";
        }
        return {"5", "3", "0", "1", "release", std::move(machtype)};
    }
    if (name == "DIRSTACK") {
        std::vector<std::string> result;
        if (shell != nullptr && shell->get_builtins() != nullptr) {
            result.push_back(shell->get_builtins()->get_current_directory());
            const auto& stack = shell->get_directory_stack();
            result.insert(result.end(), stack.rbegin(), stack.rend());
        }
        return result;
    }
    if (shell != nullptr && shell->get_interpreter() != nullptr) {
        const auto& stack = shell->get_interpreter()->get_call_stack();
        std::vector<std::string> result;
        result.reserve(stack.size());
        for (size_t i = stack.size(); i > 0; --i) {
            const auto& frame = stack[i - 1];
            if (name == "FUNCNAME") {
                result.push_back(frame.funcname);
            } else if (name == "BASH_SOURCE") {
                result.push_back(frame.source);
            } else if (name == "BASH_LINENO") {
                result.push_back(std::to_string(frame.call_line));
            }
        }
        return result;
    }
    return {};
}

bool assign_directory(std::string_view, const std::vector<std::string>& entries,
                      std::optional<long long> index, const std::string& value, bool) {
    // Only cd changes entry zero.
    if (index && *index > 0 && *index < static_cast<long long>(entries.size())) {
        auto& stack = shell->get_directory_stack();
        stack[stack.size() - static_cast<size_t>(*index)] = value;
    }
    return true;
}

const DialectArrayWriter* array_writer(std::string_view name) {
    static constexpr DialectArrayWriter writer{nullptr, assign_directory};
    return name == "DIRSTACK" ? &writer : nullptr;
}

}  // namespace

bool config::readonly_shell_parameter(std::string_view name) {
    return name == "SHELLOPTS" || name == "BASHOPTS" || name == "BASH_VERSINFO";
}

constexpr config::DialectParameters config::shell_parameters{
    dynamic,    has_scalar,        read_scalar, has_array,      read_array,
    assignable, requires_elements, nullptr,     "BASH_COMMAND", "BASH_SUBSHELL",
    {},         array_writer,      true};
