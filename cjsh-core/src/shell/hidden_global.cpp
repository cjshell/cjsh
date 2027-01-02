/*
  hidden_global.cpp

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

#include <cstdlib>
#include <optional>
#include <string>
#include <utility>

#include "cjsh_filesystem.h"
#include "interpreter.h"
#include "readonly_command.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"

namespace cjsh_env {

const TemporaryEnvAssignmentScope::Backup* TemporaryEnvAssignmentScope::shown_global_ = nullptr;

TemporaryEnvAssignmentScope::HiddenGlobal::HiddenGlobal(const std::string& name) {
    // The oldest prefix holds the global. Newer prefixes hold the values of older ones.
    for (auto* scope = active_; scope != nullptr; scope = scope->outer_) {
        if (Backup* found = scope->find(name)) {
            scope_ = scope;
            backup_ = found;
        }
    }
    if (backup_ == nullptr) {
        return;
    }
    if (scope_->shell_ == nullptr || scope_->shell_->get_interpreter() == nullptr ||
        !scope_->mirror_process_env_ || backup_->masked ||
        config::hidden_dialect_binding(name) != nullptr ||
        scope_->profile_.policy.variables.scope_prefix_attributes) {
        backup_ = nullptr;
        return;
    }
    if (backup_->global) {
        return;
    }
    auto& variables = scope_->shell_->get_interpreter()->get_variable_manager();
    auto& global = backup_->global.emplace(variables.copy_global_declaration(name));
    if (backup_->owns_attributes) {
        global.attributes.reset();
        global.display.reset();
    }
    global.scalar = backup_->shell_value;
    global.exported = backup_->exported;
    global.declared_readonly = variables.take_hidden_readonly(name);
    auto& hiding = backup_->hiding;
    if (!hiding.empty() && hiding.back().is_global()) {
        global.indexed = std::move(hiding.back().indexed);
        global.associative = std::move(hiding.back().associative);
        if (hiding.back().empty_nameref) {
            global.nameref.emplace();
        }
        if (backup_->owns_attributes) {
            global.attributes = hiding.back().attributes;
            global.display = hiding.back().display;
        }
        hiding.pop_back();
    }
}

TemporaryEnvAssignmentScope::HiddenGlobal::~HiddenGlobal() {
    if (shown_) {
        exchange();
    }
}

bool TemporaryEnvAssignmentScope::HiddenGlobal::is_integer() const {
    return (backup_->global->attributes.value_or(VariableManager::AttrNone) &
            VariableManager::AttrInteger) != 0;
}

void TemporaryEnvAssignmentScope::HiddenGlobal::show() {
    if (backup_ != nullptr && !shown_) {
        exchange();
        if (backup_->kept_value && backup_->hiding.empty()) {
            // An earlier export or readonly already set the global. A function can have a local
            // of the same name now, so write to the global scope.
            auto& variables = scope_->shell_->get_interpreter()->get_variable_manager();
            mark_exported(backup_->name);
            (void)variables.assign_global_variable(backup_->name, *backup_->kept_value);
            if (backup_->make_readonly) {
                readonly_manager_set(backup_->name);
            }
            backup_->kept_value.reset();
        }
    }
}

void TemporaryEnvAssignmentScope::HiddenGlobal::exchange() {
    auto& variables = scope_->shell_->get_interpreter()->get_variable_manager();
    const std::string& name = backup_->name;
    auto& binding = *backup_->global;
    shown_ = !shown_;
    shown_global_ = backup_;
    if (backup_->hides_dynamic) {
        // The global is the computed variable, so a value sets its clock or its generator.
        if (shown_) {
            variables.show_dynamic_parameter(name);
        } else {
            (void)variables.hide_dynamic_parameter(name);
        }
    }
    if (shown_) {
        saved_exports_ = variables.take_saved_exports(name, scope_->depth_, scope_->saved_exports_);
        variables.restore_saved_exports(name, std::move(backup_->outer_exports));
        bare_locals_ = variables.show_bare_locals(name, backup_->hiding);
    } else {
        variables.hide_bare_locals(name, bare_locals_);
        if (scope_->restores_exports_) {
            backup_->outer_exports = variables.take_saved_exports(name, 0, 0);
        }
        variables.restore_saved_exports(name, std::move(saved_exports_));
    }
    variables.swap_global_variable(name, binding);

    const char* current = getenv(name.c_str());
    auto previous = current != nullptr ? std::optional<std::string>{current} : std::nullopt;
    std::swap(previous, backup_->process_value);
    if (previous) {
        (void)cjsh_env::set_process_env(name.c_str(), previous->c_str(), 1);
    } else {
        (void)unset_process_env(name);
    }
    const bool exported = std::exchange(binding.exported, is_marked_exported(name));
    exported ? mark_exported(name) : forget_exported(name);
    const bool readonly =
        std::exchange(binding.declared_readonly, readonly_manager_is_declared(name));
    readonly ? readonly_manager_set(name) : readonly_manager_clear(name);
    if (!shown_) {
        shown_global_ = nullptr;
        if (backup_->unexported) {
            show_new_export();
        }
    }
    if (name == "PATH") {
        cjsh_filesystem::reset_path_hash();
    }
    variable_changed(name);
}

}  // namespace cjsh_env
