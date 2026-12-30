/*
  zsh_dynamic_parameters.cpp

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

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>
#include "dialect/modules/zsh/zsh_dialect.h"

#include "builtin.h"
#include "dialect_array_writer.h"
#include "dialect_profile.h"
#include "exec.h"
#include "flags.h"
#include "pipeline_status_utils.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"
#include "string_utils.h"
#include "variable_manager.h"

namespace {

bool dynamic(std::string_view name) {
    return name == "ZSH_SUBSHELL" || name == "GID" || name == "EGID";
}

bool omit_declaration(std::string_view name) {
    return name == "ZSH_SUBSHELL" || name == "HISTCMD" || name == "LINENO" || name == "ARGC" ||
           name == "status";
}

bool has_scalar(const VariableManager& variables, std::string_view name) {
    if (name == "EPOCHSECONDS" || name == "EPOCHREALTIME") {
        return shell && config::active_profile().modules &&
               shell->dialect_modules().provides_time(name) &&
               !variables.is_local_variable(std::string(name));
    }
    return (name == "ZSH_SUBSHELL" || name == "ARGC" || name == "status" ||
            name == "ZSH_EVAL_CONTEXT") &&
           !variables.hides_special_parameter(name);
}

bool has_array(const VariableManager& variables, std::string_view name) {
    const auto& profile = config::active_profile();
    if (name == "epochtime") {
        return shell && profile.modules && shell->dialect_modules().provides_time(name) &&
               !variables.is_local_variable("epochtime");
    }
    if (name == "argv") {
        return variables.is_local_variable("argv") ? !variables.is_declared_unset("argv")
                                                   : !variables.dynamic_parameter_unset("argv");
    }
    if (name == "pipestatus" || name == "zsh_eval_context") {
        return true;
    }
    if (!shell || !profile.modules ||
        (!config::is_command_trace_array(name) && !(name == "keymaps" && profile.editor) &&
         !(name == "historywords" && profile.history) && name != "dirstack") ||
        variables.is_local_variable(std::string(name))) {
        return false;
    }
    const auto kind = shell->dialect_modules().parameter(name);
    return kind == DialectModules::Parameter::Array ||
           kind == DialectModules::Parameter::ReadonlyArray;
}

std::vector<std::string> read_array(const VariableManager&, std::string_view name) {
    if (name == "epochtime") {
        const auto elapsed = std::chrono::system_clock::now().time_since_epoch();
        const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(elapsed);
        const auto fraction =
            std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed - seconds);
        return {std::to_string(seconds.count()), std::to_string(fraction.count())};
    }
    if (name == "pipestatus") {
        std::vector<std::string> result;
        if (shell && shell->executor) {
            for (const int status : shell->executor->get_last_pipeline_statuses()) {
                result.push_back(std::to_string(status));
            }
        }
        if (result.empty()) {
            result.push_back(std::to_string(pipeline_status_utils::last_status()));
        }
        return result;
    }
    if (name == "argv") {
        return flags::get_positional_parameters();
    }
    if (name == "keymaps") {
        return shell->dialect_editor().keymap_names();
    }
    if (name == "dirstack") {
        const auto& stack = shell->get_directory_stack();
        return {stack.rbegin(), stack.rend()};
    }
    if (name == "historywords") {
        return shell->dialect_history().words();
    }
    if (config::is_command_trace_array(name)) {
        std::vector<std::string> result;
        const auto& frames = shell->dialect_state.evaluations();
        for (auto it = frames.rbegin(); it != frames.rend(); ++it) {
            if (it->name.empty()) {
                continue;
            }
            if (name == "funcstack") {
                result.push_back(it->name);
            } else if (name == "functrace") {
                result.push_back(it->caller.text());
            } else if (name == "funcfiletrace") {
                result.push_back(it->call_file.text());
            } else {
                result.push_back(it->source.text());
            }
        }
        return result;
    }
    if (name == "zsh_eval_context") {
        std::vector<std::string> result{config::execute_command ? "cmdarg" : "toplevel"};
        for (const auto& frame : shell->dialect_state.evaluations()) {
            result.emplace_back(frame.context);
        }
        return result;
    }
    return {};
}

std::string read_scalar(const VariableManager& variables, std::string_view name) {
    if (name == "ARGC") {
        return std::to_string(flags::get_positional_parameter_count());
    }
    if (name == "status") {
        return std::to_string(pipeline_status_utils::last_status());
    }
    if (name == "ZSH_EVAL_CONTEXT") {
        return string_utils::join_strings(read_array(variables, "zsh_eval_context"), ":");
    }
    if (name == "ZSH_SUBSHELL") {
        return std::to_string(variables.subshell_level());
    }
    if (name == "EPOCHSECONDS") {
        const auto secs = std::chrono::duration_cast<std::chrono::seconds>(
                              std::chrono::system_clock::now().time_since_epoch())
                              .count();
        return std::to_string(secs);
    }
    char output[64];
    const auto elapsed = std::chrono::system_clock::now().time_since_epoch();
    (void)std::snprintf(output, sizeof(output), "%.10f",
                        std::chrono::duration<double>(elapsed).count());
    return std::string(output);
}

bool assign_directories(std::string_view,
                        const std::vector<VariableManager::ArrayElement>& elements, bool append) {
    auto& stack = shell->get_directory_stack();
    if (!append) {
        stack.clear();
    }
    std::vector<std::string> added;
    added.reserve(elements.size());
    for (auto it = elements.rbegin(); it != elements.rend(); ++it) {
        added.push_back(it->value);
    }
    stack.insert(stack.begin(), added.begin(), added.end());
    return true;
}

bool unset_directories(std::string_view name) {
    shell->dialect_modules().hide_parameter(name);
    return true;
}

const DialectArrayWriter* array_writer(std::string_view name) {
    static constexpr DialectArrayWriter writer{assign_directories, nullptr, unset_directories};
    return name == "dirstack" ? &writer : nullptr;
}

}  // namespace

bool config::readonly_zsh_parameter(std::string_view name) {
    return name == "GID" || name == "EGID" || name == "ZSH_SUBSHELL" || name == "status" ||
           name == "ARGC" || name == "HISTCMD" || name == "zsh_eval_context" ||
           name == "ZSH_EVAL_CONTEXT" ||
           (active_profile().modules && is_readonly_zsh_module_parameter(name));
}

constexpr config::DialectParameters config::zsh_parameters{
    dynamic,
    has_scalar,
    read_scalar,
    has_array,
    read_array,
    nullptr,
    nullptr,
    omit_declaration,
    nullptr,
    nullptr,
    {"argv", "ARGC", "status", "zsh_eval_context", "ZSH_EVAL_CONTEXT", "ZSH_VERSION"},
    array_writer};
