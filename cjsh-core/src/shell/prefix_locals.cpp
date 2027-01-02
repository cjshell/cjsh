/*
  prefix_locals.cpp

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
// Locals that take the place of a prefix variable, as in A=1 f when f runs local A.

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <optional>
#include <string>

#include "interpreter.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"
#include "variable_manager.h"

namespace cjsh_env {

std::optional<std::string> TemporaryEnvAssignmentScope::value_for_local(const std::string& name,
                                                                        bool array) {
    if (active_ == nullptr) {
        return std::nullopt;
    }
    // The prefix of a function call belongs to the scope outside the function.
    const bool own = active_->depth_ + 1 >= function_depth() && active_->find(name) != nullptr;
    if (!active_->restores_exports_ || active_->shell_ == nullptr) {
        return own ? std::optional(env_vars()[name]) : std::nullopt;
    }
    if (array && !own) {
        return std::nullopt;
    }
    const auto& variables = active_->shell_->get_interpreter()->get_variable_manager();
    if (const auto frame = variables.local_frame(name)) {
        // The local of a caller took the place of a prefix variable, so it is still temporary.
        const Backup* backup = find_visible(name, frame);
        return backup != nullptr && !backup->local_was_unset ? variables.local_scalar(name, *frame)
                                                             : std::nullopt;
    }
    for (auto* scope = active_; scope != nullptr; scope = scope->outer_) {
        if (const Backup* backup = scope->find(name)) {
            if (backup->masked || variables.is_indexed_array(name) ||
                variables.is_associative_array(name)) {
                return std::nullopt;
            }
            const auto value = env_vars().find(name);
            return value == env_vars().end() ? std::nullopt : std::optional(value->second);
        }
    }
    return std::nullopt;
}

void TemporaryEnvAssignmentScope::local_unset(const std::string& name, size_t local_frame,
                                              bool exported) {
    for (auto* scope = active_; scope != nullptr; scope = scope->outer_) {
        Backup* backup = scope->reaches(local_frame) ? scope->find(name) : nullptr;
        if (backup == nullptr) {
            continue;
        }
        if (!scope->restores_exports_ || backup->masked ||
            config::hidden_dialect_binding(name) != nullptr) {
            return;
        }
        auto& variables = scope->shell_->get_interpreter()->get_variable_manager();
        if (!variables.has_binding_in_frame(name, local_frame)) {
            // A function that the owner called removed the local. The variable from before the
            // prefix is visible again.
            if (!backup->behind_local) {
                scope->restore(*backup);
                scope->erase(backup);
            }
            return;
        }
        // The name stays local without a value. A local that took the place of the prefix variable
        // keeps the export attribute for its next value.
        const bool temporary = !backup->behind_local && !backup->local_was_unset;
        backup->behind_local = false;
        backup->local_was_unset = true;
        (void)unexport(name, local_frame);
        if (temporary && exported) {
            variables.mark_local_as_exported(name, local_frame);
        }
        return;
    }
}

bool TemporaryEnvAssignmentScope::persist_in_local(const std::string& name,
                                                   const std::string& value) {
    auto& variables = shell_->get_interpreter()->get_variable_manager();
    const auto frame = variables.local_frame(name);
    if (!frame) {
        return false;
    }
    if (variables.is_nameref(name)) {
        // The target belongs to the local reference.
        return variables.is_empty_nameref(name) && variables.set_first_target(name, value);
    }
    const char* old = std::getenv(name.c_str());
    const std::optional<std::string> previous =
        old != nullptr ? std::optional<std::string>(old) : std::nullopt;
    (void)variables.assign_variable(name, value);
    variables.mark_local_as_exported(name);
    variables.refresh_local_export(name, *frame);
    if (!variables.local_scalar(name, *frame)) {
        // Only this command gets the value of an array in its environment.
        exported_arrays_.push_back({name, *frame, previous});
        (void)set_process_env(name.c_str(), value.c_str(), 1);
    }
    variable_changed(name);
    return true;
}

void TemporaryEnvAssignmentScope::end_persistent() {
    if (shell_ == nullptr || shell_->get_interpreter() == nullptr) {
        return;
    }
    auto& variables = shell_->get_interpreter()->get_variable_manager();
    // One prefix can assign the array more than once. The first entry has the oldest value.
    for (auto it = exported_arrays_.rbegin(); it != exported_arrays_.rend(); ++it) {
        const auto& [name, frame, previous] = *it;
        // The command can remove the array, which shows another variable.
        if (variables.local_frame(name) != frame || variables.local_scalar(name, frame)) {
            continue;
        }
        bool outer_exports = false;
        for (const auto* scope = outer_; scope != nullptr; scope = scope->outer_) {
            outer_exports =
                outer_exports ||
                std::any_of(scope->exported_arrays_.begin(), scope->exported_arrays_.end(),
                            [&name = name, frame = frame](const ExportedArray& array) {
                                return array.name == name && array.frame == frame;
                            });
        }
        if (outer_exports) {
            continue;  // The command of an outer prefix of this array still runs.
        }
        if (previous) {
            (void)set_process_env(name.c_str(), previous->c_str(), 1);
        } else {
            (void)unset_process_env(name);
        }
    }
    if (!restores_exports_) {
        return;
    }
    for (const auto& name : persisted_) {
        const auto value = env_vars().find(name);
        if (value != env_vars().end() && !variables.is_local_variable(name) &&
            variables.is_empty_nameref(name)) {
            const std::string target = value->second;
            if (variables.is_valid_nameref_target(name, target)) {
                (void)variables.set_first_target(name, target);
            }
        }
    }
}

std::optional<size_t> TemporaryEnvAssignmentScope::end_new_local(Backup& backup) {
    if (!restores_exports_ || calls_function_ || depth_ == 0 || backup.has_reference) {
        return std::nullopt;
    }
    // The prefix hides each older local, so a local in this frame is new.
    const size_t frame = depth_ - 1;
    auto& variables = shell_->get_interpreter()->get_variable_manager();
    if (!variables.has_binding_in_frame(backup.name, frame)) {
        return std::nullopt;
    }
    const auto old = std::find_if(backup.hiding.begin(), backup.hiding.end(),
                                  [&](const auto& binding) { return binding.frame == frame; });
    if (declares_) {
        // In A=1 eval "A=2 local A", the local belongs to the function, so it stays after eval.
        for (auto* scope = outer_; scope != nullptr && scope->depth_ == depth_;
             scope = scope->outer_) {
            if (Backup* outer = scope->calls_function_ ? nullptr : scope->find(backup.name)) {
                outer->keeps_local = true;
            }
        }
    }
    if (declares_ || backup.keeps_local) {
        if (old == backup.hiding.end()) {
            return frame;
        }
        // Bash drops the elements of an old array here. Keep them instead.
        if ((!old->indexed && !old->associative) || !variables.local_scalar(backup.name, frame)) {
            (void)backup.hiding.erase(old);
            return frame;
        }
    }
    (void)variables.take_saved_exports(backup.name, depth_, saved_exports_);
    variables.discard_local(backup.name, frame, old != backup.hiding.end() && old->exported);
    return std::nullopt;
}

}  // namespace cjsh_env
