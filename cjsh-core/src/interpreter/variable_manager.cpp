/*
  variable_manager.cpp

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

#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_set>
#include <utility>
#include <vector>

#include "builtin.h"
#include "cjsh_filesystem.h"
#include "dialect_array_writer.h"
#include "dialect_services.h"
#include "error_out.h"
#include "flags.h"
#include "interpreter.h"
#include "interpreter_error.h"
#include "numeric_utils.h"
#include "parameter_utils.h"
#include "parser_utils.h"
#include "readonly_command.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"
#include "string_utils.h"
#include "variable_manager_internal.h"

using namespace cjsh::variable_detail;

namespace {

template <typename Frame>
auto saved_export(Frame& frame, const std::string& name) {
    const auto it = std::find_if(frame.begin(), frame.end(),
                                 [&](const auto& entry) { return entry.first == name; });
    return it == frame.end() ? nullptr : &it->second;
}

bool is_try_flag(std::string_view name) {
    return (name == "TRY_BLOCK_ERROR" || name == "TRY_BLOCK_INTERRUPT") &&
           config::dialect_policy().execution.try_blocks;
}

void reset_getopts_pos_if_optind(const std::string& name, std::string_view value) {
    if (name != "OPTIND") {
        return;
    }
    if (const auto parse = config::active_profile().parse_optind) {
        flags::positional_getopts() = {parse(value, false), 1};
        return;
    }
    int parsed_optind = 0;
    const bool valid = numeric_utils::parse_int_strict(value, parsed_optind) && parsed_optind > 0;
    // OPTIND is visible across selections. Reset the private scanner as well.
    flags::positional_getopts() = {valid ? static_cast<size_t>(parsed_optind) : 1U, 1};
    if (!valid || (parsed_optind == 1 && !config::dialect_policy().builtin.local_getopts)) {
        (void)cjsh_env::set_shell_variable_value("GETOPTS_POS", "1");
    }
}

}  // namespace

void VariableManager::push_scope() {
    local_variable_stack.push_back(std::move(recycled_local_scalars_));
    recycled_local_scalars_.clear();
    (void)local_array_stack.emplace_back();
    (void)local_associative_array_stack.emplace_back();
    (void)local_nameref_stack.emplace_back();
    (void)local_attribute_stack.emplace_back();
    (void)local_display_stack.emplace_back();
    (void)local_readonly_stack.emplace_back();
    (void)exported_locals_stack.emplace_back();
    (void)saved_env_stack.emplace_back();
}

void VariableManager::save_local_options(bool include_posix_mode) {
    const size_t depth = function_scope_depth();
    const auto dialect_depth = config::dialect_scope_depth();
    if (!local_restores_.empty() && local_restores_.back().depth == depth &&
        local_restores_.back().option_depth) {
        if (*local_restores_.back().option_depth <= dialect_depth) {
            return;
        }
        // A narrower block already restored its own options.
        local_restores_.pop_back();
    }
    local_restores_.push_back(
        {depth, dialect_depth, [include_posix_mode, options = shell->capture_option_snapshot()] {
             if (include_posix_mode) {
                 config::set_posix_mode(false);
             }
             shell->restore_local_options(options);
         }});
}

void VariableManager::restore_at_scope_exit(std::function<void()> restore) {
    local_restores_.push_back({function_scope_depth(), std::nullopt, std::move(restore)});
}

void VariableManager::pop_scope() {
    if (config::active_profile().history && shell) {
        shell->dialect_history().restore_scope(function_scope_depth());
    }
    if (!parameter_ties_.empty()) {
        const size_t depth = local_variable_stack.size();
        parameter_ties_.erase(std::remove_if(parameter_ties_.begin(), parameter_ties_.end(),
                                             [depth](const auto& tie) {
                                                 return tie.depth != 0 && tie.depth == depth;
                                             }),
                              parameter_ties_.end());
    }
    if (!saved_env_stack.empty()) {
        for (const auto& [var_name, old_value] : saved_env_stack.back()) {
            if (old_value) {
                (void)cjsh_env::set_process_env(var_name.c_str(), old_value->c_str(), 1);
            } else {
                (void)cjsh_env::unset_process_env(var_name);
            }
        }
        saved_env_stack.pop_back();
    }

    if (!exported_locals_stack.empty()) {
        exported_locals_stack.pop_back();
    }

    if (!local_variable_stack.empty()) {
        local_variable_stack.back().clear();
        if (local_variable_stack.back().bucket_count() > recycled_local_scalars_.bucket_count()) {
            recycled_local_scalars_ = std::move(local_variable_stack.back());
        }
        local_variable_stack.pop_back();
    }
    if (!local_array_stack.empty()) {
        local_array_stack.pop_back();
    }
    if (!local_associative_array_stack.empty()) {
        local_associative_array_stack.pop_back();
    }
    if (!local_nameref_stack.empty()) {
        local_nameref_stack.pop_back();
    }
    if (!local_attribute_stack.empty()) {
        local_attribute_stack.pop_back();
    }
    if (!local_display_stack.empty()) {
        local_display_stack.pop_back();
    }
    if (!local_readonly_stack.empty()) {
        for (const auto& name : local_readonly_stack.back()) {
            readonly_manager_clear(name);
        }
        local_readonly_stack.pop_back();
    }
    while (!hidden_readonly_.empty() &&
           hidden_readonly_.back().first > local_variable_stack.size()) {
        readonly_manager_set(hidden_readonly_.back().second);
        hidden_readonly_.pop_back();
    }
    while (!local_restores_.empty() && local_restores_.back().depth > function_scope_depth()) {
        auto saved = std::move(local_restores_.back());
        local_restores_.pop_back();
        if (!saved.option_depth || *saved.option_depth == config::dialect_scope_depth()) {
            saved.apply();
        }
    }
    while (!saved_prompt_peers_.empty() &&
           saved_prompt_peers_.back().depth > local_variable_stack.size()) {
        auto& prompt = saved_prompt_peers_.back();
        write_prompt_peer(prompt.name, prompt.value, std::move(prompt.dialect));
        saved_prompt_peers_.pop_back();
    }
    while (!saved_getopts_pos_stack_.empty() &&
           saved_getopts_pos_stack_.back().depth > local_variable_stack.size()) {
        auto saved = std::move(saved_getopts_pos_stack_.back());
        saved_getopts_pos_stack_.pop_back();
        if (const auto parse = config::dialect_profile(saved.dialect).parse_optind) {
            flags::positional_getopts() = {parse(get_variable_if_set("OPTIND").value_or("1"), true),
                                           1};
        } else if (saved.position) {
            (void)cjsh_env::set_shell_variable_value("GETOPTS_POS", *saved.position);
        } else {
            (void)cjsh_env::unset_shell_variable_value("GETOPTS_POS");
        }
    }
    while (!effective_locals_.empty() &&
           effective_locals_.back().first > local_variable_stack.size()) {
        const std::string name = std::move(effective_locals_.back().second);
        effective_locals_.pop_back();
        cjsh_env::variable_changed(name);
    }
}

void VariableManager::apply_local_effect(const std::string& name) {
    if (cjsh_env::variable_has_effect(name)) {
        effective_locals_.emplace_back(local_variable_stack.size(), name);
        cjsh_env::variable_changed(name);
    }
}

void VariableManager::shadow_readonly(const std::string& name) {
    hidden_readonly_.emplace_back(local_variable_stack.size(), name);
    readonly_manager_clear(name);
}

void VariableManager::mark_readonly(const std::string& name) {
    const size_t frame = find_local_frame(name);
    if (frame < local_readonly_stack.size() && !readonly_manager_is_declared(name)) {
        local_readonly_stack[frame].push_back(name);
    }
    readonly_manager_set(name);
}

std::string VariableManager::write_target_name(const std::string& target) const {
    ParsedArrayReference parsed;
    const std::string resolved = resolve_nameref_reference(target);
    return parse_array_reference(resolved, parsed) ? parsed.name : resolved;
}

// readonly covers every write path (namerefs, declare, loops, arithmetic, builtins),
// so check it where values are stored.
bool VariableManager::writable(const std::string& name, const char* command_name) const {
    if (config::active_profile().modules && shell &&
        shell->dialect_modules().parameter(name, false) == DialectModules::Parameter::Autoload &&
        !is_local_variable(name)) {
        (void)shell->dialect_modules().parameter(name);
    }
    if (config::active_profile().editor && shell &&
        shell->dialect_editor().parameter_type(name).find("readonly") != std::string_view::npos &&
        !is_local_variable(name)) {
        print_error({ErrorType::INVALID_ARGUMENT, command_name, name + ": readonly variable", {}});
        return false;
    }
    if (!readonly_manager_is_declared(name) &&
        (!config::is_readonly_dialect_variable(name) || hides_special_parameter(name))) {
        return true;
    }
    print_error({ErrorType::INVALID_ARGUMENT, command_name, name + ": readonly variable", {}});
    return false;
}

void VariableManager::set_local_variable(const std::string& name, const std::string& value) {
    if (local_variable_stack.empty()) {
        (void)assign_variable(name, value, false);
        return;
    }

    const size_t top = local_variable_stack.size() - 1;
    if ((!local_nameref_stack[top].empty() && local_nameref_stack[top].count(name) != 0) ||
        parameter_tie(name, top)) {
        (void)assign_variable(name, value);
        return;
    }
    if ((local_array_stack[top].empty() || local_array_stack[top].count(name) == 0) &&
        (local_associative_array_stack[top].empty() ||
         local_associative_array_stack[top].count(name) == 0)) {
        if (!writable(name)) {
            return;
        }
        const auto [local, created] = local_variable_stack[top].try_emplace(name);
        if (created) {
            inherit_export(name);
            save_local_getopts_pos(name);
        }
        auto& slot = local->second;
        const std::string current = slot ? *slot : std::string{};
        auto next = transform_scalar(name, top, current, value, false);
        reset_getopts_pos_if_optind(name, next);
        slot = std::move(next);
        sync_prompt_peer(name, *slot, created);
        if (shell && shell->get_shell_option(ShellOption::Allexport)) {
            mark_local_as_exported(name);
        }
        export_local_value(name, top, *slot);
        return;
    }
    (void)assign_scalar_in_frame(name, value, false, top);
}

void VariableManager::declare_local_unset(const std::string& name, bool hide_special) {
    if (local_variable_stack.empty() || !is_valid_identifier(name)) {
        return;
    }
    if (is_current_local_variable(name) ||
        (!hide_special && config::active_profile().parameter_tie &&
         declare_special_parameter(name))) {
        return;
    }
    if (config::dialect_policy().variables.positional_parameters && name == "argv") {
        local_array_stack.back().try_emplace(name);
        flags::set_positional_parameters({});
        return;
    }
    local_variable_stack.back().emplace(name, config::dialect_policy().variables.typeset_attributes
                                                  ? std::optional<std::string>{std::string{}}
                                                  : std::nullopt);
    sync_prompt_peer(name, {}, true);
    inherit_export(name);
    save_local_getopts_pos(name);
    if (!config::active_profile().parse_optind) {
        reset_getopts_pos_if_optind(name, std::string_view{});
    }
}

void VariableManager::save_local_getopts_pos(const std::string& name) {
    if (name != "OPTIND" || local_variable_stack.empty()) {
        return;
    }
    const size_t depth = local_variable_stack.size();
    if (!saved_getopts_pos_stack_.empty() && saved_getopts_pos_stack_.back().depth == depth) {
        return;
    }
    saved_getopts_pos_stack_.push_back(
        {depth, config::shell_dialect(), get_variable_if_set("GETOPTS_POS")});
}

// Bash inherits the export attribute. Zsh hides the outer environment entry until return.
void VariableManager::inherit_export(const std::string& name) {
    const size_t frame = local_variable_stack.size() - 1;
    const size_t outer = find_local_frame(name, frame);
    if (outer < local_variable_stack.size()
            ? is_exported_local(name, outer)
            : (cjsh_env::process_env_may_have(name) && getenv(name.c_str()) != nullptr) ||
                  (config::dialect_policy().variables.retain_local_export &&
                   cjsh_env::is_marked_exported(name))) {
        if (config::dialect_policy().variables.typeset_attributes) {
            if (const auto* value = std::getenv(name.c_str())) {
                saved_env_stack[frame].emplace_back(name, std::string(value));
                (void)unsetenv(name.c_str());
            }
        } else {
            mark_local_as_exported(name, frame);
        }
    }
}

bool VariableManager::is_exported_local(const std::string& name, size_t frame) const {
    const auto& exported = exported_locals_stack[frame];
    return std::find(exported.begin(), exported.end(), name) != exported.end();
}

void VariableManager::export_local_value(const std::string& name, size_t frame,
                                         const std::string& value) const {
    if (is_exported_local(name, frame)) {
        if (config::dialect_policy().variables.typeset_attributes) {
            (void)cjsh_env::set_process_env(
                name.c_str(), format_display_value(name, frame, value, false).c_str(), 1);
        } else {
            (void)cjsh_env::set_process_env(name.c_str(), value.c_str(), 1);
        }
    }
}

// Remove the export attribute of a local and restore the environment that it hides.
void VariableManager::unexport_local(const std::string& name, size_t frame) {
    auto& saved = saved_env_stack[frame];
    const auto binding = std::find_if(saved.begin(), saved.end(),
                                      [&](const auto& entry) { return entry.first == name; });
    if (binding == saved.end()) {
        return;
    }
    const bool keep_hidden = config::dialect_policy().variables.keep_local_shadow;
    if (!keep_hidden && binding->second) {
        (void)cjsh_env::set_process_env(name.c_str(), binding->second->c_str(), 1);
    } else {
        (void)cjsh_env::unset_process_env(name);
    }
    if (!keep_hidden) {
        saved.erase(binding);
    }
    auto& exported = exported_locals_stack[frame];
    exported.erase(std::remove(exported.begin(), exported.end(), name), exported.end());
}

void VariableManager::declare_global_unset(const std::string& name) {
    if (!is_valid_identifier(name) ||
        (config::dialect_policy().variables.positional_parameters &&
         (name == "argv" || is_dynamic_array(name) || is_dynamic_scalar(name)))) {
        return;
    }
    if (!has_global_value(name) && get_global_array(name) == nullptr &&
        get_global_associative_array(name) == nullptr &&
        global_nameref_variables.count(name) == 0) {
        if (config::dialect_policy().variables.typeset_attributes) {
            (void)assign_global_variable(name, "");
            return;
        }
        (void)global_declared_unset.insert(name);
    }
}

bool VariableManager::is_declared_unset(const std::string& name, bool force_global) const {
    if (!force_global) {
        const size_t frame = find_local_frame(name);
        if (frame < local_variable_stack.size()) {
            const auto& scalars = local_variable_stack[frame];
            const auto it = scalars.find(name);
            return it != scalars.end() && !it->second.has_value();
        }
    }
    return global_declared_unset.count(name) != 0;
}

bool VariableManager::has_global_value(const std::string& name) const {
    return is_dynamic_scalar(name) || lookup_global_scalar(name, false).is_set;
}

// The frame of a global binding. More functions can be active when it returns.
static constexpr size_t kGlobalFrame = static_cast<size_t>(-1);

std::vector<VariableManager::HidingBinding> VariableManager::take_hiding_bindings(
    const std::string& name) {
    std::vector<HidingBinding> bindings;
    const auto take = [&](auto& map, auto& slot) {
        if (const auto it = map.find(name); it != map.end()) {
            slot = std::move(it->second);
            (void)map.erase(it);
        }
    };
    const size_t scopes = local_variable_stack.size();
    for (size_t frame = 0; frame <= scopes; ++frame) {
        HidingBinding binding;
        binding.frame = frame < scopes ? frame : kGlobalFrame;
        if (frame < scopes) {
            take(local_variable_stack[frame], binding.scalar);
        }
        take(frame < scopes ? local_array_stack[frame] : global_array_variables, binding.indexed);
        take(frame < scopes ? local_associative_array_stack[frame]
                            : global_associative_array_variables,
             binding.associative);
        if (binding.scalar || binding.indexed || binding.associative) {
            bindings.push_back(std::move(binding));
        }
    }
    return bindings;
}

void VariableManager::restore_hiding_bindings(const std::string& name,
                                              std::vector<HidingBinding> bindings) {
    for (auto& binding : bindings) {
        const size_t frame = binding.frame;
        if (binding.scalar) {
            local_variable_stack[frame].insert_or_assign(name, std::move(*binding.scalar));
        }
        if (binding.indexed) {
            (frame != kGlobalFrame ? local_array_stack[frame] : global_array_variables)
                .insert_or_assign(name, std::move(*binding.indexed));
        }
        if (binding.associative) {
            (frame != kGlobalFrame ? local_associative_array_stack[frame]
                                   : global_associative_array_variables)
                .insert_or_assign(name, std::move(*binding.associative));
        }
    }
}

VariableManager::TempScalarSnapshot VariableManager::bind_temporary_scalar(const std::string& name,
                                                                           const std::string& value,
                                                                           bool mirror_export) {
    TempScalarSnapshot snapshot;
    snapshot.name = name;
    snapshot.mirror_export = mirror_export;
    const size_t frame =
        local_variable_stack.empty() ? static_cast<size_t>(-1) : find_local_frame(name);
    if (frame < local_variable_stack.size()) {
        snapshot.local_frame = frame;
        auto& scalars = local_variable_stack[frame];
        const auto it = scalars.find(name);
        if (it != scalars.end() && it->second.has_value()) {
            snapshot.had_value = true;
            snapshot.old_value = *it->second;
        }
        scalars[name] = value;
        const auto& exported = exported_locals_stack[frame];
        if (mirror_export && !exported.empty() &&
            std::find(exported.begin(), exported.end(), name) != exported.end()) {
            const char* old_env = getenv(name.c_str());
            if (old_env != nullptr) {
                snapshot.had_process_env = true;
                snapshot.old_process_env = old_env;
            }
            (void)cjsh_env::set_process_env(name.c_str(), value.c_str(), 1);
        }
        return snapshot;
    }
    if (shell) {
        auto& env_vars = cjsh_env::env_vars();
        const auto it = env_vars.find(name);
        if (it != env_vars.end()) {
            snapshot.had_value = true;
            snapshot.old_value = it->second;
        }
        const char* old_env = mirror_export ? getenv(name.c_str()) : nullptr;
        if (old_env != nullptr) {
            snapshot.had_process_env = true;
            snapshot.old_process_env = old_env;
        }
        env_vars[name] = value;
        if (snapshot.had_process_env) {
            (void)cjsh_env::set_process_env(name.c_str(), value.c_str(), 1);
        }
    }
    return snapshot;
}

void VariableManager::restore_temporary_scalar(const TempScalarSnapshot& snapshot) {
    if (snapshot.local_frame < local_variable_stack.size()) {
        auto& scalars = local_variable_stack[snapshot.local_frame];
        if (snapshot.had_value) {
            scalars[snapshot.name] = snapshot.old_value;
        } else {
            scalars[snapshot.name] = std::nullopt;
        }
        const auto& exported = exported_locals_stack[snapshot.local_frame];
        if (snapshot.mirror_export && !exported.empty() &&
            std::find(exported.begin(), exported.end(), snapshot.name) != exported.end()) {
            if (snapshot.had_process_env) {
                (void)cjsh_env::set_process_env(snapshot.name.c_str(),
                                                snapshot.old_process_env.c_str(), 1);
            } else {
                (void)cjsh_env::unset_process_env(snapshot.name);
            }
        }
        return;
    }
    if (shell) {
        auto& env_vars = cjsh_env::env_vars();
        if (snapshot.had_value) {
            env_vars[snapshot.name] = snapshot.old_value;
        } else {
            (void)env_vars.erase(snapshot.name);
        }
        if (snapshot.had_process_env) {
            (void)cjsh_env::set_process_env(snapshot.name.c_str(), snapshot.old_process_env.c_str(),
                                            1);
        }
    }
}

void VariableManager::set_environment_variable(const std::string& name, const std::string& value) {
    if (const auto tie = parameter_tie(name, local_variable_stack.size())) {
        assign_parameter_tie(*tie, local_variable_stack.size(), name, value, false);
        return;
    }
    if (is_assignable_dynamic_scalar(name)) {
        long long parsed = 0;
        if (!value.empty() && shell != nullptr && shell->get_interpreter() != nullptr) {
            try {
                parsed = shell->get_interpreter()->evaluate_arithmetic_expression(value);
            } catch (...) {
                parsed = 0;
            }
        }
        if (name == "SECONDS") {
            seconds_origin_ = std::chrono::steady_clock::now();
            seconds_offset_ = parsed;
        } else if (const auto* params = config::active_profile().parameters;
                   params && params->writable_subshell && name == params->writable_subshell) {
            subshell_level_ = parsed;
        } else if (name == "RANDOM") {
            random_state_ = static_cast<std::uint32_t>(parsed);
            last_random_ = 0;
        }
        return;
    }
    if (shell) {
        if (global_variable_attributes.empty() && !config::is_terminal_dimension(name)) {
            store_global_scalar(name, value);
        } else {
            store_global_scalar(
                name, transform_scalar(name, local_variable_stack.size(), {}, value, false));
        }
    }
}

// A shadowing local saves the exported value that it must restore on return.
std::optional<std::string>* VariableManager::hidden_export(const std::string& name, size_t frame) {
    const auto depth = saved_env_stack.size();
    for (size_t i = frame < depth ? frame + 1 : 0; i < depth; ++i) {
        if (auto* saved = saved_export(saved_env_stack[i], name)) {
            return saved;
        }
    }
    return nullptr;
}

void VariableManager::store_global_scalar(const std::string& name, const std::string& stored) {
    if (shell) {
        (void)global_declared_unset.erase(name);
        // Validate OPTIND before the new value becomes visible to a trap or a later command.
        reset_getopts_pos_if_optind(name, stored);
        auto& env_vars = cjsh_env::env_vars();
        env_vars[name] = stored;
        sync_prompt_peer(name, stored);
        if (name == "PATH") {
            cjsh_filesystem::reset_path_hash();
        }
        if (name == "PIPESTATUS" || name == "_") {
            cjsh_env::invalidate_special_var_cache();
        }
        const auto attrs = config::dialect_policy().variables.typeset_attributes
                               ? attributes_for_frame(name, local_variable_stack.size())
                               : AttrNone;
        if (auto* hidden = hidden_export(name, local_variable_stack.size())) {
            const bool exported = *hidden || cjsh_env::is_marked_exported(name);
            if (exported && config::dialect_policy().variables.export_shadowed_globals) {
                update_global_export(name, &stored);
            } else if (exported) {
                *hidden =
                    config::dialect_policy().variables.typeset_attributes
                        ? format_display_value(name, local_variable_stack.size(), stored, false)
                        : stored;
            }
        } else if (attrs & (AttrLowercase | AttrUppercase | AttrInteger)) {
            cjsh_env::mirror_set_to_process_env(
                name, format_display_value(name, local_variable_stack.size(), stored, false));
        } else {
            cjsh_env::mirror_set_to_process_env(name, stored);
        }

        // A scalar replaces any array or nameref of the same name. Most scripts have none.
        if (!global_array_variables.empty()) {
            (void)global_array_variables.erase(name);
        }
        if (!global_associative_array_variables.empty()) {
            (void)global_associative_array_variables.erase(name);
        }
        if (!global_nameref_variables.empty()) {
            (void)global_nameref_variables.erase(name);
        }
        record_global_variable_write(name);
    }
}

void VariableManager::record_global_variable_write(std::string_view name) {
    if (name.empty()) {
        return;
    }
    const char first = name.front();
    if (first == 'P') {
        if (name == "PIPESTATUS") {
            pipestatus_from_executor_ = false;
            return;
        }
        if (name == "PS0" || name == "PS1" || name == "PS2" || name == "PROMPT_COMMAND" ||
            name == "PROMPT" || name == "PROMPT2") {
            set_prompt_variable_dialect(name, config::sticky_dialect_for_definitions());
        }
        return;
    }
    if (first == 'R' && (name == "RPROMPT" || name == "RPS1")) {
        set_prompt_variable_dialect(name, config::sticky_dialect_for_definitions());
    }
}

bool VariableManager::assign_variable(const std::string& target, const std::string& value,
                                      bool append, bool expand_subscript) {
    if (config::is_numeric_positional(target)) {
        if (target.find_first_not_of('0') == std::string::npos) {
            auto& zero = cjsh_env::env_vars()["0"];
            zero = append ? zero + value : value;
            return true;
        }
        return assign_parameter_range(target, target, {{value, std::nullopt, append}}, false,
                                      false);
    }
    if (config::dialect_policy().variables.dense_arrays && append && is_indexed_array(target)) {
        return assign_array_literal(target, {{value, std::nullopt, false}}, true);
    }
    if (is_valid_identifier(target)) {
        if (!has_any_nameref()) {
            const size_t frame = local_variable_stack.empty() ? 0 : find_local_frame(target);
            return assign_scalar_in_frame(target, value, append, frame);
        }
        if (!is_nameref(target)) {
            const size_t frame = local_variable_stack.empty() ? 0 : find_local_frame(target);
            return assign_scalar_in_frame(target, value, append, frame);
        }
        if (get_nameref_target(target).empty()) {
            if (append) {
                return false;
            }
            const size_t frame = local_variable_stack.empty() ? local_variable_stack.size()
                                                              : find_local_frame(target);
            return set_nameref(target, value, frame >= local_variable_stack.size());
        }
    }
    bool circular = false;
    std::string resolved_target = resolve_nameref_reference(target, &circular);
    if (circular) {
        return false;
    }
    ParsedArrayReference parsed;
    if (!parse_array_reference(resolved_target, parsed)) {
        return false;
    }

    const size_t frame = local_variable_stack.empty() ? 0 : find_local_frame(parsed.name);
    const bool local_scope = frame < local_variable_stack.size();
    if (parsed.has_index) {
        return assign_array_element_value(parsed.name, parsed.index, value, append, local_scope,
                                          expand_subscript);
    }

    return assign_scalar_in_frame(parsed.name, value, append, frame);
}

bool VariableManager::append_to_variable(const std::string& target, std::string_view suffix) {
    if (config::active_profile().parameter_tie || !parameter_ties_.empty()) {
        return assign_variable(target, std::string(suffix), true);
    }
    if (!has_any_nameref() && is_valid_identifier(target) && shell &&
        local_variable_stack.empty() && global_associative_array_variables.empty() &&
        global_array_variables.empty() && global_variable_attributes.empty() &&
        !is_assignable_dynamic_scalar(target) && !config::is_terminal_dimension(target)) {
        auto& env_vars = cjsh_env::env_vars();
        const auto it = env_vars.find(target);
        if (it != env_vars.end()) {
            it->second.append(suffix);
            if (target == "PATH") {
                cjsh_filesystem::reset_path_hash();
            }
            cjsh_env::mirror_set_to_process_env(target, it->second);
            record_global_variable_write(target);
            return true;
        }
    }
    std::string resolved_target = resolve_nameref_reference(target);
    ParsedArrayReference parsed;
    if (!parse_array_reference(resolved_target, parsed) || parsed.has_index || !shell ||
        is_local_variable(parsed.name) || get_global_associative_array(parsed.name) != nullptr ||
        get_global_array(parsed.name) != nullptr || !has_global_scalar_binding(parsed.name) ||
        attributes_for_frame(parsed.name, local_variable_stack.size()) != AttrNone ||
        is_assignable_dynamic_scalar(parsed.name)) {
        return assign_variable(target, std::string(suffix), true);
    }
    auto& value = cjsh_env::env_vars()[parsed.name];
    value.append(suffix);
    if (parsed.name == "PATH") {
        cjsh_filesystem::reset_path_hash();
    }
    cjsh_env::mirror_set_to_process_env(parsed.name, value);
    if (!global_nameref_variables.empty()) {
        (void)global_nameref_variables.erase(parsed.name);
    }
    record_global_variable_write(parsed.name);
    return true;
}

bool VariableManager::assign_global_variable(const std::string& target, const std::string& value,
                                             bool append) {
    if (is_valid_identifier(target) && is_nameref(target) && get_nameref_target(target).empty()) {
        if (append) {
            return false;
        }
        return set_nameref(target, value, true);
    }
    bool circular = false;
    std::string resolved_target = resolve_nameref_reference(target, &circular);
    if (circular) {
        return false;
    }
    ParsedArrayReference parsed;
    if (!parse_array_reference(resolved_target, parsed)) {
        return false;
    }

    if (parsed.has_index) {
        return assign_array_element_value(parsed.name, parsed.index, value, append, false);
    }

    return assign_scalar_value(parsed.name, value, append, false);
}

void VariableManager::set_unassigned_attribute(const std::string& name, size_t frame, bool enable) {
    auto& attributes = frame < local_attribute_stack.size() ? local_attribute_stack[frame]
                                                            : global_variable_attributes;
    if (enable) {
        attributes[name] |= AttrUnassigned;
    } else if (const auto it = attributes.find(name); it != attributes.end()) {
        it->second = static_cast<std::uint16_t>(it->second & ~AttrUnassigned);
    }
}

bool VariableManager::is_local_variable(const std::string& name) const {
    return find_local_frame(name) < local_variable_stack.size();
}

bool VariableManager::is_current_local_variable(const std::string& name) const {
    return !local_variable_stack.empty() &&
           find_local_frame(name) == local_variable_stack.size() - 1;
}

std::vector<std::string> VariableManager::get_current_local_names() const {
    std::set<std::string> names;
    const auto add = [&](const auto& scopes) {
        for (const auto& entry : scopes.back()) {
            (void)names.insert(entry.first);
        }
    };
    if (!local_variable_stack.empty()) {
        add(local_variable_stack);
        add(local_array_stack);
        add(local_associative_array_stack);
        add(local_nameref_stack);
    }
    return {names.begin(), names.end()};
}

void VariableManager::declare_local(const std::string& name, bool inherit) {
    if (config::dialect_policy().variables.inherit_local_attributes && shell &&
        shell->get_shell_option(ShellOption::LocalvarInherit)) {
        inherit = true;
    }
    if (!inherit || local_variable_stack.empty()) {
        declare_local_unset(name);
        return;
    }
    const std::uint16_t attributes = get_variable_attributes(name);
    const size_t frame = find_local_frame(name);
    const bool local = frame < local_variable_stack.size();
    const auto* associative =
        local ? get_local_associative_array(name) : get_global_associative_array(name);
    const auto* indexed = local ? get_local_array(name) : get_global_array(name);
    if (associative != nullptr) {
        AssociativeArray copy = *associative;
        local_associative_array_stack.back().insert_or_assign(name, std::move(copy));
        inherit_export(name);
        record_array_write(name, local_variable_stack.size() - 1);
    } else if (indexed != nullptr) {
        IndexedArray copy = *indexed;
        local_array_stack.back().insert_or_assign(name, std::move(copy));
        inherit_export(name);
        record_array_write(name, local_variable_stack.size() - 1);
    } else {
        const bool reference = config::dialect_policy().variables.local_nameref && is_nameref(name);
        const auto value = reference ? get_nameref_target(name) : get_variable_if_set(name);
        declare_local_unset(name);
        if (value && (!reference || !value->empty())) {
            set_local_variable(name, *value);
        }
    }
    if (attributes != AttrNone) {
        local_attribute_stack.back()[name] = attributes;
    }
    if ((attributes & (AttrFloat | AttrExponent | AttrInteger | AttrJustify)) != 0) {
        local_display_stack.back()[name] = display_state(name, frame);
    }
}

void VariableManager::declare_local_value(const std::string& name) {
    if (local_variable_stack.empty() || !is_valid_identifier(name) ||
        is_current_local_variable(name)) {
        return;
    }
    // Copying a binding performs no assignment, even for a readonly value or under set -a.
    auto value = get_variable_if_set(name);
    declare_local_unset(name);
    local_variable_stack.back()[name] = std::move(value);
}

bool VariableManager::unset_local_variable(const std::string& name) {
    const size_t frame = find_local_frame(name);
    if (frame == local_variable_stack.size()) {
        return false;
    }

    return unset_binding(name, frame);
}

bool VariableManager::unset_binding(const std::string& name, size_t frame) {
    if (frame == local_variable_stack.size()) {
        return unset_global_binding(name);
    }
    if (config::dialect_policy().variables.keep_local_shadow ||
        frame == local_variable_stack.size() - 1 ||
        (config::dialect_policy().variables.local_unset && shell &&
         shell->get_shell_option(ShellOption::LocalvarUnset))) {
        local_variable_stack[frame][name] = std::nullopt;
    } else {
        (void)local_variable_stack[frame].erase(name);
    }
    if (config::dialect_policy().variables.retain_local_export && is_exported_local(name, frame)) {
        (void)cjsh_env::unset_process_env(name);
    } else {
        unexport_local(name, frame);
    }
    (void)local_array_stack[frame].erase(name);
    (void)local_associative_array_stack[frame].erase(name);
    (void)local_nameref_stack[frame].erase(name);
    (void)local_attribute_stack[frame].erase(name);
    (void)local_display_stack[frame].erase(name);
    reset_getopts_pos_if_optind(name, std::string_view{});
    return true;
}

bool VariableManager::unset_variable(const std::string& target, bool* invalid_subscript,
                                     bool expand_subscript) {
    bool circular = false;
    std::string resolved_target = resolve_nameref_reference(target, &circular);
    if (circular) {
        return false;
    }
    if (resolved_target != target) {
        return unset_variable(resolved_target, invalid_subscript, expand_subscript);
    }
    ParsedArrayReference parsed;
    if (!parse_array_reference(target, parsed) || !writable(parsed.name, "unset")) {
        return false;
    }

    if (config::active_profile().prompt_peer && !parsed.has_index &&
        !prompt_peer(parsed.name).empty() && variable_is_set(parsed.name)) {
        sync_prompt_peer(parsed.name, {});
    }
    const bool local_scope = is_local_variable(parsed.name);

    if (!local_scope && !parsed.has_index && parsed.name == "NUMERIC" &&
        config::active_profile().editor && shell &&
        shell->dialect_editor().has_parameter(parsed.name)) {
        shell->dialect_editor().unset_numeric();
        return true;
    }
    if (!local_scope && module_association(parsed.name)) {
        if (parsed.has_index) {
            return write_module_table(parsed.name,
                                      normalize_associative_key(parsed.index, expand_subscript),
                                      std::nullopt);
        }
        shell->dialect_modules().hide_parameter(parsed.name);
        return true;
    }
    if (!local_scope && !parsed.has_index) {
        if (const auto* writer = dynamic_array_writer(parsed.name); writer && writer->unset) {
            return writer->unset(parsed.name);
        }
    }
    if (parsed.has_index) {
        const bool declared_unset = is_declared_unset(parsed.name, false);
        set_unassigned_attribute(
            parsed.name, local_scope ? find_local_frame(parsed.name) : local_variable_stack.size(),
            false);
        // An associative array can have the keys @ and *.
        AssociativeArray* associative = local_scope ? get_local_associative_array(parsed.name)
                                                    : get_global_associative_array(parsed.name);
        if (config::dialect_policy().variables.dense_arrays && associative == nullptr) {
            const std::string_view index = trim_ascii_view(parsed.index);
            if (index.size() >= 2 && ((index.front() == '\'' && index.back() == '\'') ||
                                      (index.front() == '"' && index.back() == '"'))) {
                const std::string_view key = index.substr(1, index.size() - 2);
                long long numeric_key = 0;
                const auto parsed_key =
                    std::from_chars(key.data(), key.data() + key.size(), numeric_key);
                const bool numeric = !key.empty() && parsed_key.ec == std::errc{} &&
                                     parsed_key.ptr == key.data() + key.size() && numeric_key >= 0;
                if (!numeric && (variable_is_set(parsed.name) || declared_unset)) {
                    print_error({ErrorType::INVALID_ARGUMENT,
                                 "unset",
                                 parsed.name + ": assignment to invalid subscript range",
                                 {}});
                    if (invalid_subscript != nullptr) {
                        *invalid_subscript = true;
                    }
                    return false;
                }
            }
        }
        if (associative != nullptr) {
            return associative->erase(normalize_associative_key(parsed.index, expand_subscript));
        }
        IndexedArray* array =
            local_scope ? get_local_array(parsed.name) : get_global_array(parsed.name);
        if (config::dialect_policy().variables.dense_arrays) {
            try {
                if (array != nullptr || parsed.name == "argv") {
                    return assign_parameter_range(parsed.name, parsed.index,
                                                  {{"", std::nullopt, false}}, false, local_scope,
                                                  true);
                }
                if (!is_dynamic_array(parsed.name) && variable_is_set(parsed.name)) {
                    return assign_array_element_value(parsed.name, parsed.index, "", false,
                                                      local_scope, false);
                }
            } catch (const InterpreterError& error) {
                if (error.kind != InterpreterError::Kind::InputAbort) {
                    throw;
                }
                print_error(
                    {ErrorType::INVALID_ARGUMENT, "unset", parsed.name + ": " + error.what(), {}});
                if (invalid_subscript != nullptr) {
                    *invalid_subscript = true;
                }
                return false;
            }
            return true;
        }
        const bool join = is_array_join_index(parsed.index);
        if (array != nullptr && join) {
            array->clear();
            finish_indexed_assignment(parsed.name, find_local_frame(parsed.name), *array);
            return true;
        }
        if (array == nullptr && config::dialect_policy().variables.report_missing_subscript &&
            (variable_is_set(parsed.name) || declared_unset)) {
            // Element 0 of a scalar is the scalar.
            if (!join && evaluate_array_index_expression(parsed.index) == 0) {
                return unset_variable(parsed.name, invalid_subscript);
            }
            print_error({ErrorType::INVALID_ARGUMENT,
                         "unset",
                         parsed.name + ": not an array variable",
                         {}});
            if (invalid_subscript != nullptr) {
                *invalid_subscript = true;
            }
            return false;
        }
        if (join) {
            return unset_variable(parsed.name, invalid_subscript);
        }
        bool out_of_bounds = false;
        const auto index = evaluate_array_index_expression(parsed.index, array, &out_of_bounds);
        if (out_of_bounds && config::dialect_policy().variables.reports_bad_subscripts) {
            const std::string message = "[" + parsed.index + "]: bad array subscript";
            print_error({ErrorType::INVALID_ARGUMENT, "unset", message, {}});
            if (invalid_subscript != nullptr) {
                *invalid_subscript = true;
            }
            return false;
        }
        if (array && index && parameter_tie(parsed.name)) {
            if (auto it = array->find(*index); it != array->end()) {
                it->second.clear();
                finish_indexed_assignment(parsed.name, find_local_frame(parsed.name), *array);
            }
            return true;
        }
        return array != nullptr && index && array->erase(*index) > 0;
    }

    if (config::dialect_policy().variables.positional_parameters && parsed.name == "argv") {
        flags::set_positional_parameters({});
        if (local_scope) {
            return unset_local_variable(parsed.name);
        }
        unset_dynamic_scalars_.insert(parsed.name);
        return true;
    }
    if (const auto tie = parameter_tie(parsed.name)) {
        const auto& other = parsed.name == tie->array ? tie->scalar : tie->array;
        if (config::active_profile().parameter_tie && readonly_manager_is(other)) {
            const size_t frame = find_local_frame(parsed.name);
            auto& array = tie->global_special() ? *special_array(tie->array, true)
                                                : (frame < local_array_stack.size()
                                                       ? local_array_stack[frame]
                                                       : global_array_variables)[tie->array];
            array.clear();
            update_tied_scalar(*tie, frame, array);
            (void)unset_binding(parsed.name, frame);
            if (!config::execute_command || shell->get_interpreter()->trace_indirection_depth()) {
                throw InterpreterError(other + ": readonly variable",
                                       InterpreterError::Kind::InputAbort);
            }
            shell->get_interpreter()->abandon_line();
            print_error({ErrorType::INVALID_ARGUMENT, "unset", other + ": readonly variable", {}});
            return true;
        }
        if (!writable(other, "unset")) {
            if (invalid_subscript != nullptr) {
                *invalid_subscript = true;
            }
            return false;
        }
        if (tie->global_special()) {
            (void)unset_dynamic_scalars_.insert(tie->scalar);
            (void)special_arrays_.erase(tie->array);
            remove_global_scalar_binding(tie->scalar);
            return true;
        }
        const size_t frame = find_local_frame(parsed.name);
        if (tie->special && !tie->array_local) {
            // The outer array had no local declaration to restore after the unset.
            special_arrays_[tie->array].detached = true;
        }
        export_shadowed_tie(*tie, frame, {});
        remove_parameter_tie(*tie);
        (void)unset_binding(other, frame);
        if (local_scope && config::active_profile().parameter_tie && !tie->special &&
            parsed.name == tie->array) {
            // Unsetting the array side of a local tie leaves an empty local array.
            (void)unset_binding(parsed.name, frame);
            local_array_stack[frame].try_emplace(parsed.name);
            return true;
        }
    }
    return unset_binding(parsed.name, find_local_frame(parsed.name));
}

bool VariableManager::unset_global_binding(const std::string& name) {
    bool removed = false;
    if (is_assignable_dynamic_scalar(name) || is_line_number(name) || name == "COMP_WORDBREAKS" ||
        is_try_flag(name) ||
        (config::active_profile().default_parameter &&
         config::active_profile().default_parameter(name) && !parameter_tie(name))) {
        (void)unset_dynamic_scalars_.insert(name);
        removed = true;
    }
    if (name == "PIPESTATUS") {
        pipestatus_from_executor_ = false;
    }
    clear_prompt_variable_dialect(name);
    if (global_declared_unset.erase(name) > 0) {
        removed = true;
    }
    (void)global_variable_attributes.erase(name);
    (void)global_display.erase(name);
    if (global_array_variables.erase(name) > 0) {
        removed = true;
    }
    if (global_associative_array_variables.erase(name) > 0) {
        removed = true;
    }
    if (global_nameref_variables.erase(name) > 0) {
        removed = true;
    }
    removed = has_global_scalar_binding(name) || removed;
    remove_global_scalar_binding(name);
    reset_getopts_pos_if_optind(name, std::string_view{});
    return removed;
}

void VariableManager::export_shadowed_global(const std::string& name) {
    cjsh_env::mark_exported(name);
    // Only scalars and the names held by references go into the environment.
    const bool reference = global_nameref_variables.count(name) != 0;
    const auto& globals = reference ? global_nameref_variables : cjsh_env::env_vars();
    if (const auto it = globals.find(name); it != globals.end()) {
        update_global_export(name, &it->second);
    }
}

void VariableManager::update_global_export(const std::string& name, const std::string* value) {
    for (size_t frame = 0; frame < saved_env_stack.size(); ++frame) {
        auto* saved = saved_export(saved_env_stack[frame], name);
        if (!saved) {
            continue;
        }
        *saved = value ? std::optional{*value} : std::nullopt;
        // A bare local inherits export but leaves the outer process value visible.
        // An assigned local, even an empty string, supplies its own process value.
        const auto& locals = local_variable_stack[frame];
        const auto scalar = locals.find(name);
        if (scalar == locals.end() || scalar->second) {
            return;
        }
    }
    if (value) {
        (void)cjsh_env::set_process_env(name.c_str(), value->c_str(), 1);
    } else {
        (void)cjsh_env::unset_process_env(name);
    }
}

void VariableManager::mark_local_as_exported(const std::string& name) {
    const size_t frame = find_local_frame(name);
    if (frame < local_variable_stack.size()) {
        mark_local_as_exported(name, frame);
    }
}

void VariableManager::mark_local_as_exported(const std::string& name, size_t frame) {
    if (is_exported_local(name, frame)) {
        return;
    }
    // Raw getenv here: variable manager mirrors process env.
    auto& saved = saved_env_stack[frame];
    if (!config::dialect_policy().variables.keep_local_shadow || !saved_export(saved, name)) {
        const char* old_value = getenv(name.c_str());
        saved.emplace_back(
            name, old_value == nullptr ? std::nullopt : std::optional<std::string>{old_value});
    }
    exported_locals_stack[frame].push_back(name);
}

size_t VariableManager::saved_export_count() const {
    return saved_env_stack.empty() ? 0 : saved_env_stack.back().size();
}

void VariableManager::correct_saved_export(const std::string& name, size_t first,
                                           const std::optional<std::string>& previous) {
    for (size_t i = first; i < saved_export_count(); ++i) {
        auto& [saved_name, saved_value] = saved_env_stack.back()[i];
        if (saved_name == name) {
            saved_value = previous;
            if (const auto value = get_variable_if_set(name)) {
                (void)cjsh_env::set_process_env(name.c_str(), value->c_str(), 1);
            }
        }
    }
}

bool VariableManager::is_exported(const std::string& name) const {
    const size_t frame = find_local_frame(name);
    if (frame < local_variable_stack.size()) {
        return is_exported_local(name, frame);
    }
    // Raw getenv here: variable manager mirrors process env.
    return cjsh_env::is_marked_exported(name) ||
           (cjsh_env::process_env_may_have(name) && getenv(name.c_str()) != nullptr);
}

void VariableManager::clear_export(const std::string& name, bool force_global) {
    const size_t frame = force_global ? local_variable_stack.size() : find_local_frame(name);
    if (frame < local_variable_stack.size()) {
        unexport_local(name, frame);
        return;
    }
    if (auto* hidden = hidden_export(name, frame)) {
        if (config::dialect_policy().variables.export_shadowed_globals) {
            update_global_export(name, nullptr);
        } else {
            hidden->reset();
        }
        cjsh_env::forget_exported(name);
        return;
    }
    cjsh_env::unmark_exported(name);
}

bool VariableManager::in_function_scope() const {
    return !local_variable_stack.empty();
}

VariableManager::ScalarLookupView VariableManager::find_plain_scalar_ptr(
    const std::string& name) const {
    if (is_line_number(name) || is_dynamic_scalar(name) || is_dynamic_array(name) ||
        has_any_nameref() ||
        (config::active_profile().editor && shell && shell->dialect_editor().has_parameter(name)) ||
        (config::dialect_policy().variables.typeset_attributes &&
         (is_indexed_array(name) || is_associative_array(name) ||
          (get_variable_attributes(name) &
           (AttrLowercase | AttrUppercase | AttrInteger | AttrJustify)) != 0))) {
        return {};
    }
    for (size_t depth = local_variable_stack.size(); depth > 0; --depth) {
        const size_t frame = depth - 1;
        const auto& scalars = local_variable_stack[frame];
        if (!scalars.empty()) {
            if (const auto binding = scalars.find(name); binding != scalars.end()) {
                return {binding->second ? &*binding->second : nullptr, true};
            }
        }
        const auto& associative = local_associative_array_stack[frame];
        if (!associative.empty()) {
            if (const auto binding = associative.find(name); binding != associative.end()) {
                return {binding->second.find("0"), true};
            }
        }
        const auto& arrays = local_array_stack[frame];
        if (!arrays.empty()) {
            if (const auto binding = arrays.find(name); binding != arrays.end()) {
                const auto it = binding->second.find(0);
                return {it == binding->second.end() ? nullptr : &it->second, true};
            }
        }
    }
    if (shell) {
        const auto& variables = cjsh_env::env_vars();
        if (const auto it = variables.find(name); it != variables.end()) {
            return {&it->second, true};
        }
    }
    if (!global_array_variables.empty()) {
        if (const auto* array = get_global_array(name)) {
            const auto it = array->find(0);
            if (it != array->end()) {
                return {&it->second, true};
            }
            return {};
        }
    }
    if (!global_associative_array_variables.empty()) {
        if (const auto* array = get_global_associative_array(name)) {
            const std::string* value = array->find("0");
            return {value, value != nullptr};
        }
    }
    if (!cjsh_env::process_env_may_have(name) && !is_try_flag(name)) {
        return {nullptr, true};
    }
    return {};
}

bool VariableManager::assign_numeric_variable(const std::string& name, long long value) {
    if (parameter_tie(name) ||
        (config::active_profile().editor && shell && shell->dialect_editor().has_parameter(name))) {
        return assign_variable(name, std::to_string(value));
    }
    if (config::dialect_policy().variables.typeset_attributes && is_valid_identifier(name) &&
        (is_indexed_array(name) || is_associative_array(name) ||
         (!variable_is_set(name) && !is_declared_unset(name)))) {
        if (!assign_variable(name, std::to_string(value))) {
            return false;
        }
        const bool local = is_local_variable(name);
        set_variable_attribute(name, AttrInteger, true, local, !local);
        return true;
    }
    if (config::dialect_policy().variables.typeset_attributes &&
        (get_variable_attributes(name) & (AttrFloat | AttrExponent | AttrInteger | AttrJustify)) !=
            0) {
        return assign_variable(name, std::to_string(value));
    }
    char buffer[32];
    const auto [ptr, ec] = std::to_chars(buffer, buffer + sizeof(buffer), value);
    const size_t length =
        (ec == std::errc{}) ? static_cast<size_t>(ptr - buffer) : static_cast<size_t>(0);
    if (ec == std::errc{} && !has_any_nameref() && is_valid_identifier(name) &&
        !is_dynamic_scalar(name)) {
        if (!local_variable_stack.empty()) {
            const size_t frame = find_local_frame(name);
            if (frame < local_variable_stack.size()) {
                if (!writable(name)) {
                    return false;
                }
                auto& local_associative = local_associative_array_stack[frame];
                if (!local_associative.empty()) {
                    if (const auto it = local_associative.find(name);
                        it != local_associative.end()) {
                        it->second["0"].assign(buffer, length);
                        return true;
                    }
                }
                auto& local_arrays = local_array_stack[frame];
                if (!local_arrays.empty()) {
                    if (const auto it = local_arrays.find(name); it != local_arrays.end()) {
                        it->second[0].assign(buffer, length);
                        return true;
                    }
                }
                auto& scalar = local_variable_stack[frame][name];
                if (!scalar) {
                    scalar.emplace();
                }
                scalar->assign(buffer, length);
                reset_getopts_pos_if_optind(name, std::string_view(buffer, length));
                export_local_value(name, frame, *scalar);
                return true;
            }
        }
        if (!writable(name)) {
            return false;
        }
        if (shell) {
            auto& env_vars = cjsh_env::env_vars();
            if (const auto it = env_vars.find(name); it != env_vars.end()) {
                it->second.assign(buffer, length);
                reset_getopts_pos_if_optind(name, std::string_view(buffer, length));
                if (name == "PIPESTATUS" || name == "_") {
                    cjsh_env::invalidate_special_var_cache();
                }
                cjsh_env::mirror_set_to_process_env(name, it->second);
                record_global_variable_write(name);
                return true;
            }
            if (!global_associative_array_variables.empty()) {
                if (const auto it = global_associative_array_variables.find(name);
                    it != global_associative_array_variables.end()) {
                    it->second["0"].assign(buffer, length);
                    record_global_variable_write(name);
                    return true;
                }
            }
            if (!global_array_variables.empty()) {
                if (const auto it = global_array_variables.find(name);
                    it != global_array_variables.end()) {
                    it->second[0].assign(buffer, length);
                    record_global_variable_write(name);
                    return true;
                }
            }
            (void)global_declared_unset.erase(name);
            auto& slot = env_vars[name];
            slot.assign(buffer, length);
            reset_getopts_pos_if_optind(name, std::string_view(buffer, length));
            if (name == "PIPESTATUS" || name == "_") {
                cjsh_env::invalidate_special_var_cache();
            }
            cjsh_env::mirror_set_to_process_env(name, slot);
            record_global_variable_write(name);
        }
        return true;
    }

    const std::string value_str =
        (ec == std::errc{}) ? std::string(buffer, length) : std::to_string(value);
    return assign_variable(name, value_str, false);
}

VariableManager::VariableLookup VariableManager::lookup_variable(const std::string& name,
                                                                 bool include_value,
                                                                 bool format) const {
    // a subscript such as A[$r], where r names A[$r], looks itself up again.
    struct DepthGuard {
        size_t& depth;
        explicit DepthGuard(size_t& value) : depth(++value) {
        }
        ~DepthGuard() {
            --depth;
        }
        DepthGuard(const DepthGuard&) = delete;
        DepthGuard& operator=(const DepthGuard&) = delete;
    } guard(lookup_depth_);
    if (lookup_depth_ > 64) {
        return {};
    }
    const bool zsh_scalar_arrays = config::uses_one_based_arrays();
    // LINENO is the line of the command that runs now, as POSIX requires.
    if (is_line_number(name)) {
        auto line = ActiveLineScope::current_line();
        if (line != 0 && config::dialect_policy().execution.function_relative_lines &&
            in_function_scope()) {
            --line;
        }
        return {include_value ? std::to_string(line) : std::string{}, true};
    }
    if (is_dynamic_scalar(name)) {
        return {include_value ? *read_dynamic_scalar(name) : std::string{}, true};
    }
    if (!config::dialect_policy().variables.typeset_attributes && !has_any_nameref() &&
        is_valid_identifier(name) && !is_dynamic_array(name)) {
        for (size_t depth = local_variable_stack.size(); depth > 0; --depth) {
            const size_t frame = depth - 1;
            const auto& scalars = local_variable_stack[frame];
            if (!scalars.empty()) {
                if (const auto binding = scalars.find(name); binding != scalars.end()) {
                    const std::string* val = binding->second ? &*binding->second : nullptr;
                    return {include_value && val != nullptr ? *val : std::string{}, val != nullptr};
                }
            }
            const auto& associative = local_associative_array_stack[frame];
            if (!associative.empty()) {
                if (const auto binding = associative.find(name); binding != associative.end()) {
                    const std::string* val = binding->second.find("0");
                    return {include_value && val != nullptr ? *val : std::string{}, val != nullptr};
                }
            }
            const auto& arrays = local_array_stack[frame];
            if (!arrays.empty()) {
                if (const auto binding = arrays.find(name); binding != arrays.end()) {
                    const auto it = binding->second.find(0);
                    const std::string* val = it == binding->second.end() ? nullptr : &it->second;
                    return {include_value && val != nullptr ? *val : std::string{}, val != nullptr};
                }
            }
        }
        if (shell) {
            const auto& variables = cjsh_env::env_vars();
            if (const auto it = variables.find(name); it != variables.end()) {
                return {include_value ? it->second : std::string{}, true};
            }
        }
        if (!global_array_variables.empty()) {
            if (const auto* array = get_global_array(name)) {
                const auto it = array->find(0);
                const bool found = it != array->end();
                if (include_value || found) {
                    return {include_value && found ? it->second : std::string{}, found};
                }
            }
        }
        if (!global_associative_array_variables.empty()) {
            if (const auto* array = get_global_associative_array(name)) {
                const std::string* value = array->find("0");
                const bool found = value != nullptr;
                if (include_value || found) {
                    return {include_value && found ? *value : std::string{}, found};
                }
            }
        }
        const char* value = cjsh_env::process_env_may_have(name) ? getenv(name.c_str()) : nullptr;
        return {include_value && value != nullptr ? value : "", value != nullptr};
    }
    std::string resolved_storage;
    std::string_view var_view = name;
    if (has_any_nameref() || (!name.empty() && (is_ascii_space_char(name.front()) ||
                                                is_ascii_space_char(name.back())))) {
        resolved_storage = resolve_nameref_reference(name);
        var_view = resolved_storage;
    }
    std::string_view parsed_name;
    std::string_view parsed_index;
    bool has_index = false;
    const bool indexed =
        var_view.find('[') != std::string_view::npos &&
        parse_array_reference_view(var_view, parsed_name, parsed_index, has_index) && has_index;
    std::string key_storage;
    const std::string& key = [&]() -> const std::string& {
        if (indexed) {
            key_storage.assign(parsed_name);
            return key_storage;
        }
        if (var_view.data() == name.data() && var_view.size() == name.size()) {
            return name;
        }
        return resolved_storage;
    }();

    const bool join = indexed && is_array_join_index(parsed_index);

    const bool scalar_slice = indexed && !join && config::dialect_policy().variables.dense_arrays;
    auto value_result = [include_value, scalar_slice](const std::string* value) -> VariableLookup {
        return {(include_value || scalar_slice) && value != nullptr ? *value : std::string{},
                value != nullptr};
    };
    auto indexed_value = [&](const IndexedArray& array) -> VariableLookup {
        if (!indexed && zsh_scalar_arrays) {
            return {include_value ? join_array_values(array) : std::string{}, true};
        }
        if (join) {
            return {include_value ? join_array_values(array) : std::string{}, !array.empty()};
        }
        bool out_of_bounds = false;
        const auto index =
            indexed ? evaluate_array_index_expression(parsed_index, &array, &out_of_bounds)
                    : std::optional<long long>{0};
        if (!index) {
            if (out_of_bounds && include_value &&
                config::dialect_policy().variables.reports_bad_subscripts) {
                print_error({ErrorType::RUNTIME_ERROR, key, "bad array subscript", {}});
            }
            return {};
        }
        const auto it = array.find(*index);
        return value_result(it == array.end() ? nullptr : &it->second);
    };
    auto associative_value = [&](const AssociativeArray& array) -> VariableLookup {
        if (!indexed && config::dialect_policy().variables.dense_arrays) {
            if (zsh_scalar_arrays) {
                return {include_value ? join_associative_values(array) : std::string{}, true};
            }
            if (array.empty()) {
                return {};
            }
            const auto entries = array.entries();
            return {include_value ? entries.front().second : std::string{}, true};
        }
        if (join) {
            return {include_value ? join_associative_values(array) : std::string{}, !array.empty()};
        }
        const std::string* value =
            array.find(indexed ? normalize_associative_key(
                                     parsed_index, !config::dialect_policy().variables.dense_arrays)
                               : "0");
        if (value == nullptr && include_value && indexed && parsed_index == "''") {
            print_error({ErrorType::RUNTIME_ERROR, key, "bad array subscript", {}});
        }
        return value_result(value);
    };
    const size_t frame = find_local_frame(key);
    auto scalar_element = [&](VariableLookup result) -> VariableLookup {
        if (include_value && format && config::dialect_policy().variables.typeset_attributes &&
            result.is_set) {
            result.value = format_display_value(key, frame, std::move(result.value), true);
        }
        if (!indexed || !result.is_set || join) {
            return result;
        }
        if (scalar_slice && shell && shell->get_interpreter()) {
            const auto offsets = string_utils::character_offsets(result.value);
            const auto size = static_cast<long long>(offsets.size() - 1);
            const auto selection =
                shell->get_interpreter()->subscript_range(parsed_index, size, {}, result.value);
            const auto [begin, end] = selection.bounds;
            const auto first = std::max(0LL, begin);
            const auto last = std::min(end, size - 1);
            if (first > last) {
                return {{}, selection.present};
            }
            const auto pos = offsets[static_cast<size_t>(first)];
            return {include_value
                        ? result.value.substr(pos, offsets[static_cast<size_t>(last + 1)] - pos)
                        : std::string{},
                    true};
        }
        const auto index = evaluate_array_index_expression(parsed_index);
        return index && *index == 0 ? result : VariableLookup{};
    };

    if (config::active_profile().editor && shell && frame == local_variable_stack.size()) {
        if (auto value = shell->dialect_editor().value(key)) {
            auto result = value_result(&*value);
            return indexed ? scalar_element(std::move(result)) : result;
        }
        if (key == "NUMERIC" && shell->dialect_editor().has_parameter(key)) {
            return {};
        }
    }
    if (key == "argv" && config::dialect_policy().variables.positional_parameters &&
        is_dynamic_array(key)) {
        return indexed_value(positional_array());
    }
    if (frame < local_variable_stack.size()) {
        const auto& associative = local_associative_array_stack[frame];
        if (const auto binding = associative.find(key); binding != associative.end()) {
            return associative_value(binding->second);
        }
        const auto& arrays = local_array_stack[frame];
        if (const auto binding = arrays.find(key); binding != arrays.end()) {
            return indexed_value(binding->second);
        }
        const auto& scalars = local_variable_stack[frame];
        const auto binding = scalars.find(key);
        auto result = value_result(
            binding == scalars.end() || !binding->second ? nullptr : &*binding->second);
        return scalar_element(std::move(result));
    }
    if (is_dynamic_array(key)) {
        const auto dyn = read_dynamic_array(key);
        IndexedArray tmp;
        for (size_t i = 0; i < dyn.size(); ++i) {
            tmp.emplace(static_cast<long long>(i), dyn[i]);
        }
        return indexed_value(tmp);
    }
    if (module_association(key)) {
        if (indexed && !join) {
            const auto value =
                module_table_value(key, normalize_associative_key(parsed_index, false));
            return {include_value && value ? *value : std::string{}, value.has_value()};
        }
        if (!include_value) {
            return {{}, true};
        }
        return associative_value(*module_table(key));
    }
    if (indexed) {
        if (const auto* array = get_global_associative_array(key)) {
            return associative_value(*array);
        }
        if (const auto* array = get_global_array(key)) {
            return indexed_value(*array);
        }
        return scalar_element(lookup_global_scalar(key, include_value || scalar_slice));
    }

    if (parameter_utils::is_named_special_parameter_name(key)) {
        if (key != "!") {
            return {include_value ? get_special_variable(key) : std::string{}, true};
        }
        // $! has no value before the first background job.
        std::string pid = get_special_variable(key);
        const bool is_set = !pid.empty();
        return {std::move(pid), is_set};
    }

    if (!key.empty() && std::all_of(key.begin(), key.end(),
                                    [](unsigned char ch) { return std::isdigit(ch) != 0; })) {
        VariableLookup positional;
        // Parameter zero is the invocation name. Other numeric parameters have
        // one authoritative store, including after set/shift inside functions.
        if (key == "0" || (config::dialect_policy().variables.positional_parameters &&
                           key.find_first_not_of('0') == std::string::npos)) {
            positional = lookup_global_scalar("0", include_value);
        } else {
            int number = 0;
            if (numeric_utils::parse_int_strict(key, number) && number > 0 &&
                static_cast<size_t>(number - 1) < flags::get_positional_parameter_count()) {
                positional.is_set = true;
                if (include_value) {
                    positional.value =
                        flags::get_positional_parameter(static_cast<size_t>(number - 1));
                }
            }
        }
        if (!include_value || !positional.value.empty() || key.size() == 1) {
            return positional;
        }
    }

    // A value read of a global array without element zero stays empty; the existing
    // presence check can still fall through to an environment binding of the same name.
    if (const auto* array = get_global_array(key)) {
        auto result = indexed_value(*array);
        if (include_value || result.is_set) {
            return result;
        }
    }
    if (const auto* array = get_global_associative_array(key)) {
        auto result = associative_value(*array);
        if (include_value || result.is_set) {
            return result;
        }
    }
    return scalar_element(lookup_global_scalar(key, include_value));
}

std::string VariableManager::get_declared_value(const std::string& name) const {
    return lookup_variable(name, true, false).value;
}

std::string VariableManager::get_variable_value(const std::string& var_name) const {
    return lookup_variable(var_name, true).value;
}

std::optional<std::string> VariableManager::get_variable_if_set(const std::string& var_name) const {
    auto result = lookup_variable(var_name, true);
    if (!result.is_set) {
        return std::nullopt;
    }
    return std::move(result.value);
}

bool VariableManager::variable_is_set(const std::string& var_name) const {
    return lookup_variable(var_name, false).is_set;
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

size_t VariableManager::find_local_frame(const std::string& name) const {
    return find_local_frame(name, local_variable_stack.size());
}

// Search the frames below LIMIT.
size_t VariableManager::find_local_frame(const std::string& name, size_t limit) const {
    for (size_t depth = limit; depth > 0; --depth) {
        const size_t frame = depth - 1;
        if ((!local_variable_stack[frame].empty() &&
             local_variable_stack[frame].count(name) != 0) ||
            (!local_array_stack[frame].empty() && local_array_stack[frame].count(name) != 0) ||
            (!local_associative_array_stack[frame].empty() &&
             local_associative_array_stack[frame].count(name) != 0) ||
            (!local_nameref_stack[frame].empty() && local_nameref_stack[frame].count(name) != 0)) {
            return frame;
        }
    }
    return local_variable_stack.size();
}

bool VariableManager::assign_scalar_value(const std::string& name, const std::string& value,
                                          bool append, bool local_scope) {
    const size_t frame = local_scope ? find_local_frame(name) : local_variable_stack.size();
    if (local_scope && frame == local_variable_stack.size()) {
        return false;
    }
    return assign_scalar_in_frame(name, value, append, frame);
}

bool VariableManager::assign_scalar_in_frame(const std::string& name, const std::string& value,
                                             bool append, size_t frame) {
    if (!writable(name)) {
        return false;
    }
    if (frame == local_variable_stack.size() && config::active_profile().editor && shell &&
        shell->dialect_editor().has_parameter(name)) {
        return shell->dialect_editor().assign(name, value, append);
    }
    if (frame == local_variable_stack.size() && module_association(name)) {
        throw InterpreterError(name + ": cannot assign a scalar to a special association",
                               InterpreterError::Kind::ListAbort);
    }
    if (config::dialect_policy().variables.positional_parameters && name == "argv") {
        return assign_array_literal(name, {{value, std::nullopt, false}}, append);
    }
    if (const auto tie = parameter_tie(name, frame)) {
        assign_parameter_tie(*tie, frame, name, value, append);
        return true;
    }
    if (config::dialect_policy().variables.dense_arrays && !append &&
        remove_array_binding(name, frame)) {
        if (frame < local_variable_stack.size()) {
            unexport_local(name, frame);
        } else {
            clear_export(name, true);
        }
    }
    if (frame >= local_variable_stack.size() && is_assignable_dynamic_scalar(name)) {
        const std::string current = append ? *read_dynamic_scalar(name) : std::string{};
        const std::string final_val = transform_assigned_value(name, frame, current, value, append);
        set_environment_variable(name, final_val);
        return true;
    }
    if (frame < local_variable_stack.size()) {
        auto& scalars = local_variable_stack[frame];
        if (const auto it = scalars.find(name); it != scalars.end()) {
            const std::string current = it->second ? *it->second : std::string{};
            auto next = transform_scalar(name, frame, current, value, append);
            reset_getopts_pos_if_optind(name, next);
            it->second = std::move(next);
            sync_prompt_peer(name, *it->second);
            if (name == "PATH") {
                cjsh_filesystem::reset_path_hash();
            }
            if (shell && shell->get_shell_option(ShellOption::Allexport)) {
                mark_local_as_exported(name);
            }
            export_local_value(name, frame, *it->second);
            return true;
        }
        auto* local_associative = find_array_binding(local_associative_array_stack[frame], name);
        if (local_associative != nullptr) {
            if (config::dialect_policy().variables.typeset_attributes) {
                (void)local_associative_array_stack[frame].erase(name);
            } else {
                auto& elem = (*local_associative)["0"];
                elem = transform_assigned_value(name, frame, elem, value, append);
                record_array_write(name, frame);
                return true;
            }
        }

        auto* local_array = find_array_binding(local_array_stack[frame], name);
        if (local_array != nullptr) {
            auto& elem = (*local_array)[0];
            elem = transform_assigned_value(name, frame, elem, value, append);
            record_array_write(name, frame);
            return true;
        }

        auto& scalar = scalars[name];
        const std::string current = scalar ? *scalar : std::string{};
        auto next = transform_scalar(name, frame, current, value, append);
        reset_getopts_pos_if_optind(name, next);
        scalar = std::move(next);
        sync_prompt_peer(name, *scalar, true);
        if (name == "PATH") {
            cjsh_filesystem::reset_path_hash();
        }
        export_local_value(name, frame, *scalar);
        return true;
    }

    const size_t global_frame = local_variable_stack.size();
    (void)global_declared_unset.erase(name);
    if (shell) {
        auto& env_vars = cjsh_env::env_vars();
        if (const auto it = env_vars.find(name); it != env_vars.end()) {
            store_global_scalar(name,
                                transform_scalar(name, global_frame, it->second, value, append));
            return true;
        }
    }

    AssociativeArray* global_associative = get_global_associative_array(name);
    if (global_associative != nullptr) {
        if (config::dialect_policy().variables.typeset_attributes) {
            (void)global_associative_array_variables.erase(name);
        } else {
            auto& elem = (*global_associative)["0"];
            elem = transform_assigned_value(name, global_frame, elem, value, append);
            record_global_variable_write(name);
            return true;
        }
    }

    IndexedArray* global_array = get_global_array(name);
    if (global_array != nullptr) {
        auto& elem = (*global_array)[0];
        elem = transform_assigned_value(name, global_frame, elem, value, append);
        record_global_variable_write(name);
        return true;
    }

    std::string current =
        has_global_scalar_binding(name) ? get_global_scalar_value(name) : std::string{};
    if (append && config::active_profile().prompt_peer && !prompt_peer(name).empty()) {
        current = get_variable_value(std::string(prompt_peer(name)));
    }
    const std::string final_value = transform_scalar(name, global_frame, current, value, append);
    store_global_scalar(name, final_value);
    return true;
}

VariableManager::VariableLookup VariableManager::lookup_global_scalar(const std::string& name,
                                                                      bool include_value) const {
    if (shell) {
        const auto& variables = cjsh_env::env_vars();
        const auto it = variables.find(name);
        if (it != variables.end()) {
            return {include_value ? it->second : std::string{}, true};
        }
    }
    // The first exported local saved the global process value, including its absence.
    if (!saved_env_stack.empty() && config::dialect_policy().variables.export_shadowed_globals) {
        for (const auto& frame : saved_env_stack) {
            if (const auto* saved = saved_export(frame, name)) {
                return {include_value && *saved ? **saved : std::string{}, saved->has_value()};
            }
        }
    }
    // Raw getenv here: variable manager mirrors process env.
    const char* value = cjsh_env::process_env_may_have(name) ? getenv(name.c_str()) : nullptr;
    // A scoped Zsh script can start after the session initialized its variables.
    if (value == nullptr && is_try_flag(name) && unset_dynamic_scalars_.count(name) == 0) {
        value = "-1";
    }
    if (value == nullptr && unset_dynamic_scalars_.count(name) == 0) {
        if (const auto lookup = config::active_profile().default_parameter) {
            if (const auto* initial = lookup(name)) {
                return {initial, true};
            }
        }
        if (const auto tie = parameter_tie(name, local_variable_stack.size());
            tie && tie->special && tie->scalar == name) {
            return {{}, true};
        }
    }
    return {include_value && value != nullptr ? value : "", value != nullptr};
}

bool VariableManager::has_global_scalar_binding(const std::string& name) const {
    return lookup_global_scalar(name, false).is_set;
}

std::string VariableManager::get_global_scalar_value(const std::string& name) const {
    return lookup_global_scalar(name, true).value;
}

void VariableManager::remove_global_scalar_binding(const std::string& name) {
    if (shell) {
        auto& env_vars = cjsh_env::env_vars();
        (void)env_vars.erase(name);
        if (name == "PIPESTATUS" || name == "_") {
            cjsh_env::invalidate_special_var_cache();
        }
    }

    if (auto* hidden = hidden_export(name, local_variable_stack.size())) {
        hidden->reset();
        cjsh_env::forget_exported(name);
    } else {
        cjsh_env::mirror_unset_from_process_env(name);
    }
}
