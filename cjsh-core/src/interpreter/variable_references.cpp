/*
  variable_references.cpp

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

#include <unistd.h>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

#include "builtin.h"
#include "error_out.h"
#include "exec.h"
#include "flags.h"
#include "interpreter.h"
#include "parameter_utils.h"
#include "parser_utils.h"
#include "pipeline_status_utils.h"
#include "readonly_command.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"
#include "string_utils.h"

bool VariableManager::is_assignable_dynamic_scalar(std::string_view name) const {
    const auto policy = config::dialect_policy();
    if (!policy.extended_dynamic_vars) {
        return false;
    }
    return (name == "SECONDS" || (name == "SRANDOM" && policy.bash_dynamic_vars) ||
            ((name == "BASH_SUBSHELL" || name == "BASH_COMMAND") && policy.bash_dynamic_vars) ||
            (name == "RANDOM" && policy.dynamic_random)) &&
           unset_dynamic_scalars_.count(name) == 0;
}

// unset removes the special meaning of LINENO, as in Bash and yash.
bool VariableManager::is_line_number(std::string_view name) const {
    return name == "LINENO" && unset_dynamic_scalars_.count(name) == 0 && !zsh_hides_special(name);
}

void VariableManager::enter_subshell() {
    ++subshell_level_;
    random_state_.reset();
}

std::uint32_t VariableManager::next_random() const {
    if (!random_state_) {
        random_state_ = std::random_device{}();
    }
    // Bash gives a new value on each read. Its seed sets the full sequence.
    std::uint32_t result = last_random_;
    while (result == last_random_) {
        const std::int64_t state = *random_state_ == 0 ? 123459876 : *random_state_;
        std::int64_t next = (16807 * (state % 127773)) - (2836 * (state / 127773));
        next += next < 0 ? 0x7fffffff : 0;
        random_state_ = static_cast<std::uint32_t>(next);
        result = ((*random_state_ >> 16) ^ (*random_state_ & 0xffffU)) & 0x7fffU;
    }
    last_random_ = result;
    return result;
}

const std::vector<std::string_view>& VariableManager::dynamic_names() {
    static const std::vector<std::string_view> names = {
        "BASHOPTS", "BASHPID",       "BASH_COMMAND", "BASH_LINENO", "BASH_SOURCE", "BASH_SUBSHELL",
        "DIRSTACK", "EPOCHREALTIME", "EPOCHSECONDS", "FUNCNAME",    "HISTCMD",     "LINENO",
        "RANDOM",   "SECONDS",       "SHELLOPTS",    "SRANDOM"};
    return names;
}

bool VariableManager::is_dynamic_bash_scalar(std::string_view name) const {
    const auto policy = config::dialect_policy();
    if (!policy.extended_dynamic_vars) {
        return false;
    }
    if (is_assignable_dynamic_scalar(name)) {
        // A local variable hides the dynamic value, as in Bash.
        return find_local_frame(std::string(name)) >= local_variable_stack.size();
    }
    if (name == "COMP_WORDBREAKS") {
        return policy.dynamic_comp_wordbreaks && unset_dynamic_scalars_.count(name) == 0 &&
               find_local_frame("COMP_WORDBREAKS") >= local_variable_stack.size() &&
               !has_global_scalar_binding("COMP_WORDBREAKS");
    }
    if (policy.zsh_dynamic_vars && shell && (name == "EPOCHSECONDS" || name == "EPOCHREALTIME")) {
        return shell->zsh.modules.provides_time(name) && !is_local_variable(std::string(name));
    }
    if (name == "UID" || name == "EUID" ||
        ((name == "GID" || name == "EGID") && policy.zsh_dynamic_vars)) {
        return !zsh_hides_special(name) && !has_global_scalar_binding(std::string(name));
    }
    if (name == "HISTCMD" ||
        (policy.zsh_dynamic_vars && (name == "ZSH_SUBSHELL" || name == "ARGC" || name == "status" ||
                                     name == "ZSH_EVAL_CONTEXT"))) {
        return !zsh_hides_special(name);
    }
    return ((name == "EPOCHSECONDS" || name == "EPOCHREALTIME" || name == "BASHPID" ||
             name == "SHELLOPTS" || name == "BASHOPTS") &&
            policy.bash_dynamic_vars);
}

bool VariableManager::is_dynamic_array(std::string_view name) const {
    if (config::dialect_policy().zsh_dynamic_vars) {
        if (name == "epochtime") {
            return shell && shell->zsh.modules.provides_time(name) &&
                   !is_local_variable("epochtime");
        }
        if (name == "argv") {
            return is_local_variable("argv") ? !is_declared_unset("argv")
                                             : unset_dynamic_scalars_.count("argv") == 0;
        }
        if (name == "pipestatus" || name == "zsh_eval_context") {
            return true;
        }
        if (!shell ||
            (!config::is_zsh_trace_array(name) && name != "keymaps" && name != "historywords" &&
             name != "dirstack") ||
            is_local_variable(std::string(name))) {
            return false;
        }
        const auto kind = shell->zsh.modules.parameter(name);
        return kind == ZshModules::Parameter::Array || kind == ZshModules::Parameter::ReadonlyArray;
    }
    return (name == "DIRSTACK" || name == "FUNCNAME" || name == "BASH_SOURCE" ||
            name == "BASH_LINENO" || name == "BASH_VERSINFO") &&
           config::uses_bash_variables();
}

std::optional<std::string> VariableManager::read_dynamic_bash_scalar(std::string_view name) const {
    if (!is_dynamic_bash_scalar(name)) {
        return std::nullopt;
    }
    if (name == "ARGC") {
        return std::to_string(flags::get_positional_parameter_count());
    }
    if (name == "status") {
        return std::to_string(pipeline_status_utils::last_status());
    }
    if (name == "ZSH_EVAL_CONTEXT") {
        return string_utils::join_strings(read_dynamic_array("zsh_eval_context"), ":");
    }
    if (name == "BASHPID") {
        return std::to_string(getpid());
    }
    if (name == "COMP_WORDBREAKS") {
        return std::string(" \t\n\"'><=;|&(:");
    }
    if (name == "UID") {
        return std::to_string(getuid());
    }
    if (name == "EUID") {
        return std::to_string(geteuid());
    }
    if (name == "GID") {
        return std::to_string(getgid());
    }
    if (name == "EGID") {
        return std::to_string(getegid());
    }
    if (name == "SECONDS") {
        const auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(
                                 std::chrono::steady_clock::now() - seconds_origin_)
                                 .count();
        return std::to_string(seconds_offset_ + elapsed);
    }
    if (name == "BASH_SUBSHELL" || name == "ZSH_SUBSHELL") {
        return std::to_string(subshell_level_);
    }
    if (name == "BASH_COMMAND") {
        return bash_command_;
    }
    if (name == "RANDOM") {
        return std::to_string(next_random());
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
        if (config::is_zsh_mode()) {
            char output[64];
            const auto elapsed = std::chrono::system_clock::now().time_since_epoch();
            (void)std::snprintf(output, sizeof(output), "%.10f",
                                std::chrono::duration<double>(elapsed).count());
            return std::string(output);
        }
        const auto usecs = std::chrono::duration_cast<std::chrono::microseconds>(
                               std::chrono::system_clock::now().time_since_epoch())
                               .count();
        const long long secs = usecs / 1'000'000LL;
        const long long rem = std::abs(usecs % 1'000'000LL);
        char buf[64];
        (void)std::snprintf(buf, sizeof(buf), "%lld.%06lld", secs, rem);
        return std::string(buf);
    }
    if (name == "HISTCMD") {
        if (config::is_zsh_mode() && shell) {
            return std::to_string(shell->zsh.history.current_number());
        }
        return std::to_string(cjsh_env::command_sequence() + 1);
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
    return std::nullopt;
}

std::vector<std::string> VariableManager::read_dynamic_array(std::string_view name) const {
    if (!is_dynamic_array(name)) {
        return {};
    }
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
        return shell->zsh.editor.keymap_names();
    }
    if (name == "dirstack") {
        const auto& stack = shell->get_directory_stack();
        return {stack.rbegin(), stack.rend()};
    }
    if (name == "historywords") {
        return shell->zsh.history.words();
    }
    if (config::is_zsh_trace_array(name)) {
        std::vector<std::string> result;
        const auto& frames = shell->zsh.evaluations;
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
        for (const auto& frame : shell->zsh.evaluations) {
            result.emplace_back(frame.context);
        }
        return result;
    }
    if (name == "BASH_VERSINFO") {
        std::string machtype = lookup_global_scalar("MACHTYPE", true).value;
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

config::StickyDialectPtr VariableManager::get_prompt_variable_dialect(std::string_view name) const {
    const auto it = prompt_var_dialects_.find(std::string(name));
    return it == prompt_var_dialects_.end() ? nullptr : it->second;
}

void VariableManager::set_prompt_variable_dialect(std::string_view name,
                                                  config::StickyDialectPtr dialect) {
    if (dialect) {
        prompt_var_dialects_[std::string(name)] = std::move(dialect);
    } else {
        (void)prompt_var_dialects_.erase(std::string(name));
    }
}

void VariableManager::clear_prompt_variable_dialect(std::string_view name) {
    (void)prompt_var_dialects_.erase(std::string(name));
}

void VariableManager::swap_dialect_binding(const std::string& name, DialectBinding& binding,
                                           bool restore_caller) {
    // Only move the global binding. A lookup could read a local or evaluate a name reference.
    const auto swap_slot = [&](auto& map, auto& slot) {
        auto node = map.extract(name);
        if (slot) {
            map.emplace(name, std::move(*slot));
            slot.reset();
        }
        if (node) {
            slot.emplace(std::move(node.mapped()));
        }
    };
    std::optional<std::string> previous_value;
    if (const char* value = std::getenv(name.c_str())) {
        previous_value = value;
    }
    if (shell && shell->get_interpreter()) {
        auto& vm = shell->get_interpreter()->get_variable_manager();
        swap_slot(cjsh_env::env_vars(), binding.scalar);
        swap_slot(vm.global_array_variables, binding.indexed);
        swap_slot(vm.global_associative_array_variables, binding.associative);
        swap_slot(vm.global_nameref_variables, binding.nameref);
        swap_slot(vm.global_variable_attributes, binding.attributes);
        swap_slot(vm.global_display, binding.display);
        const bool declared_unset = vm.global_declared_unset.erase(name) != 0;
        if (std::exchange(binding.declared_unset, declared_unset)) {
            vm.global_declared_unset.insert(name);
        }
        // Only a scope can restore the caller's readonly declaration.
        const bool readonly = readonly_manager_is_declared(name);
        if (restore_caller && binding.declared_readonly != readonly &&
            !vm.is_local_variable(name)) {
            if (binding.declared_readonly) {
                readonly_manager_set(name);
            } else {
                readonly_manager_clear(name);
            }
        }
        binding.declared_readonly = readonly;
        if (name == "PIPESTATUS") {
            std::swap(vm.pipestatus_from_executor_, binding.from_executor);
            cjsh_env::invalidate_special_var_cache();
        }
    } else {
        // Startup selects the dialect before it imports the process environment.
        binding.scalar = previous_value;
    }
    const bool exported = cjsh_env::is_marked_exported(name);
    cjsh_env::mirror_unset_from_process_env(name);
    if (binding.process_value) {
        (void)cjsh_env::set_process_env(name.c_str(), binding.process_value->c_str(), 1);
    }
    binding.process_value = std::move(previous_value);
    if (std::exchange(binding.exported, exported)) {
        cjsh_env::mark_exported(name);
    }
}

bool VariableManager::set_nameref(const std::string& name, const std::string& target,
                                  bool force_global) {
    if (!is_valid_identifier(name) || name == target || !writable(name)) {
        return false;
    }
    std::string normalized_target = trim_whitespace(target);
    if (normalized_target.size() >= 2 &&
        ((normalized_target.front() == '\'' && normalized_target.back() == '\'') ||
         (normalized_target.front() == '"' && normalized_target.back() == '"'))) {
        normalized_target = normalized_target.substr(1, normalized_target.size() - 2);
    }
    ParsedArrayReference parsed;
    if (!normalized_target.empty() && !parse_array_reference(normalized_target, parsed)) {
        return false;
    }

    const bool local_scope = !force_global && !local_nameref_stack.empty();
    if (local_scope) {
        if (!is_current_local_variable(name)) {
            inherit_export(name);
        }
        local_nameref_stack.back()[name] = normalized_target;
        (void)local_variable_stack.back().erase(name);
        (void)local_array_stack.back().erase(name);
        (void)local_associative_array_stack.back().erase(name);
        // The environment gets the name that a reference holds, as in Bash.
        if (!normalized_target.empty() &&
            is_exported_local(name, local_variable_stack.size() - 1)) {
            (void)cjsh_env::set_process_env(name.c_str(), normalized_target.c_str(), 1);
        }
    } else {
        global_nameref_variables[name] = normalized_target;
        remove_global_scalar_binding(name);
        (void)global_array_variables.erase(name);
        (void)global_associative_array_variables.erase(name);
    }
    return true;
}

bool VariableManager::clear_nameref_attribute(const std::string& name, bool force_global) {
    if (!is_valid_identifier(name) || !writable(name)) {
        return false;
    }
    if (!force_global && !local_nameref_stack.empty()) {
        const size_t frame = find_local_frame(name);
        if (frame < local_nameref_stack.size()) {
            auto& refs = local_nameref_stack[frame];
            const auto it = refs.find(name);
            if (it != refs.end()) {
                std::string saved_target = std::move(it->second);
                refs.erase(it);
                if (!saved_target.empty()) {
                    local_variable_stack[frame][name] = std::move(saved_target);
                }
            }
            return true;
        }
    }
    const auto it = global_nameref_variables.find(name);
    if (it != global_nameref_variables.end()) {
        std::string saved_target = std::move(it->second);
        global_nameref_variables.erase(it);
        if (!saved_target.empty()) {
            set_environment_variable(name, saved_target);
        }
    }
    return true;
}

bool VariableManager::has_any_nameref() const {
    if (!config::dialect_policy().namerefs) {
        return false;
    }
    return !global_nameref_variables.empty() ||
           std::any_of(local_nameref_stack.begin(), local_nameref_stack.end(),
                       [](const NamerefMap& refs) { return !refs.empty(); });
}

bool VariableManager::is_nameref(const std::string& name) const {
    if (!has_any_nameref()) {
        return false;
    }
    const size_t frame = find_local_frame(name);
    const auto& refs =
        frame < local_variable_stack.size() ? local_nameref_stack[frame] : global_nameref_variables;
    return !refs.empty() && refs.count(name) != 0;
}

bool VariableManager::retarget_nameref(const std::string& name, const std::string& target) {
    ParsedArrayReference parsed;
    if (!parse_array_reference(target, parsed)) {
        return false;
    }
    const size_t frame = find_local_frame(name);
    (frame < local_variable_stack.size() ? local_nameref_stack[frame]
                                         : global_nameref_variables)[name] = target;
    return true;
}

std::string VariableManager::get_nameref_target(const std::string& name) const {
    const size_t frame = find_local_frame(name);
    const auto& refs =
        frame < local_variable_stack.size() ? local_nameref_stack[frame] : global_nameref_variables;
    const auto binding = refs.find(name);
    return binding == refs.end() ? std::string{} : binding->second;
}

bool VariableManager::unset_nameref(const std::string& name) {
    const size_t frame = find_local_frame(name);
    if (frame < local_variable_stack.size()) {
        unexport_local(name, frame);
        return local_nameref_stack[frame].erase(name) > 0;
    }
    return global_nameref_variables.erase(name) > 0;
}

std::string VariableManager::get_indirect_value(const std::string& var_name) const {
    if (is_nameref(var_name)) {
        const std::string target = get_nameref_target(var_name);
        bool circular = false;
        std::string last = resolve_nameref_reference(target, &circular);
        return circular ? std::string{} : last;
    }
    return get_variable_value(get_variable_value(var_name));
}

std::string VariableManager::resolve_nameref_reference(const std::string& reference,
                                                       bool* circular) const {
    if (!config::dialect_policy().namerefs) {
        return reference;
    }
    const bool no_namerefs = global_nameref_variables.empty() &&
                             std::all_of(local_nameref_stack.begin(), local_nameref_stack.end(),
                                         [](const auto& refs) { return refs.empty(); });
    if (no_namerefs && !reference.empty() &&
        std::isspace(static_cast<unsigned char>(reference.front())) == 0 &&
        std::isspace(static_cast<unsigned char>(reference.back())) == 0) {
        return reference;
    }
    std::string current = trim_whitespace(reference);
    if (no_namerefs) {
        return current;
    }
    std::unordered_set<std::string> visited;
    std::string original = current;

    for (size_t depth = 0; depth < 64; ++depth) {
        ParsedArrayReference parsed;
        if (!parse_array_reference(current, parsed) || !is_nameref(parsed.name)) {
            return current;
        }
        if (!visited.insert(parsed.name).second) {
            break;
        }

        std::string target = get_nameref_target(parsed.name);
        if (target.empty()) {
            return current;
        }
        // The target can come from data, so its subscript cannot run a command.
        const size_t open = target.find('[');
        if (open != std::string::npos && target.find_first_of("$`", open) != std::string::npos &&
            shell && shell->get_interpreter() != nullptr) {
            // A subscript can read its own nameref.
            if (!expanding_namerefs_.insert(parsed.name).second) {
                break;
            }
            struct ExpansionScope {
                std::unordered_set<std::string>& names;
                const std::string& name;
                ~ExpansionScope() {
                    names.erase(name);
                }
            } scope{expanding_namerefs_, parsed.name};
            const std::string name = target.substr(0, open);
            const bool associative = is_associative_array(name);
            const std::string index = target.substr(open + 1, target.size() - open - 2);
            if (!associative || index.size() < 2 || index.front() != '\'' || index.back() != '\'') {
                const std::string key =
                    shell->get_interpreter()->expand_subscript(index, !associative);
                target = name + '[' + (associative ? cjsh_env::quote_shell_value(key) : key) + ']';
            }
        }
        if (parsed.has_index && target.find('[') != std::string::npos) {
            return '[' + target;  // As in Bash, an index after array[0] is not valid.
        }
        if (parsed.has_index) {
            target += '[' + parsed.index + ']';
        }
        current = std::move(target);
    }
    // a cycle, or a chain too long to follow: use the name itself, as bash does after
    // its warning. returning a name inside the chain would make callers resolve again.
    print_error({ErrorType::RUNTIME_ERROR,
                 ErrorSeverity::WARNING,
                 "nameref",
                 original + ": circular name reference",
                 {}});
    if (circular != nullptr) {
        *circular = true;
    }
    return original;
}

std::string VariableManager::get_special_variable(const std::string& var_name) const {
    return parameter_utils::get_special_parameter_value(var_name);
}
