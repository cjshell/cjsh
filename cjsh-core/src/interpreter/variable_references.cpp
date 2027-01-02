/*
  variable_references.cpp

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

#include "variable_manager.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

#include "builtin.h"
#include "error_out.h"
#include "interpreter.h"
#include "interpreter_error.h"
#include "parameter_utils.h"
#include "parser_utils.h"
#include "readonly_command.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"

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

bool VariableManager::global_exported(const std::string& name) {
    if (cjsh_env::is_marked_exported(name)) {
        return true;
    }
    std::optional<bool> hidden_exported;
    if (shell && shell->get_interpreter()) {
        auto& vm = shell->get_interpreter()->get_variable_manager();
        if (const auto* hidden = vm.hidden_export(name, vm.function_scope_depth())) {
            hidden_exported = hidden->has_value();
        }
    }
    return cjsh_env::TemporaryEnvAssignmentScope::exported_before_prefix(name, hidden_exported);
}

void VariableManager::sync_computed_export(const std::string& name) {
    const bool visible = std::getenv(name.c_str()) != nullptr;
    auto* hidden = hidden_export(name, function_scope_depth());
    if (visible || (hidden && *hidden)) {
        const auto value = get_variable_value(name);
        if (hidden && *hidden) {
            *hidden = value;
        }
        if (visible) {
            (void)cjsh_env::set_process_env(name.c_str(), value.c_str(), 1);
        }
    }
}

void VariableManager::swap_global_variable(const std::string& name, DialectBinding& binding) {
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
    swap_slot(cjsh_env::env_vars(), binding.scalar);
    swap_slot(global_array_variables, binding.indexed);
    swap_slot(global_associative_array_variables, binding.associative);
    swap_slot(global_nameref_variables, binding.nameref);
    swap_slot(global_variable_attributes, binding.attributes);
    swap_slot(global_display, binding.display);
    const bool declared_unset = global_declared_unset.erase(name) != 0;
    if (std::exchange(binding.declared_unset, declared_unset)) {
        global_declared_unset.insert(name);
    }
}

VariableManager::DialectBinding VariableManager::copy_global_declaration(
    const std::string& name) const {
    DialectBinding binding;
    const auto copy = [&](const auto& map, auto& slot) {
        if (const auto it = map.find(name); it != map.end()) {
            slot = it->second;
        }
    };
    copy(global_nameref_variables, binding.nameref);
    copy(global_variable_attributes, binding.attributes);
    copy(global_display, binding.display);
    binding.declared_unset = global_declared_unset.count(name) != 0;
    return binding;
}

std::vector<VariableManager::SavedExport> VariableManager::take_saved_exports(
    const std::string& name, size_t depth, size_t first) {
    std::vector<SavedExport> taken;
    for (size_t frame = saved_env_stack.size(); frame > 0 && frame >= depth; --frame) {
        auto& saved = saved_env_stack[frame - 1];
        for (size_t i = saved.size(); i > (frame == depth ? first : 0); --i) {
            if (saved[i - 1].first == name) {
                taken.push_back({frame - 1, i - 1, std::move(saved[i - 1].second)});
                saved.erase(saved.begin() + static_cast<std::ptrdiff_t>(i - 1));
            }
        }
    }
    return taken;
}

void VariableManager::restore_saved_exports(const std::string& name,
                                            std::vector<SavedExport> exports) {
    for (auto it = exports.rbegin(); it != exports.rend(); ++it) {
        auto& saved = saved_env_stack[it->frame];
        // Another name can have left the frame since then.
        const size_t index = std::min(it->index, saved.size());
        (void)saved.emplace(saved.begin() + static_cast<std::ptrdiff_t>(index), name,
                            std::move(it->value));
    }
}

std::vector<size_t> VariableManager::show_bare_locals(const std::string& name,
                                                      const std::vector<HidingBinding>& bindings) {
    std::vector<size_t> frames;
    for (const auto& binding : bindings) {
        if (binding.scalar && !*binding.scalar &&
            local_variable_stack[binding.frame].try_emplace(name).second) {
            frames.push_back(binding.frame);
        }
    }
    return frames;
}

void VariableManager::hide_bare_locals(const std::string& name, const std::vector<size_t>& frames) {
    for (const size_t frame : frames) {
        (void)local_variable_stack[frame].erase(name);
    }
}

void VariableManager::swap_dialect_binding(const std::string& name, DialectBinding& binding,
                                           bool restore_caller) {
    std::optional<std::string> previous_value;
    std::optional<std::string>* hidden = nullptr;
    if (const char* value = std::getenv(name.c_str())) {
        previous_value = value;
    }
    if (shell && shell->get_interpreter()) {
        auto& vm = shell->get_interpreter()->get_variable_manager();
        // The oldest local export owns the global environment value until it returns.
        hidden = vm.hidden_export(name, vm.function_scope_depth());
        if (hidden) {
            previous_value = *hidden;
            const auto frame = vm.find_local_frame(name);
            if (frame < vm.function_scope_depth() && vm.is_exported_local(name, frame)) {
                const auto& locals = vm.local_variable_stack[frame];
                if (const auto it = locals.find(name); it != locals.end() && it->second) {
                    (void)cjsh_env::set_process_env(name.c_str(), it->second->c_str(), 1);
                }
            }
        }
        vm.swap_global_variable(name, binding);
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
    if (hidden) {
        *hidden = std::move(binding.process_value);
        cjsh_env::forget_exported(name);
    } else {
        cjsh_env::mirror_unset_from_process_env(name);
        if (binding.process_value) {
            (void)cjsh_env::set_process_env(name.c_str(), binding.process_value->c_str(), 1);
        }
    }
    binding.process_value = std::move(previous_value);
    if (std::exchange(binding.exported, exported)) {
        cjsh_env::mark_exported(name);
    }
}

namespace {
std::string normalize_nameref_target(const std::string& target) {
    std::string normalized_target = trim_whitespace(target);
    if (normalized_target.size() >= 2 &&
        ((normalized_target.front() == '\'' && normalized_target.back() == '\'') ||
         (normalized_target.front() == '"' && normalized_target.back() == '"'))) {
        normalized_target = normalized_target.substr(1, normalized_target.size() - 2);
    }
    return normalized_target;
}
}  // namespace

bool VariableManager::is_empty_nameref(const std::string& name, bool global) const {
    if (!config::dialect_policy().variables.namerefs) {
        return false;
    }
    if (global) {
        const auto it = global_nameref_variables.find(name);
        return it != global_nameref_variables.end() && it->second.empty();
    }
    return is_nameref(name) && get_nameref_target(name).empty();
}

bool VariableManager::is_valid_nameref_target(const std::string& name,
                                              const std::string& value) const {
    const std::string target = normalize_nameref_target(value);
    ParsedArrayReference parsed;
    return !target.empty() && name != value && parse_array_reference(target, parsed);
}

bool VariableManager::report_element_of_nameref(const std::string& target, bool stops_line) const {
    const size_t bracket = target.find('[');
    if (bracket == std::string::npos || !has_any_nameref() ||
        !is_empty_nameref(write_target_name(target.substr(0, bracket)))) {
        return false;
    }
    const std::string message = "name reference has no target";
    if (stops_line) {
        throw InterpreterError(target + ": " + message, InterpreterError::Kind::ListAbort);
    }
    print_error({ErrorType::INVALID_ARGUMENT, target, message, {}});
    return true;
}

void VariableManager::replace_nameref_with_array(const std::string& name, bool force_global,
                                                 bool new_type) {
    const size_t frame = force_global ? local_variable_stack.size() : find_local_frame(name);
    const bool local = frame < local_variable_stack.size();
    if ((local ? local_nameref_stack[frame] : global_nameref_variables).erase(name) == 0) {
        return;
    }
    if (local) {
        // The frame must still have the name when the array is stored.
        (void)local_variable_stack[frame].try_emplace(name, std::nullopt);
    } else if (has_global_scalar_binding(name)) {
        // The environment of an exported reference has an empty value, which is not an element.
        const bool exported = cjsh_env::is_marked_exported(name);
        remove_global_scalar_binding(name);
        if (exported) {
            cjsh_env::mark_exported(name);
        }
    }
    if (new_type) {
        // As in Bash, declare -a and declare -A give no warning and remove the old attributes.
        (local ? local_attribute_stack[frame] : global_variable_attributes).erase(name);
        if (local) {
            unexport_local(name, frame);
        } else {
            cjsh_env::forget_exported(name);
        }
    } else if (!config::dialect_policy().variables.typeset_attributes) {
        print_error({ErrorType::UNKNOWN_ERROR,
                     ErrorSeverity::WARNING,
                     "warning",
                     name + ": removing nameref attribute",
                     {}});
    }
}

bool VariableManager::set_first_target(const std::string& name, const std::string& target) {
    if (normalize_nameref_target(target) != target) {
        return false;
    }
    const size_t frame = find_local_frame(name);
    if (frame < local_nameref_stack.size()) {
        mark_local_as_exported(name, frame);
    } else {
        cjsh_env::mark_exported(name);
    }
    return set_nameref_in_frame(name, target, frame);
}

bool VariableManager::accepts_first_target(const std::string& name, const std::string& value,
                                           bool global, bool evaluates) {
    const bool is_global = global || local_nameref_stack.empty();
    auto& references = is_global ? global_nameref_variables : local_nameref_stack.back();
    const auto reference = references.find(name);
    if (reference == references.end() || !reference->second.empty()) {
        return true;
    }
    const std::string target = normalize_nameref_target(value);
    ParsedArrayReference parsed;
    if (!evaluates &&
        (target.empty() || (name != value && parse_array_reference(target, parsed)))) {
        return true;
    }
    if (is_global && writable(name)) {
        (void)unset_global_binding(name);
    }
    return false;
}

std::string VariableManager::nameref_source(const std::string& name, bool global) const {
    if (!global) {
        return is_nameref(name)        ? get_nameref_target(name)
               : variable_is_set(name) ? get_variable_value(name)
                                       : std::string{};
    }
    const auto it = global_nameref_variables.find(name);
    return it != global_nameref_variables.end() ? it->second : get_global_scalar_value(name);
}

bool VariableManager::set_nameref(const std::string& name, const std::string& target,
                                  bool force_global) {
    return set_nameref_in_frame(name, target,
                                force_global || local_nameref_stack.empty()
                                    ? local_nameref_stack.size()
                                    : local_nameref_stack.size() - 1);
}

bool VariableManager::set_nameref_in_frame(const std::string& name, const std::string& target,
                                           size_t frame) {
    if (!is_valid_identifier(name) || name == target || !writable(name)) {
        return false;
    }
    const std::string normalized_target = normalize_nameref_target(target);
    ParsedArrayReference parsed;
    if (!normalized_target.empty() && !parse_array_reference(normalized_target, parsed)) {
        return false;
    }

    if (frame < local_nameref_stack.size()) {
        if (find_local_frame(name) != frame) {
            inherit_export(name);
        }
        local_nameref_stack[frame][name] = normalized_target;
        (void)local_variable_stack[frame].erase(name);
        (void)local_array_stack[frame].erase(name);
        (void)local_associative_array_stack[frame].erase(name);
        // The environment gets the name that a reference holds, as in Bash.
        if (!normalized_target.empty() && is_exported_local(name, frame)) {
            (void)cjsh_env::set_process_env(name.c_str(), normalized_target.c_str(), 1);
        }
    } else {
        global_nameref_variables[name] = normalized_target;
        // This also keeps the export attribute.
        replace_global_scalar_with_array(name);
        if (!normalized_target.empty() && cjsh_env::is_marked_exported(name)) {
            if (auto* hidden = hidden_export(name, frame)) {
                *hidden = normalized_target;
            } else {
                (void)cjsh_env::set_process_env(name.c_str(), normalized_target.c_str(), 1);
            }
        }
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
    if (!config::dialect_policy().variables.namerefs) {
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

bool VariableManager::is_circular_nameref(const std::string& name) const {
    bool circular = false;
    if (is_nameref(name)) {
        (void)resolve_nameref_reference(name, &circular);
    }
    return circular;
}

size_t VariableManager::find_value_frame(const std::string& name) const {
    const size_t frame = find_local_frame(name);
    if (frame < local_nameref_stack.size() && !local_nameref_stack[frame].empty() &&
        config::dialect_policy().variables.namerefs) {
        const auto& references = local_nameref_stack[frame];
        if (const auto it = references.find(name); it != references.end() && !it->second.empty()) {
            return local_variable_stack.size();
        }
    }
    return frame;
}

bool VariableManager::prepare_circular_write(const std::string& name, bool array) {
    if (!is_valid_identifier(name)) {
        return false;
    }
    const auto reference = global_nameref_variables.find(name);
    if (reference == global_nameref_variables.end() || reference->second.empty()) {
        return writable(name);
    }
    if (!array || !writable(name)) {
        return false;
    }
    replace_nameref_with_array(name, true, true);
    return true;
}

void VariableManager::export_circular_target(const std::string& name, bool enable) {
    if (!selects_hidden_global(name)) {
        return;
    }
    if (!enable) {
        clear_export(name, true);
        return;
    }
    declare_global_unset(name);
    export_shadowed_global(name);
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

std::string VariableManager::declaration_target(const std::string& target, bool global) const {
    const std::string name = target.substr(0, target.find('['));
    const bool found = global                        ? global_nameref_variables.count(name) != 0
                       : local_nameref_stack.empty() ? is_nameref(name)
                                                     : local_nameref_stack.back().count(name) != 0;
    if (!found) {
        return target;
    }
    bool circular = false;
    std::string resolved = resolve_nameref_reference(target, &circular, global);
    return circular ? target : resolved;
}

bool VariableManager::unset_nameref(const std::string& name) {
    const size_t frame = find_local_frame(name);
    if (frame < local_variable_stack.size()) {
        unexport_local(name, frame);
        const bool removed = local_nameref_stack[frame].erase(name) > 0;
        if (removed && frame == local_variable_stack.size() - 1 && !config::is_posix_mode() &&
            !config::dialect_policy().variables.typeset_attributes) {
            // As in Bash, the name stays local without a value.
            (void)local_variable_stack[frame].emplace(name, std::nullopt);
        }
        show_caller_readonly(name, frame);
        return removed;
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

std::string VariableManager::resolve_nameref_reference(const std::string& reference, bool* circular,
                                                       bool global) const {
    if (!config::dialect_policy().variables.namerefs) {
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
        if (!parse_array_reference(current, parsed) ||
            (global ? global_nameref_variables.count(parsed.name) == 0
                    : !is_nameref(parsed.name))) {
            return current;
        }
        if (!visited.insert(parsed.name).second) {
            break;
        }

        std::string target = global ? global_nameref_variables.find(parsed.name)->second
                                    : get_nameref_target(parsed.name);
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
    // As in Bash, a cycle through an array element has no variable. This name is not valid.
    return original.find('[') == std::string::npos && current.find('[') != std::string::npos
               ? '[' + current
               : original;
}

std::string VariableManager::resolve_global_reference(const std::string& reference,
                                                      bool* circular) const {
    return resolve_nameref_reference(reference, circular, true);
}

std::vector<std::string> VariableManager::get_variable_names() const {
    std::unordered_set<std::string> name_set;
    if (const auto* params = config::active_profile().parameters) {
        for (const auto* name : params->listed) {
            if (variable_is_set(name)) {
                (void)name_set.insert(name);
            }
        }
    }

    for (const auto& scope : local_variable_stack) {
        for (const auto& entry : scope) {
            (void)name_set.insert(entry.first);
        }
    }
    for (const auto& scope : local_array_stack) {
        for (const auto& entry : scope) {
            (void)name_set.insert(entry.first);
        }
    }
    for (const auto& scope : local_associative_array_stack) {
        for (const auto& entry : scope) {
            (void)name_set.insert(entry.first);
        }
    }
    for (const auto& scope : local_nameref_stack) {
        for (const auto& entry : scope) {
            (void)name_set.insert(entry.first);
        }
    }

    for (const auto& entry : global_array_variables) {
        (void)name_set.insert(entry.first);
    }
    for (const auto& entry : global_associative_array_variables) {
        (void)name_set.insert(entry.first);
    }
    for (const auto& entry : global_nameref_variables) {
        (void)name_set.insert(entry.first);
    }
    for (const auto& entry : global_declared_unset) {
        (void)name_set.insert(entry);
    }
    if (config::dialect_policy().execution.try_blocks) {
        for (const auto* flag : {"TRY_BLOCK_ERROR", "TRY_BLOCK_INTERRUPT"}) {
            if (unset_dynamic_scalars_.count(flag) == 0) {
                (void)name_set.insert(flag);
            }
        }
    }

    if (shell) {
        const auto& env_vars = cjsh_env::env_vars();
        for (const auto& entry : env_vars) {
            (void)name_set.insert(entry.first);
        }
    }

    std::vector<std::string> names;
    names.reserve(name_set.size());
    for (const auto& name : name_set) {
        names.push_back(name);
    }
    return names;
}

std::string VariableManager::get_special_variable(const std::string& var_name) const {
    return parameter_utils::get_special_parameter_value(var_name);
}
