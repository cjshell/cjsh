/*
  shell_hooks.cpp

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

#include "shell.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "interpreter.h"
#include "interpreter_error.h"
#include "pipeline_status_utils.h"
#include "shell_dialect.h"
#include "shell_env.h"

// keep native hook registration and dispatch separate from signal traps and exit
// handlers. callers choose when a hook type applies; this layer preserves command
// status while invoking the registered entries in order.
namespace {

constexpr size_t to_index(HookType type) {
    return static_cast<size_t>(type);
}

constexpr std::array<HookTypeDescriptor, static_cast<size_t>(HookType::Count)>
    kHookTypeDescriptors = {{{HookType::Precmd, "precmd"},
                             {HookType::Preexec, "preexec"},
                             {HookType::Chpwd, "chpwd"},
                             {HookType::Idle, "idle"}}};

}  // namespace

const std::array<HookTypeDescriptor, static_cast<size_t>(HookType::Count)>&
get_hook_type_descriptors() {
    return kHookTypeDescriptors;
}

std::optional<HookType> parse_hook_type(const std::string& name) {
    for (const auto& descriptor : kHookTypeDescriptors) {
        if (name == descriptor.name) {
            return descriptor.type;
        }
    }
    return std::nullopt;
}

// preserve registration order and ignore duplicate entries within a hook type.
// names are resolved at dispatch time, so registration need not follow definition.
void Shell::register_hook(HookType hook_type, const std::string& function_name) {
    if (function_name.empty()) {
        return;
    }

    auto& hook_list = hooks[to_index(hook_type)];

    const auto existing =
        std::find_if(hook_list.begin(), hook_list.end(),
                     [&](const HookEntry& entry) { return entry.target == function_name; });
    if (existing == hook_list.end()) {
        hook_list.push_back({function_name, config::sticky_dialect_for_definitions()});
    }
}

void Shell::unregister_hook(HookType hook_type, const std::string& function_name) {
    auto& hook_list = hooks[to_index(hook_type)];
    (void)hook_list.erase(
        std::remove_if(hook_list.begin(), hook_list.end(),
                       [&](const HookEntry& entry) { return entry.target == function_name; }),
        hook_list.end());
}

// return a snapshot for callers inspecting hooks, not a mutable registration list.
std::vector<std::string> Shell::get_hooks(HookType hook_type) const {
    const auto& hook_list = hooks[to_index(hook_type)];
    std::vector<std::string> names;
    names.reserve(hook_list.size());
    for (const auto& entry : hook_list) {
        names.push_back(entry.target);
    }
    return names;
}

void Shell::clear_hooks(HookType hook_type) {
    hooks[to_index(hook_type)].clear();
}

int Shell::execute_dialect_hooks(const std::string& event,
                                 const std::vector<std::string>& arguments) {
    const auto* suffix = config::active_profile().hooks.array_suffix;
    if (!interpreter) {
        return 0;
    }
    const pipeline_status_utils::ScopedStatus saved_status;
    int result = 0;
    // As in Zsh, an error in one callback skips the later callbacks of the event. An error from
    // before the event does not.
    bool callback_failed = false;
    const auto invoke = [&](const std::string& name) {
        if (callback_failed || !interpreter->has_function(name)) {
            return;
        }
        saved_status.restore();
        std::vector<std::string> args{name};
        args.insert(args.end(), arguments.begin(), arguments.end());
        const int status = interpreter->invoke_function(args);
        callback_failed = interpreter->line_stopped();
        if (result == 0) {
            result = status;
        }
    };
    invoke(event);
    // The direct hook can change the array. Later callbacks use the same snapshot.
    const auto& variables = interpreter->get_variable_manager();
    if (!suffix) {
        return result;
    }
    const auto array = event + suffix;
    if (variables.is_indexed_array(array)) {
        for (const auto& entry : variables.get_array_entries(array)) {
            invoke(entry.second);
        }
    }
    return result;
}

// hook return values must not replace the command status seen by the next hook
// or prompt. other shell side effects, including exit requests, are not rolled back.
void Shell::execute_hooks(HookType hook_type, const std::vector<std::string>& arguments) {
    // a hook may add or remove hooks, so iterate over a copy.
    auto hook_list = hooks[to_index(hook_type)];
    if (config::active_profile().hooks.array_suffix && hook_type != HookType::Idle) {
        (void)execute_dialect_hooks(kHookTypeDescriptors[to_index(hook_type)].name, arguments);
    }
    if (hook_list.empty()) {
        return;
    }
    if (cjsh_env::stack_nearly_exhausted()) {
        throw InterpreterError("hook: maximum nesting depth exceeded",
                               InterpreterError::Kind::Nesting);
    }

    pipeline_status_utils::ScopedStatus saved_status;
    for (const auto& entry : hook_list) {
        saved_status.restore();
        // defined functions receive event arguments as distinct words. otherwise
        // evaluate the registered text as shell code without appending arguments.
        if (interpreter != nullptr && interpreter->has_function(entry.target)) {
            std::optional<config::ScopedDialect> dialect_scope;
            if (!interpreter->has_sticky_function_dialect(entry.target)) {
                if (entry.sticky_dialect) {
                    dialect_scope.emplace(entry.sticky_dialect, true);
                } else if (config::in_scoped_dialect()) {
                    dialect_scope.emplace(config::ScopedDialect::kSession);
                }
            }
            std::vector<std::string> hook_arguments;
            hook_arguments.reserve(arguments.size() + 1);
            hook_arguments.push_back(entry.target);
            hook_arguments.insert(hook_arguments.end(), arguments.begin(), arguments.end());
            try {
                (void)interpreter->invoke_function(hook_arguments);
            } catch (const std::runtime_error& error) {
                (void)interpreter->handle_runtime_exception(error);
            }
        } else {
            std::optional<config::ScopedDialect> dialect_scope;
            if (entry.sticky_dialect) {
                dialect_scope.emplace(entry.sticky_dialect, true);
            } else if (config::in_scoped_dialect()) {
                dialect_scope.emplace(config::ScopedDialect::kSession);
            }
            (void)execute(entry.target);
        }
        const bool exits = cjsh_env::exit_requested();
        if (exits || (interpreter != nullptr && interpreter->line_stopped())) {
            // A failed chpwd hook also fails the cd command that started it. The other hooks run
            // between commands, so the status of the previous command stays.
            if (exits || hook_type == HookType::Chpwd) {
                saved_status.dismiss();
            }
            break;
        }
    }
}
