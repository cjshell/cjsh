/*
  prefix_results.cpp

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

// Results that printf -v, let, getopts and wait -p write behind their own prefix assignment.

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "interpreter.h"
#include "shell.h"
#include "shell_env.h"
#include "variable_manager.h"

namespace cjsh_env {

void TemporaryEnvAssignmentScope::runs_builtin(const std::vector<std::string>& command) {
    const auto name = std::find_if(command.begin(), command.end(), [](const std::string& word) {
        return word != "command" && word != "builtin" && word.rfind('-', 0) != 0;
    });
    keeps_results_ = restores_exports_ && name != command.end() &&
                     (*name == "printf" || *name == "let" || *name == "getopts" || *name == "wait");
    // As in Bash, a prefix of the builtin command also belongs to a declaration that eval runs.
    const bool declaration =
        name != command.end() && (*name == "export" || *name == "readonly" || *name == "declare" ||
                                  *name == "typeset" || *name == "local");
    declares_ = declaration ||
                (name != command.end() && std::find(command.begin(), name, "builtin") != name);
    // declare -p prints the prefix variable, not the reference behind it.
    const bool prints =
        declaration && *name != "export" && *name != "readonly" &&
        std::any_of(name + 1,
                    std::find_if(name + 1, command.end(),
                                 [](const std::string& word) {
                                     return word.size() < 2 || word == "--" ||
                                            (word.front() != '-' && word.front() != '+');
                                 }),
                    [](const std::string& word) {
                        return word.front() == '-' && word.find('p') != std::string::npos;
                    });
    if (declaration && !prints && shell_ != nullptr && shell_->get_interpreter() != nullptr) {
        // A declaration gives a reference its first target, also behind a prefix.
        auto& variables = shell_->get_interpreter()->get_variable_manager();
        for (Backup& backup : backups_) {
            if (variables.show_empty_namerefs(backup.name, backup.hiding)) {
                backup.owns_attributes = false;
                backup.has_reference =
                    depth_ != 0 && variables.has_binding_in_frame(backup.name, depth_ - 1);
            }
        }
    }
    can_end_early_ =
        restores_exports_ && (declaration || (name != command.end() && *name == "set"));
}

bool TemporaryEnvAssignmentScope::own_hides(const std::string& name) {
    const Backup* backup =
        active_ == nullptr || !active_->can_end_early_ ? nullptr : active_->find(name);
    return backup != nullptr && (backup->shell_value || own_hides_global_array(name));
}

bool TemporaryEnvAssignmentScope::own_hides_global_array(const std::string& name) {
    const Backup* backup =
        active_ == nullptr || !active_->can_end_early_ ? nullptr : active_->find(name);
    return backup != nullptr &&
           std::any_of(backup->hiding.begin(), backup->hiding.end(), [](const auto& binding) {
               return binding.is_global() && (binding.indexed || binding.associative);
           });
}

bool TemporaryEnvAssignmentScope::own_hides_local_array(const std::string& name) {
    const Backup* backup =
        active_ == nullptr || !active_->can_end_early_ ? nullptr : active_->find(name);
    return backup != nullptr &&
           std::any_of(backup->hiding.begin(), backup->hiding.end(), [](const auto& binding) {
               return binding.frame + 1 == active_->depth_ &&
                      (binding.indexed || binding.associative);
           });
}

std::optional<std::string> TemporaryEnvAssignmentScope::take_own_value(const std::string& name) {
    if (active_ == nullptr || (active_->find(name) == nullptr &&
                               std::find(active_->persisted_.begin(), active_->persisted_.end(),
                                         name) == active_->persisted_.end())) {
        return std::nullopt;
    }
    const char* value = std::getenv(name.c_str());
    std::optional<std::string> result = value ? std::optional<std::string>(value) : std::nullopt;
    end_own(name);
    return result;
}

void TemporaryEnvAssignmentScope::end_own(const std::string& name) {
    if (active_ == nullptr || !active_->can_end_early_ || active_->depth_ != function_depth()) {
        return;
    }
    auto& scope = *active_;
    while (!scope.backups_.empty()) {
        Backup* backup = name.empty() ? &scope.backups_.back() : scope.find(name);
        if (backup == nullptr) {
            return;
        }
        scope.restore(*backup);
        scope.erase(backup);
    }
}

TemporaryEnvAssignmentScope::Backup* TemporaryEnvAssignmentScope::find_result(
    const std::string& reference) {
    if (active_ == nullptr || !active_->keeps_results_ || active_->depth_ != function_depth()) {
        return nullptr;
    }
    return active_->find(reference.substr(0, reference.find('[')));
}

void TemporaryEnvAssignmentScope::record_result(const std::string& reference,
                                                std::optional<std::string> value,
                                                std::optional<std::string> number) {
    if (Backup* backup = find_result(reference)) {
        backup->results.push_back({reference, std::move(value), std::move(number)});
    }
}

bool TemporaryEnvAssignmentScope::write_result(Shell* shell, std::string reference,
                                               const std::string& value) {
    const size_t bracket = reference.find('[');
    if (bracket != std::string::npos && reference.back() == ']' &&
        find_result(reference) != nullptr) {
        const std::string subscript = reference.substr(bracket + 1, reference.size() - bracket - 2);
        const long long index = shell->get_interpreter()->evaluate_value_subscript(subscript);
        reference.replace(bracket + 1, subscript.size(), std::to_string(index));
    }
    if (!set_shell_or_local_variable_value(shell, reference, value)) {
        return false;
    }
    if (find_result(reference) != nullptr) {
        const auto& variables = shell->get_interpreter()->get_variable_manager();
        const bool integer = (variables.get_variable_attributes(reference.substr(0, bracket)) &
                              VariableManager::AttrInteger) != 0;
        record_result(
            reference, value,
            integer ? std::optional(variables.get_variable_value(reference)) : std::nullopt);
    }
    return true;
}

void TemporaryEnvAssignmentScope::write_results_after_restore(const Backup& backup) const {
    for (const auto& [reference, value, number] : backup.results) {
        auto& variables = shell_->get_interpreter()->get_variable_manager();
        if (reference.size() > backup.name.size()) {
            if (variables.is_associative_array(backup.name)) {
                // The prefix was a scalar, so its index is not a key of the old array.
                continue;
            }
            if (!variables.variable_is_set(backup.name) &&
                !variables.is_declared_unset(backup.name) &&
                !variables.is_indexed_array(backup.name)) {
                // As in Bash, an element does not create the variable. Later results also end.
                break;
            }
        }
        if (!value) {
            (void)unset_shell_or_local_variable_value(shell_, reference);
            continue;
        }
        // An integer variable evaluates a value. The prefix variable already did that, so use its
        // number. A local without the attribute gets the text.
        const bool integer =
            (variables.get_variable_attributes(backup.name) & VariableManager::AttrInteger) != 0;
        (void)set_shell_or_local_variable_value(shell_, reference,
                                                integer && number ? *number : *value);
    }
}

}  // namespace cjsh_env
