/*
  prefix_exports.cpp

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

// The export attribute of a prefix variable, and the prefix values that export and readonly keep.

#include <cstddef>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "error_out.h"
#include "interpreter.h"
#include "interpreter_error.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"
#include "variable_manager.h"

namespace cjsh_env {

TemporaryEnvAssignmentScope::Backup* TemporaryEnvAssignmentScope::find_visible(
    const std::string& name, std::optional<size_t> local_frame) {
    if (active_ == nullptr || (shown_global_ != nullptr && shown_global_->name == name)) {
        return nullptr;
    }
    for (auto* scope = active_; scope != nullptr; scope = scope->outer_) {
        // A local of the function that the command calls takes the place of the prefix variable.
        // This is also true for a local that eval declares.
        if (local_frame && !scope->reaches(*local_frame)) {
            continue;
        }
        if (Backup* backup = scope->find(name)) {
            return scope->restores_exports_ && !backup->masked &&
                           !(local_frame && backup->behind_local) &&
                           config::hidden_dialect_binding(name) == nullptr
                       ? backup
                       : nullptr;
        }
    }
    return nullptr;
}

bool TemporaryEnvAssignmentScope::hides_export(const std::string& name,
                                               std::optional<size_t> local_frame) {
    const Backup* backup = find_visible(name, local_frame);
    return backup != nullptr && backup->unexported;
}

bool TemporaryEnvAssignmentScope::unexport(const std::string& name,
                                           std::optional<size_t> local_frame) {
    Backup* backup = find_visible(name, local_frame);
    if (backup == nullptr) {
        return false;
    }
    backup->unexported = true;
    forget_exported(name);
    // A child process gets the value from before the prefix, as in Bash.
    if (backup->process_value) {
        (void)set_process_env(name.c_str(), backup->process_value->c_str(), 1);
    } else {
        (void)unset_process_env(name);
    }
    variable_changed(name);
    return true;
}

void TemporaryEnvAssignmentScope::export_again(const std::string& name,
                                               std::optional<size_t> local_frame) {
    if (Backup* backup = find_visible(name, local_frame)) {
        backup->unexported = false;
    }
}

void TemporaryEnvAssignmentScope::local_created(const std::string& name, size_t local_frame) {
    // In A=5 f, a local of f takes the place of A. With A=6 local A in f, the local takes the
    // place of the second prefix variable, and the first one stays behind it.
    bool has_inner = false;
    for (auto* scope = active_; scope != nullptr && scope->depth_ >= local_frame;
         scope = scope->outer_) {
        if (Backup* backup = scope->reaches(local_frame) ? scope->find(name) : nullptr) {
            backup->behind_local = has_inner;
            has_inner = true;
        }
    }
}

TemporaryEnvAssignmentScope::Backup* TemporaryEnvAssignmentScope::find_to_keep(
    const std::string& name) {
    Backup* backup = active_ == nullptr ||
                             active_->profile_.policy.variables.scope_prefix_attributes ||
                             (active_->restores_exports_ && !active_->declares_) ||
                             active_->depth_ != function_depth()
                         ? nullptr
                         : active_->find(name);
    if (backup == nullptr) {
        return nullptr;
    }
    const auto& variables = active_->shell_->get_interpreter()->get_variable_manager();
    // The declaration changes the target of a reference, which has no prefix here. A local that
    // eval declared hides the prefix variable.
    return variables.is_nameref(name) || variables.is_local_variable(name) ? nullptr : backup;
}

bool TemporaryEnvAssignmentScope::Backup::hides_empty_nameref() const {
    // The newest local is the last entry before the global.
    for (auto binding = hiding.rbegin(); binding != hiding.rend(); ++binding) {
        if (!binding->is_global()) {
            return binding->empty_nameref;
        }
    }
    return global ? global->nameref && global->nameref->empty()
                  : !hiding.empty() && hiding.back().empty_nameref;
}

bool TemporaryEnvAssignmentScope::can_keep(const std::string& name,
                                           const std::optional<std::string>& value) {
    const Backup* backup = find_to_keep(name);
    if (backup == nullptr || !backup->hides_empty_nameref()) {
        return true;
    }
    return active_->shell_->get_interpreter()->get_variable_manager().is_valid_nameref_target(
        name, value ? *value : get_shell_variable_value(name));
}

bool TemporaryEnvAssignmentScope::keep(const std::string& name,
                                       const std::optional<std::string>& value,
                                       bool make_readonly) {
    Backup* backup = find_to_keep(name);
    if (backup == nullptr) {
        return false;
    }
    auto& variables = active_->shell_->get_interpreter()->get_variable_manager();
    backup->keeps_target_only = value && backup->hides_empty_nameref();
    if (backup->global && backup->hiding.empty() && !value) {
        // declare -g already gave the global its value, so add only the attributes.
        backup->global->exported = true;
        backup->global->declared_readonly |= make_readonly;
        if (backup->global->scalar) {
            backup->process_value = backup->global->scalar;
        }
        return true;
    }
    if (value) {
        env_vars()[name] = *value;
    } else if (env_vars().count(name) == 0) {
        return false;  // POSIX mode keeps the prefix after unset, but it has no value.
    }
    if (!make_readonly) {
        backup->unexported = false;
    }
    std::string kept = env_vars()[name];
    if (!backup->unexported) {
        (void)cjsh_env::set_process_env(name.c_str(), kept.c_str(), 1);
    }
    variable_changed(name);
    const auto attributes = variables.get_variable_attributes(name) |
                            (backup->global && backup->hiding.empty()
                                 ? backup->global->attributes.value_or(VariableManager::AttrNone)
                                 : variables.attributes_behind(name, backup->hiding));
    if ((attributes & VariableManager::AttrInteger) != 0 && !kept.empty()) {
        // An error must end the command here. The end of the scope cannot report it.
        kept = std::to_string(VariableManager::evaluate_integer(kept));
    }
    backup->kept_value = std::move(kept);
    backup->make_readonly = make_readonly;
    return true;
}

bool TemporaryEnvAssignmentScope::keep_from_command(const std::string& name, bool make_readonly) {
    for (auto* scope = active_; scope != nullptr && scope->depth_ == function_depth();
         scope = scope->outer_) {
        if (Backup* backup = scope->find(name)) {
            if (!scope->restores_exports_ || scope->calls_function_ || !backup->owns_attributes) {
                return false;
            }
            backup->keeps_last_value = true;
            backup->make_readonly |= make_readonly;
            return true;
        }
    }
    return false;
}

void TemporaryEnvAssignmentScope::take_last_value(Backup& backup) const {
    if (const auto last = env_vars().find(backup.name); last != env_vars().end()) {
        backup.kept_value = last->second;
    } else {
        backup.kept_array =
            shell_->get_interpreter()->get_variable_manager().take_global_array(backup.name);
    }
}

void TemporaryEnvAssignmentScope::keep_after_restore(Backup& backup) const {
    auto& variables = shell_->get_interpreter()->get_variable_manager();
    if (backup.keeps_target_only) {
        (void)variables.assign_variable(backup.name, *backup.kept_value);
        return;
    }
    variables.add_attributes(backup.name, backup.kept_attributes);
    if (backup.keeps_last_value && backup.unexported) {
        // declare +x ran after declare -x.
    } else if (variables.is_local_variable(backup.name)) {
        variables.mark_local_as_exported(backup.name);
    } else {
        mark_exported(backup.name);
    }
    try {
        if (backup.kept_value) {
            (void)variables.assign_variable(backup.name, *backup.kept_value);
        } else {
            variables.discard_global_arrays(backup.name);
            variables.restore_hiding_bindings(backup.name, std::move(backup.kept_array));
            (void)env_vars().erase(backup.name);
            (void)unset_process_env(backup.name);
        }
    } catch (const InterpreterError& error) {
        // The variable became an integer after the declaration. A destructor runs this code.
        print_error({ErrorType::RUNTIME_ERROR, backup.name, error.what(), {}});
    }
    if (backup.make_readonly) {
        variables.mark_readonly(backup.name);
    }
    if (backup.keeps_last_value) {
        // The command can run in another eval with a prefix of the same name.
        (void)keep_from_command(backup.name, backup.make_readonly);
    }
}

void TemporaryEnvAssignmentScope::HiddenGlobal::show_new_export() {
    // Newer prefixes and locals hold the environment value that the changed global supplied.
    const std::string& name = backup_->name;
    std::vector<Backup*> newer;
    for (auto* scope = active_; scope != scope_; scope = scope->outer_) {
        if (Backup* backup = scope->find(name)) {
            newer.push_back(backup);
        }
    }
    const auto value = backup_->process_value;
    for (auto it = newer.rbegin(); it != newer.rend(); ++it) {
        Backup& backup = **it;
        if (!backup.outer_exports.empty()) {
            // The last entry belongs to the oldest local.
            backup.outer_exports.back().value = value;
            return;
        }
        backup.process_value = value;
        if (!backup.unexported) {
            return;
        }
    }
    scope_->shell_->get_interpreter()->get_variable_manager().update_global_export(
        name, value ? &*value : nullptr);
}

}  // namespace cjsh_env
