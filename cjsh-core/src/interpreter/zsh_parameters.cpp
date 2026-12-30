/*
  zsh_parameters.cpp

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

#include "variable_manager.h"

#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "associative_array.h"
#include "builtin.h"
#include "cjsh_filesystem.h"
#include "error_out.h"
#include "interpreter.h"
#include "job_control.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shopt_command.h"
#include "zsh_modules.h"

namespace {

ZshState::AliasMap* alias_table(const std::string& name) {
    if (name == "aliases") {
        return &shell->get_aliases();
    }
    if (name == "galiases") {
        return &shell->zsh.global_aliases;
    }
    return name == "saliases" ? &shell->zsh.suffix_aliases : nullptr;
}

std::string job_state(const JobControlJob& job, JobManager& manager) {
    const auto state = job.state.load();
    const char* label = state == JobState::RUNNING   ? "running"
                        : state == JobState::STOPPED ? "suspended"
                                                     : "done";
    const char marker = manager.get_current_job() == job.job_id    ? '+'
                        : manager.get_previous_job() == job.job_id ? '-'
                                                                   : ' ';
    std::string text = std::string(label) + ":" + marker + ":";
    for (const auto pid : job.pids) {
        if (text.back() != ':') {
            text += ' ';
        }
        text += std::to_string(pid) + "=";
        if (job.stopped_pids.count(pid)) {
            text += "suspended";
        } else if (job.remaining_pids.count(pid)) {
            text += "running";
        } else {
            text += "done";
        }
    }
    return text;
}

}  // namespace

bool VariableManager::has_zsh_parameter_binding(const std::string& name) const {
    return is_local_variable(name) || global_declared_unset.count(name) ||
           global_associative_array_variables.count(name) || global_array_variables.count(name) ||
           has_global_scalar_binding(name);
}

bool VariableManager::zsh_association(const std::string& name) const {
    if (!config::is_zsh_mode() || !shell) {
        return false;
    }
    auto kind = shell->zsh.modules.parameter(name, false);
    if (kind == ZshModules::Parameter::Autoload && !is_local_variable(name)) {
        kind = shell->zsh.modules.parameter(name);
    }
    return (kind == ZshModules::Parameter::Association ||
            kind == ZshModules::Parameter::ReadonlyAssociation) &&
           !has_zsh_parameter_binding(name);
}

std::optional<std::string> VariableManager::zsh_table_value(const std::string& name,
                                                            const std::string& key) const {
    if (name == "options") {
        if (const auto option = zsh_option(key)) {
            return shell->get_shell_option(option->option) != option->inverted ? "on" : "off";
        }
        return std::nullopt;
    }
    if (name == "history") {
        return shell->zsh.history.find(key);
    }
    if (name == "functions") {
        return shell->get_interpreter()->zsh_function_body(key);
    }
    if (name == "functions_source") {
        const auto* interpreter = shell->get_interpreter();
        return interpreter->function_source(key);
    }
    if (name == "commands") {
        if (const auto cached = cjsh_filesystem::get_path_hash_entry(key)) {
            return cached;
        }
        auto path = cjsh_filesystem::find_executable_in_path(key);
        if (!path.empty()) {
            return path;
        }
        return std::nullopt;
    }
    if (const auto* aliases = alias_table(name)) {
        const auto it = aliases->find(key);
        if (it != aliases->end()) {
            return it->second;
        }
        return std::nullopt;
    }
    if (name == "parameters") {
        auto type = zsh_parameter_type(key);
        if (!type.empty()) {
            return type;
        }
        return std::nullopt;
    }
    if (const auto* value = zsh_table(name)->find(key)) {
        return *value;
    }
    return std::nullopt;
}

const AssociativeArray* VariableManager::zsh_table(const std::string& name) const {
    // Refresh a table only for operations that need its contents.
    auto& table = zsh_tables_[name];
    table.clear();
    const auto add = [&](const std::string& key) {
        if (auto value = zsh_table_value(name, key)) {
            table[key] = std::move(*value);
        }
    };
    if (name == "options") {
        for (const auto key : zsh_option_names()) {
            add(std::string(key));
        }
    } else if (name == "functions" || name == "functions_source") {
        for (const auto& key : shell->get_interpreter()->get_function_names()) {
            add(key);
        }
    } else if (name == "commands") {
        for (const auto& key : cjsh_filesystem::get_executables_in_path()) {
            add(key);
        }
        for (const auto& item : cjsh_filesystem::get_path_hash_entries()) {
            table[item.command] = item.path;
        }
    } else if (const auto* aliases = alias_table(name)) {
        for (const auto& [key, value] : *aliases) {
            table[key] = value;
        }
    } else if (name == "parameters") {
        for (const auto& key : get_variable_names()) {
            add(key);
        }
        for (const auto key : ZshModules::parameter_names()) {
            add(std::string(key));
        }
    } else if (name == "history") {
        const auto& history = shell->zsh.history;
        for (const auto& event : history.events()) {
            if (event.number != history.current_number()) {
                table[std::to_string(event.number)] = event.text;
            }
        }
    } else if (name == "widgets") {
        for (const auto& [key, widget] : shell->zsh.editor.widgets()) {
            table[key] = widget.describe();
        }
    } else if (name == "modules") {
        for (const auto key : shell->zsh.modules.module_names()) {
            table[std::string(key)] = "loaded";
        }
    } else if (name == "builtins" || name == "dis_builtins") {
        for (const auto& [key, enabled] : shell->get_builtins()->list_builtins_with_status()) {
            if (enabled == (name == "builtins")) {
                table[key] = "defined";
            }
        }
    } else if (name == "jobstates" || name == "jobtexts" || name == "jobdirs") {
        auto& manager = JobManager::instance();
        for (const auto& job : manager.get_all_jobs()) {
            if (!job->background || job->suppress_notifications) {
                continue;
            }
            table[std::to_string(job->job_id)] = name == "jobstates" ? job_state(*job, manager)
                                                 : name == "jobdirs" ? job->directory
                                                                     : job->command;
        }
    }
    return &table;
}

bool VariableManager::write_zsh_table(const std::string& name, const std::string& key,
                                      const std::optional<std::string>& value, bool append) {
    const auto text = (append ? zsh_table_value(name, key).value_or("") : "") + value.value_or("");
    if (name == "options") {
        if (value && text != "on" && text != "off") {
            print_error({ErrorType::INVALID_ARGUMENT, name, "invalid value: " + text, {}});
        } else {
            (void)setopt_command({text == "on" ? "setopt" : "unsetopt", "--", key}, shell.get());
        }
        return true;
    }
    if (name == "functions") {
        if (value) {
            (void)shell->get_interpreter()->set_zsh_function(key, text);
        } else {
            (void)shell->get_interpreter()->unset_function(key);
        }
        return true;
    }
    if (name == "commands") {
        if (value) {
            return cjsh_filesystem::set_path_hash_entry(key, text);
        }
        (void)cjsh_filesystem::remove_path_hash_entry(key);
        return true;
    }
    if (auto* aliases = alias_table(name)) {
        if (value) {
            (*aliases)[key] = text;
        } else {
            (void)aliases->erase(key);
        }
        return true;
    }
    return false;
}
