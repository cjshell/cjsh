/*
  parameter_bindings.cpp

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
#include <charconv>
#include <cstddef>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "arithmetic_evaluator.h"
#include "cjsh_filesystem.h"
#include "expansion_engine.h"
#include "flags.h"
#include "readonly_command.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"
#include "string_utils.h"

namespace {

void split_tied_value(VariableManager::IndexedArray& elements, const std::string& value,
                      char separator) {
    elements.clear();
    size_t begin = 0;
    long long index = 0;
    for (;;) {
        const size_t end = value.find(separator, begin);
        elements.emplace(index++, value.substr(begin, end - begin));
        if (end == std::string::npos) {
            return;
        }
        begin = end + 1;
    }
}

}  // namespace

std::optional<VariableManager::ParameterTie> VariableManager::parameter_tie(
    const std::string& name) const {
    return parameter_tie(name, find_local_frame(name));
}

std::optional<VariableManager::ParameterTie> VariableManager::parameter_tie(const std::string& name,
                                                                            size_t frame) const {
    // Explicit ties belong to their variable frame, even when a caller changes dialect.
    const size_t depth = frame < local_variable_stack.size() ? frame + 1 : 0;
    for (const auto& tie : parameter_ties_) {
        if (tie.depth == depth && (name == tie.scalar || name == tie.array) &&
            (!tie.special || config::active_profile().parameter_tie)) {
            return tie;
        }
    }
    if (const auto tie = config::active_profile().parameter_tie; depth == 0 && tie) {
        const auto [scalar, array] = tie(name);
        if (scalar) {
            return ParameterTie{scalar, array, 0, ':', true};
        }
    }
    return std::nullopt;
}

bool VariableManager::readonly_attribute(const std::string& name) const {
    if (!hides_special_parameter(name)) {
        if (config::is_identity_parameter(name)) {
            return readonly_manager_is_declared(name);
        }
        if (is_line_number(name) || name == "HISTCMD") {
            return true;
        }
    }
    return readonly_manager_is(name);
}

bool VariableManager::hides_special_parameter(std::string_view name) const {
    if (!config::dialect_policy().variables.typeset_attributes || local_attribute_stack.empty()) {
        return false;
    }
    const std::string key(name);
    const size_t frame = find_local_frame(key);
    return frame < local_attribute_stack.size() &&
           (attributes_for_frame(key, frame) & AttrOrdinary);
}

bool VariableManager::parameter_local(const std::string& name) const {
    if (const auto tie = parameter_tie(name); tie && tie->special) {
        return name == tie->scalar ? tie->scalar_local : tie->array_local;
    }
    return is_local_variable(name);
}

bool VariableManager::declare_special_parameter(const std::string& name) {
    // Both sides use the local value. Only the declared side changes its scope and export.
    const auto depth = local_variable_stack.size();
    auto pair = parameter_tie(name, depth);
    if (!depth || !pair || !pair->special) {
        return false;
    }
    const bool scalar = name == pair->scalar;
    for (auto& tie : parameter_ties_) {
        if (tie.depth == depth && tie.special && tie.scalar == pair->scalar) {
            if (scalar && !tie.scalar_local) {
                unexport_local(name, depth - 1);
            }
            (scalar ? tie.scalar_local : tie.array_local) = true;
            return true;
        }
    }
    pair->depth = depth;
    pair->scalar_local = scalar || parameter_local(pair->scalar);
    pair->array_local = !scalar || parameter_local(pair->array);
    const bool mirror = !scalar && is_exported(pair->scalar);
    local_variable_stack.back()[pair->scalar] = "";
    auto& array = local_array_stack.back()[pair->array];
    if (scalar) {
        array.emplace(0, "");
    }
    inherit_export(pair->scalar);
    if (mirror) {
        mark_local_as_exported(pair->scalar, depth - 1);
        export_local_value(pair->scalar, depth - 1, "");
    }
    apply_local_effect(pair->scalar);
    parameter_ties_.push_back(std::move(*pair));
    return true;
}

VariableManager::IndexedArray* VariableManager::special_array(const std::string& name,
                                                              bool writing) const {
    const auto tie = parameter_tie(name, local_variable_stack.size());
    if (!tie || !tie->special || name != tie->array) {
        return nullptr;
    }
    if (!writing && unset_dynamic_scalars_.count(tie->scalar) != 0 &&
        !has_global_scalar_binding(tie->scalar)) {
        return nullptr;
    }
    // A different dialect or a command prefix can change the scalar between Zsh calls.
    auto& entry = special_arrays_[name];
    if (entry.detached && !writing) {
        return nullptr;
    }
    entry.detached = false;
    const auto value = get_global_scalar_value(tie->scalar);
    if (entry.origin != value) {
        if (!value.empty() || cjsh_env::env_vars().count(tie->scalar) != 0 ||
            is_exported(tie->scalar)) {
            split_tied_value(entry.values, value, tie->separator);
        } else {
            entry.values.clear();
        }
        entry.origin = value;
    }
    return &entry.values;
}

void VariableManager::remove_parameter_tie(const ParameterTie& tie) {
    const auto it = std::find_if(
        parameter_ties_.begin(), parameter_ties_.end(),
        [&](const auto& item) { return item.depth == tie.depth && item.scalar == tie.scalar; });
    if (it != parameter_ties_.end()) {
        parameter_ties_.erase(it);
    }
}

void VariableManager::ParameterScope::save(const std::string& target) {
    if (mode == Mode::Persistent || (config::is_numeric_positional(target) &&
                                     target.find_first_not_of('0') != std::string::npos)) {
        return;
    }
    const std::string name = config::is_numeric_positional(target) ? "0" : target;
    // Zsh restores named prefixes. A positional spelling such as 00 changes $0
    // in this shell unless the prefix list also contains the literal name 0.
    const bool restore = mode == Mode::External || name == target;
    const auto previous = std::find_if(bindings.begin(), bindings.end(),
                                       [&](const auto& item) { return item.name == name; });
    if (previous != bindings.end()) {
        previous->restore |= restore;
        return;
    }
    auto& vm = variables;
    const size_t frame = vm.find_local_frame(name);
    const bool local = frame < vm.local_variable_stack.size();
    if (const auto tie = vm.parameter_tie(name); tie && !tie->global_special()) {
        vm.save_tied_prefix(*tie, name, ties);
        return;
    }
    auto& item = bindings.emplace_back(Binding{name, frame, {}});
    item.restore = restore;
    auto& value = item.value;
    const auto copy = [&](const auto& map, auto& slot) {
        if (const auto it = map.find(name); it != map.end()) {
            slot = it->second;
        }
    };
    if (local) {
        item.had_scalar = vm.local_variable_stack[frame].count(name) != 0;
        copy(vm.local_variable_stack[frame], value.scalar);
        const auto& env = vm.saved_env_stack[frame];
        item.saved_environment = std::any_of(
            env.begin(), env.end(), [&](const auto& entry) { return entry.first == name; });
    } else {
        copy(cjsh_env::env_vars(), value.scalar);
        value.declared_unset = vm.global_declared_unset.count(name) != 0;
    }
    copy(local ? vm.local_array_stack[frame] : vm.global_array_variables, value.indexed);
    copy(local ? vm.local_associative_array_stack[frame] : vm.global_associative_array_variables,
         value.associative);
    copy(local ? vm.local_nameref_stack[frame] : vm.global_nameref_variables, value.nameref);
    copy(local ? vm.local_attribute_stack[frame] : vm.global_variable_attributes, value.attributes);
    copy(local ? vm.local_display_stack[frame] : vm.global_display, value.display);
    value.declared_readonly = readonly_manager_is_declared(name);
    value.exported = local ? vm.is_exported_local(name, frame) : cjsh_env::is_marked_exported(name);
    if (const auto* env = std::getenv(name.c_str())) {
        value.process_value = env;
    }
}

void VariableManager::ParameterScope::export_parameters() {
    const auto export_scalar = [&](const std::string& name, size_t frame) {
        if (frame < variables.local_variable_stack.size()) {
            variables.mark_local_as_exported(name, frame);
        } else {
            cjsh_env::mark_exported(name);
        }
        (void)cjsh_env::set_process_env(name.c_str(), variables.export_value(name).c_str(), 1);
    };
    for (const auto& item : bindings) {
        const auto& name = item.name;
        if (variables.is_indexed_array(name) || variables.is_associative_array(name)) {
            (void)cjsh_env::unset_process_env(name);
        } else {
            export_scalar(name, item.frame);
        }
    }
    // Both names of a tied parameter export the scalar.
    for (const auto& backup : ties) {
        export_scalar(backup.tie.scalar, variables.find_local_frame(backup.tie.scalar));
    }
}

VariableManager::ParameterScope::~ParameterScope() {
    auto& vm = variables;
    const size_t depth = vm.local_variable_stack.size();
    for (auto& tie : ties) {
        if (mode == Mode::External) {
            // An external command receives a copy of the entire pair.
            tie.scalar = tie.array = true;
        }
        vm.restore_tied_prefix(tie);
    }
    // A new tie can include two prefix names. Remove it before restoring either name.
    for (const auto& item : bindings) {
        if (const auto tie = vm.parameter_tie(item.name); tie && !tie->special) {
            vm.remove_parameter_tie(*tie);
            (void)vm.unset_binding(tie->scalar == item.name ? tie->array : tie->scalar,
                                   tie->depth == 0 ? depth : tie->depth - 1);
        }
    }
    for (auto& item : bindings) {
        if (!item.restore) {
            continue;
        }
        const auto& name = item.name;
        auto& value = item.value;
        const size_t frame = item.frame;
        const auto clear_local = [&](size_t index, bool saved) {
            (void)vm.unset_binding(name, index);
            vm.local_variable_stack[index].erase(name);
            auto& readonly = vm.local_readonly_stack[index];
            readonly.erase(std::remove(readonly.begin(), readonly.end(), name), readonly.end());
            if (!saved) {
                auto& env = vm.saved_env_stack[index];
                env.erase(std::remove_if(env.begin(), env.end(),
                                         [&](const auto& entry) { return entry.first == name; }),
                          env.end());
            }
        };
        if (depth > 0 && frame != depth - 1 && vm.is_current_local_variable(name)) {
            clear_local(depth - 1, false);
        }
        if (frame >= depth) {
            swap_dialect_binding(name, value, true);
        } else {
            clear_local(frame, item.saved_environment);
            if (item.had_scalar) {
                vm.local_variable_stack[frame][name] = std::move(value.scalar);
            }
            const auto restore = [&](auto& map, auto& slot) {
                if (slot) {
                    map.emplace(name, std::move(*slot));
                }
            };
            restore(vm.local_array_stack[frame], value.indexed);
            restore(vm.local_associative_array_stack[frame], value.associative);
            restore(vm.local_nameref_stack[frame], value.nameref);
            restore(vm.local_attribute_stack[frame], value.attributes);
            restore(vm.local_display_stack[frame], value.display);
            if (value.exported) {
                vm.exported_locals_stack[frame].push_back(name);
            }
            if (value.declared_readonly) {
                vm.local_readonly_stack[frame].push_back(name);
            } else if (readonly_manager_is_declared(name)) {
                readonly_manager_clear(name);
            }
            if (value.process_value) {
                (void)cjsh_env::set_process_env(name.c_str(), value.process_value->c_str(), 1);
            } else {
                (void)cjsh_env::unset_process_env(name);
            }
        }
        cjsh_env::variable_changed(name);
    }
}

void VariableManager::save_tied_prefix(const ParameterTie& tie, const std::string& name,
                                       std::vector<TiedPrefix>& backups) {
    const size_t frame = find_local_frame(name);
    auto it = std::find_if(backups.begin(), backups.end(), [&](const auto& backup) {
        return backup.tie.depth == tie.depth && backup.tie.scalar == tie.scalar;
    });
    if (it == backups.end()) {
        const auto& arrays = tie.depth == 0 ? global_array_variables : local_array_stack[frame];
        const bool exported =
            tie.depth == 0 ? is_exported(tie.scalar) : is_exported_local(tie.scalar, frame);
        const auto array = arrays.find(tie.array);
        backups.push_back({tie, array != arrays.end() ? array->second : IndexedArray{}, exported});
        it = backups.end() - 1;
    }
    it->scalar |= name == tie.scalar;
    it->array |= name == tie.array;
}

void VariableManager::assign_tied_prefix(const ParameterTie& tie, const std::string& name,
                                         const std::string& value,
                                         std::vector<TiedPrefix>& backups) {
    const size_t frame = find_local_frame(name);
    save_tied_prefix(tie, name, backups);
    if (tie.depth == 0) {
        cjsh_env::mark_exported(tie.scalar);
    } else {
        mark_local_as_exported(tie.scalar, frame);
    }
    assign_parameter_tie(tie, frame, name, value, false);
}

void VariableManager::restore_tied_prefix(TiedPrefix& backup) {
    const auto& tie = backup.tie;
    const bool local = tie.depth != 0;
    const size_t frame = local ? tie.depth - 1 : local_variable_stack.size();
    if (!backup.exported) {
        if (local) {
            unexport_local(tie.scalar, frame);
        } else {
            cjsh_env::unmark_exported(tie.scalar);
        }
    }
    auto& arrays = local ? local_array_stack[frame] : global_array_variables;
    auto& array = arrays[tie.array];
    array = std::move(backup.elements);
    update_tied_scalar(tie, frame, array);
    if (config::active_profile().parameter_tie && !tie.special && backup.scalar != backup.array) {
        // Zsh restores only the names in the prefix. Keep no link to the removed partner.
        remove_parameter_tie(tie);
        (void)unset_binding(backup.scalar ? tie.array : tie.scalar, frame);
        auto& attrs = local ? local_attribute_stack[frame] : global_variable_attributes;
        attrs[backup.scalar ? tie.scalar : tie.array] |= AttrTied;
    }
}

void VariableManager::export_shadowed_tie(const ParameterTie& tie, size_t frame,
                                          const IndexedArray& array) const {
    const size_t visible = find_local_frame(tie.scalar);
    if (visible != frame && visible < local_variable_stack.size() &&
        is_exported_local(tie.scalar, visible)) {
        // Zsh exports the first element while a local scalar hides the tied scalar.
        const auto first = array.find(0);
        (void)cjsh_env::set_process_env(tie.scalar.c_str(),
                                        first == array.end() ? "" : first->second.c_str(), 1);
    }
}

void VariableManager::update_tied_scalar(const ParameterTie& tie, size_t frame,
                                         const IndexedArray& array) {
    std::string value;
    long long next = 0;
    for (const auto& [index, element] : array) {
        if (index >= static_cast<long long>(ExpansionEngine::MAX_EXPANSION_SIZE)) {
            throw SubscriptError(tie.array + ": array expansion exceeds the size limit");
        }
        if (index > next) {
            value.append(static_cast<size_t>(index - next), tie.separator);
        }
        value += element;
        next = index;
    }
    export_shadowed_tie(tie, frame, array);
    if (frame < local_variable_stack.size()) {
        if (tie.scalar == "PATH") {
            cjsh_filesystem::reset_path_hash();
        }
        auto& scalar = local_variable_stack[frame][tie.scalar];
        scalar = value;
        if (auto* hidden = hidden_export(tie.scalar, frame)) {
            if (is_exported_local(tie.scalar, frame)) {
                *hidden = apply_case(value, attributes_for_frame(tie.scalar, frame));
            }
        } else {
            export_local_value(tie.scalar, frame, value);
        }
    } else {
        store_global_scalar(tie.scalar, value);
        if (tie.special) {
            (void)unset_dynamic_scalars_.erase(tie.scalar);
            special_arrays_[tie.array].origin = value;
        }
    }
}

VariableManager::IndexedArray VariableManager::positional_array() const {
    IndexedArray array;
    long long index = 0;
    for (const auto& value : flags::get_positional_parameters()) {
        array.emplace_hint(array.end(), index++, value);
    }
    return array;
}

void VariableManager::finish_indexed_assignment(const std::string& name, size_t frame,
                                                IndexedArray& array) {
    normalize_unique_indexed_array(name, frame, array);
    const bool numeric = config::is_numeric_positional(name);
    if (numeric || (config::dialect_policy().variables.positional_parameters && name == "argv")) {
        std::vector<std::string> arguments;
        for (const auto& [index, value] : array) {
            if (index < 0 || static_cast<size_t>(index) >= ExpansionEngine::MAX_EXPANSION_SIZE ||
                static_cast<size_t>(index) >= arguments.max_size()) {
                throw SubscriptError("argv: array index overflow");
            }
            arguments.resize(static_cast<size_t>(index) + 1);
            arguments.back() = value;
        }
        if (!numeric) {
            if (frame < local_variable_stack.size()) {
                local_variable_stack[frame].erase(name);
                local_array_stack[frame].try_emplace(name);
            } else {
                unset_dynamic_scalars_.erase(name);
            }
        }
        flags::set_positional_parameters(arguments);
        return;
    }
    if (const auto tie = parameter_tie(name, frame); tie && name == tie->array) {
        update_tied_scalar(*tie, frame, array);
    }
}

void VariableManager::assign_parameter_tie(const ParameterTie& tie, size_t frame,
                                           const std::string& name, const std::string& value,
                                           bool append) {
    const bool local = frame < local_variable_stack.size();
    auto& array = tie.global_special()
                      ? special_arrays_[tie.array].values
                      : (local ? local_array_stack[frame] : global_array_variables)[tie.array];
    if (name == tie.array) {
        if (tie.global_special()) {
            special_arrays_[name].detached = false;
        }
        array = {{0, value}};
    } else {
        std::string previous;
        if (append) {
            previous = local ? local_variable_stack[frame][name].value_or("")
                             : get_global_scalar_value(name);
        }
        split_tied_value(array, transform_scalar(name, frame, previous, value, append),
                         tie.separator);
    }
    normalize_unique_indexed_array(name, frame, array);
    update_tied_scalar(tie, frame, array);
}

bool VariableManager::tie_parameters(const std::string& scalar, const std::string& array,
                                     char separator, bool local,
                                     const std::optional<std::string>& value, bool array_value) {
    const auto depth = local ? local_variable_stack.size() : 0;
    const auto frame = local ? depth - 1 : local_variable_stack.size();
    if (local) {
        if (const auto pair = parameter_tie(scalar, local_variable_stack.size());
            pair && pair->special) {
            if (pair->scalar != scalar || pair->array != array || pair->separator != separator) {
                return false;
            }
            declare_special_parameter(scalar);
            declare_special_parameter(array);
        }
    }
    const auto existing = parameter_tie(scalar, frame);
    if (existing && (existing->array != array || existing->scalar != scalar)) {
        return false;
    }
    if (existing && existing->special) {
        if (existing->separator != separator) {
            return false;
        }
        if (value) {
            assign_parameter_tie(*existing, frame, scalar, *value, false);
        }
        return true;
    }
    if (!existing && parameter_tie(array, frame)) {
        return false;
    }
    const bool fresh_local = local && !is_current_local_variable(scalar);
    auto initial = value;
    if (!fresh_local && !initial && !array_value && !existing) {
        if (local) {
            initial = get_variable_if_set(scalar);
        } else if (has_global_scalar_binding(scalar)) {
            initial = get_global_scalar_value(scalar);
        }
    }
    if (fresh_local) {
        declare_local_unset(scalar);
    }
    if (!declare_array_attribute(array, false, local, !local)) {
        return false;
    }
    if (existing) {
        for (auto& tie : parameter_ties_) {
            if (tie.depth == depth && tie.scalar == scalar) {
                tie.separator = separator;
            }
        }
    } else {
        parameter_ties_.push_back({scalar, array, depth, separator});
    }
    const ParameterTie tie{scalar, array, depth, separator};
    auto& elements = (local ? local_array_stack[frame] : global_array_variables).at(array);
    if (initial) {
        assign_parameter_tie(tie, frame, scalar, *initial, false);
    } else {
        if (!array_value && !existing) {
            elements.clear();
        }
        update_tied_scalar(tie, frame, elements);
    }
    return true;
}

VariableManager::DisplayState VariableManager::display_state(const std::string& name) const {
    return display_state(name, find_local_frame(name));
}

void VariableManager::set_display_format(const std::string& name, bool local,
                                         std::optional<size_t> width, std::optional<int> base) {
    const size_t frame = local ? find_local_frame(name) : local_variable_stack.size();
    auto& state =
        (frame < local_display_stack.size() ? local_display_stack[frame] : global_display)[name];
    if (width) {
        state.width = *width;
    }
    if (base) {
        state.base = *base;
    }
}

std::string VariableManager::export_value(const std::string& name) const {
    if (!config::dialect_policy().variables.typeset_attributes) {
        return get_variable_value(name);
    }
    return format_display_value(name, find_local_frame(name), get_declared_value(name), false);
}

std::string VariableManager::format_display_value(const std::string& name, size_t frame,
                                                  std::string value, bool padding) const {
    const auto attrs = attributes_for_frame(name, frame);
    if ((attrs & (AttrInteger | AttrJustify)) == 0) {
        return apply_case(std::move(value), attrs);
    }
    const auto state = display_state(name, frame);
    if ((attrs & AttrInteger) && state.base > 1 && state.base != 10) {
        long long number = 0;
        const auto result = std::from_chars(value.data(), value.data() + value.size(), number);
        if (result.ec == std::errc{} && result.ptr == value.data() + value.size()) {
            char digits[66];
            const auto end = std::to_chars(digits, digits + sizeof(digits), number, state.base).ptr;
            value = (number < 0 ? "-" : "") + std::to_string(state.base) + "#" +
                    string_utils::to_upper_copy(std::string(digits + (number < 0), end));
        }
    }
    if (padding && (attrs & AttrJustify) && state.width != 0) {
        const bool left = (attrs & AttrLeft) != 0;
        const bool zeros = (attrs & AttrZeros) != 0;
        if (left) {
            value.erase(0, value.find_first_not_of(zeros ? "0" : " \t"));
        }
        const size_t size = string_utils::character_count(value);
        if (size > state.width) {
            const auto offsets = string_utils::character_offsets(value);
            if (left) {
                value.resize(offsets[state.width]);
            } else {
                value.erase(0, offsets[size - state.width]);
            }
        } else if (size < state.width) {
            const auto start = value.find_first_not_of(" \t");
            if (left) {
                value.append(state.width - size, ' ');
            } else if (zeros && start != std::string::npos && value[start] >= '0' &&
                       value[start] <= '9') {
                value.insert(start, state.width - size, '0');
            } else {
                value.insert(0, state.width - size, ' ');
            }
        }
    }
    return apply_case(std::move(value), attrs);
}

std::string_view VariableManager::prompt_peer(std::string_view name) {
    const auto peer = config::active_profile().prompt_peer;
    return peer ? peer(name) : std::string_view{};
}

void VariableManager::write_prompt_peer(const std::string& name, const std::string& value,
                                        config::StickyDialectPtr dialect) {
    const auto frame = find_local_frame(name);
    if (frame < local_variable_stack.size()) {
        local_variable_stack[frame][name] = value;
        if (is_exported_local(name, frame)) {
            (void)cjsh_env::set_process_env(name.c_str(), value.c_str(), 1);
        }
    } else {
        cjsh_env::env_vars()[name] = value;
        cjsh_env::mirror_set_to_process_env(name, value);
        set_prompt_variable_dialect(name, std::move(dialect));
    }
}

void VariableManager::sync_prompt_peer(const std::string& name, const std::string& value,
                                       bool created) {
    const auto alias = prompt_peer(name);
    if (alias.empty()) {
        return;
    }
    // Each name has its own set flag. Both names share the prompt text.
    const std::string peer(alias);
    if (!variable_is_set(peer)) {
        return;
    }
    if (created && !is_current_local_variable(peer)) {
        saved_prompt_peers_.push_back({local_variable_stack.size(), peer, get_variable_value(peer),
                                       get_prompt_variable_dialect(peer)});
    }
    write_prompt_peer(peer, value, config::sticky_dialect_for_definitions());
}

std::string VariableManager::parameter_type(const std::string& name) const {
    if (shell && config::active_profile().modules) {
        auto type = shell->dialect_modules().describe_parameter(*this, name);
        if (!type.empty()) {
            return type;
        }
    }
    const auto tie = parameter_tie(name);
    const bool indexed = is_indexed_array(name);
    const bool associative = is_associative_array(name);
    const auto attrs = get_variable_attributes(name);
    if (!indexed && !associative && !variable_is_set(name)) {
        return {};
    }
    std::string type = "scalar";
    if (indexed) {
        type = "array";
    } else if (associative) {
        type = "association";
    } else if ((attrs & (AttrFloat | AttrExponent)) != 0) {
        type = "float";
    } else if ((attrs & AttrInteger) != 0 || is_dynamic_scalar(name) || is_line_number(name)) {
        type = "integer";
    }
    if (parameter_local(name)) {
        type += "-local";
    }
    if ((attrs & AttrLeft) != 0) {
        type += "-left";
    }
    if ((attrs & AttrRight) != 0) {
        type += "-right_blanks";
    }
    if ((attrs & AttrZeros) != 0) {
        type += "-right_zeros";
    }
    if ((attrs & AttrLowercase) != 0) {
        type += "-lower";
    }
    if ((attrs & AttrUppercase) != 0) {
        type += "-upper";
    }
    if (readonly_attribute(name)) {
        type += "-readonly";
    }
    if (attrs & AttrTag) {
        type += "-tag";
    }
    if (tie || (attrs & AttrTied) != 0) {
        type += "-tied";
    }
    if (is_exported(name)) {
        type += "-export";
    }
    if ((attrs & AttrUnique) != 0) {
        type += "-unique";
    }
    if (attrs & AttrHide) {
        type += "-hide";
    }
    if ((attrs & AttrHideValue) != 0) {
        type += "-hideval";
    }
    if (!hides_special_parameter(name) &&
        ((tie && tie->special) || is_dynamic_array(name) || is_dynamic_scalar(name) ||
         is_line_number(name) || config::is_terminal_dimension(name) ||
         config::is_identity_parameter(name) || !prompt_peer(name).empty() || name == "SPROMPT" ||
         name == "USERNAME" || name == "IFS" || name == "HISTSIZE" || name == "SAVEHIST")) {
        type += "-special";
    }
    return type;
}
