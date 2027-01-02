/*
  variable_arrays.cpp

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
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_set>
#include <utility>
#include <vector>

#include "arithmetic_evaluator.h"
#include "dialect_array_writer.h"
#include "error_out.h"
#include "expansion_engine.h"
#include "interpreter.h"
#include "interpreter_error.h"
#include "numeric_utils.h"
#include "parser_utils.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"
#include "string_utils.h"
#include "variable_manager_internal.h"

using namespace cjsh::variable_detail;

// Child processes get no value for a local array, also when it hides an exported variable.
// Until the first assignment, they get the value of the hidden variable, as in Bash.
void VariableManager::record_array_write(const std::string& name, size_t frame) {
    if (frame >= local_variable_stack.size()) {
        record_global_variable_write(name);
    } else if (is_exported_local(name, frame)) {
        (void)cjsh_env::unset_process_env(name);
    }
}

bool VariableManager::is_global_indexed_array(const std::string& name) const {
    return get_global_array(name) != nullptr || is_dynamic_array(name);
}

bool VariableManager::is_global_associative_array(const std::string& name) const {
    return global_associative_array_variables.count(name) != 0 || module_association(name);
}

void VariableManager::set_pipeline_status_array(const std::vector<int>& statuses) {
    // Internal status updates must never follow a user nameref.
    static const std::string name = "PIPESTATUS";
    global_nameref_variables.erase(name);
    global_associative_array_variables.erase(name);
    if (statuses.empty()) {
        global_array_variables.erase(name);
        remove_global_scalar_binding(name);
        pipestatus_from_executor_ = true;
        return;
    }
    // Most commands replace one status. Keep its node when no scalar needs removal.
    if (statuses.size() == 1 && pipestatus_from_executor_ &&
        !hidden_export(name, local_variable_stack.size())) {
        const auto it = global_array_variables.find(name);
        if (it != global_array_variables.end() && it->second.size() == 1 &&
            it->second.begin()->first == 0 && !cjsh_env::env_vars().count(name) &&
            !cjsh_env::process_env_may_have(name)) {
            it->second.begin()->second = std::to_string(statuses.front());
            return;
        }
    }
    auto& array = prepare_indexed_array(name, false, false);
    long long index = 0;
    for (int status : statuses) {
        array.emplace(index++, std::to_string(status));
    }
    pipestatus_from_executor_ = true;
}

bool VariableManager::assign_array_literal(const std::string& name,
                                           const std::vector<ArrayElement>& elements, bool append,
                                           bool force_global, bool initializing) {
    bool circular = false;
    const std::string resolved_name = force_global ? resolve_global_reference(name, &circular)
                                                   : resolve_nameref_reference(name, &circular);
    if (circular) {
        const GlobalReadonly global_readonly(*this, resolved_name);
        return prepare_circular_write(resolved_name, true) &&
               assign_array_literal(resolved_name, elements, append, true, initializing);
    }
    if (resolved_name != name) {
        return assign_array_literal(resolved_name, elements, append, force_global, initializing);
    }
    if (config::is_numeric_positional(name)) {
        return assign_parameter_range(name, name, elements, append, false);
    }
    if (config::is_terminal_dimension(name) && !hides_special_parameter(name)) {
        throw InterpreterError(name + ": cannot assign an array to this parameter",
                               InterpreterError::Kind::Parameter);
    }
    if (config::dialect_policy().variables.dense_arrays && name.find('[') != std::string::npos) {
        ParsedArrayReference parsed;
        if (!parse_array_reference(name, parsed) || !parsed.has_index || !writable(parsed.name)) {
            return false;
        }
        if (is_associative_array(parsed.name) ||
            (!is_indexed_array(parsed.name) && variable_is_set(parsed.name))) {
            throw InterpreterError(parsed.name + ": cannot assign an array to this parameter",
                                   InterpreterError::Kind::Parameter);
        }
        return assign_parameter_range(parsed.name, parsed.index, elements, append,
                                      !force_global && is_local_variable(parsed.name));
    }
    if (!writable(name) || !is_valid_identifier(name)) {
        return false;
    }
    const bool local_scope = !force_global && is_local_variable(name);
    const size_t frame = local_scope ? find_local_frame(name) : local_variable_stack.size();
    if (const auto tie = parameter_tie(name, frame); tie && name == tie->scalar) {
        throw InterpreterError(name + ": attempt to assign array value to non-array",
                               InterpreterError::Kind::Parameter);
    }
    set_unassigned_attribute(name, frame, false);
    if (const auto* writer = local_scope ? nullptr : dynamic_array_writer(name);
        writer && writer->literal) {
        return writer->literal(name, elements, append);
    }
    const bool special = !local_scope && module_association(name);
    AssociativeArray changes;
    auto* array = special       ? &changes
                  : local_scope ? get_local_associative_array(name)
                                : get_global_associative_array(name);
    if (array) {
        if (config::dialect_policy().variables.dense_arrays && !elements.empty() &&
            !elements.front().key && elements.size() % 2 != 0) {
            // A new Zsh declaration keeps status zero even when an incomplete pair stops the input.
            throw InterpreterError("bad set of key/value pairs for associative array",
                                   InterpreterError::Kind::InputAbort, initializing ? 0 : 1);
        }
        AssociativeArray old_map;
        if (!append) {
            old_map = std::exchange(*array, {});
        }
        if (!config::dialect_policy().variables.list_append_reads_old_map) {
            old_map.clear();
        }
        assign_associative_elements(name, frame, *array, old_map, elements);
        if (special) {
            if (!append && (name == "aliases" || name == "galiases" || name == "saliases")) {
                const auto previous = module_table(name)->entries();
                for (const auto& entry : previous) {
                    (void)write_module_table(name, entry.first, std::nullopt);
                }
            }
            const auto entries = changes.entries();
            return std::all_of(entries.begin(), entries.end(), [&](const auto& entry) {
                return write_module_table(name, entry.first, entry.second);
            });
        }
        record_array_write(name, frame);
        return true;
    }
    if (config::dialect_policy().variables.positional_parameters && name == "argv") {
        auto arguments = append ? positional_array() : IndexedArray{};
        assign_indexed_elements(name, frame, arguments, elements);
        finish_indexed_assignment(name, frame, arguments);
        return true;
    }
    IndexedArray& indexed = prepare_indexed_array(name, local_scope, append);
    assign_indexed_elements(name, frame, indexed, elements);
    finish_indexed_assignment(name, frame, indexed);
    record_array_write(name, frame);
    return true;
}

namespace {

std::string array_element_text(const VariableManager::ArrayElement& element) {
    return element.key ? "[" + *element.key + (element.append ? "]+=" : "]=") + element.value
                       : element.value;
}

}  // namespace

void VariableManager::assign_associative_elements(const std::string& name, size_t frame,
                                                  AssociativeArray& array,
                                                  const AssociativeArray& old_map,
                                                  const std::vector<ArrayElement>& elements) {
    // Without a subscript in the first element, the elements are keys and values in turn.
    const bool pairs = !elements.empty() && !elements.front().key;
    for (size_t i = 0; i < elements.size(); ++i) {
        const ArrayElement& element = elements[i];
        if (!pairs && !element.key) {
            throw InterpreterError(name + ": " + element.value +
                                       ": must use subscript when assigning associative array",
                                   InterpreterError::Kind::ListAbort);
        }
        const std::string& key = pairs ? element.value : *element.key;
        const std::string value = !pairs                    ? element.value
                                  : i + 1 < elements.size() ? elements[++i].value
                                                            : std::string();
        if (key.empty()) {
            if (!pairs) {
                throw InterpreterError(array_element_text(element) + ": bad array subscript",
                                       InterpreterError::Kind::ListAbort);
            }
            print_error({ErrorType::INVALID_ARGUMENT, name, "\"\": bad array subscript", {}});
            continue;
        }
        // The first += for a key adds to the value from before the assignment.
        const std::string* old_value =
            element.append && array.find(key) == nullptr ? old_map.find(key) : nullptr;
        std::string& slot = array[key];
        slot = transform_assigned_value(name, frame, old_value ? *old_value : slot, value,
                                        element.append);
    }
}

bool VariableManager::set_indexed_array_elements(const std::string& name,
                                                 const std::vector<std::string>& elements,
                                                 bool force_global) {
    bool circular = false;
    std::string resolved_name = resolve_nameref_reference(name, &circular);
    std::optional<GlobalReadonly> global_readonly;
    if (circular) {
        global_readonly.emplace(*this, resolved_name);
        if (!prepare_circular_write(resolved_name, true)) {
            return false;
        }
        force_global = true;
    } else if (resolved_name != name) {
        return set_indexed_array_elements(resolved_name, elements, force_global);
    }
    if (config::is_terminal_dimension(name) && !hides_special_parameter(name)) {
        print_error(
            {ErrorType::INVALID_ARGUMENT, name, "cannot assign an array to this parameter", {}});
        if (shell && shell->get_interpreter()) {
            shell->get_interpreter()->abandon_line();
        }
        return false;
    }
    if (!writable(name) || !is_valid_identifier(name)) {
        return false;
    }

    const bool local_scope = !force_global && is_local_variable(name);
    const size_t frame = local_scope ? find_local_frame(name) : local_variable_stack.size();
    replace_nameref_with_array(name, !local_scope);
    if (local_scope) {
        // The frame keeps the name until it has the new array.
        if (local_associative_array_stack[frame].erase(name) != 0) {
            (void)local_variable_stack[frame].try_emplace(name, std::nullopt);
        }
    } else {
        (void)global_associative_array_variables.erase(name);
    }

    set_unassigned_attribute(name, frame, false);
    IndexedArray& target = prepare_indexed_array(name, local_scope, false);
    for (size_t i = 0; i < elements.size(); ++i) {
        target[static_cast<long long>(i)] =
            transform_assigned_value(name, frame, {}, elements[i], false);
    }
    finish_indexed_assignment(name, frame, target);
    if (!local_scope) {
        record_global_variable_write(name);
    }
    return true;
}

bool VariableManager::remove_array_binding(const std::string& name, size_t frame) {
    const bool local = frame < local_variable_stack.size();
    auto& indexed = local ? local_array_stack[frame] : global_array_variables;
    auto& maps = local ? local_associative_array_stack[frame] : global_associative_array_variables;
    if (!indexed.erase(name) && !maps.erase(name)) {
        return false;
    }
    reset_parameter_attributes(name, frame);
    return true;
}

void VariableManager::change_scalar_type(const std::string& name) {
    const size_t frame = find_local_frame(name);
    if (!remove_array_binding(name, frame)) {
        reset_parameter_attributes(name, frame);
    } else if (frame < local_variable_stack.size()) {
        local_variable_stack[frame][name] = "";
    }
}

void VariableManager::reset_parameter_attributes(const std::string& name, size_t frame,
                                                 bool keep_unique) {
    const bool local = frame < local_variable_stack.size();
    auto& attributes = local ? local_attribute_stack[frame] : global_variable_attributes;
    const auto retain = AttrOrdinary | (keep_unique ? AttrUnique : AttrNone);
    const auto kept = static_cast<std::uint16_t>(attributes_for_frame(name, frame) & retain);
    if (kept) {
        attributes[name] = kept;
    } else {
        attributes.erase(name);
    }
    (local ? local_display_stack[frame] : global_display).erase(name);
}

bool VariableManager::declare_array_attribute(const std::string& name, bool associative,
                                              bool local_scope, bool force_global) {
    std::string resolved_name =
        force_global ? resolve_global_reference(name) : resolve_nameref_reference(name);
    if (resolved_name != name) {
        return declare_array_attribute(resolved_name, associative, local_scope, force_global);
    }
    if (!writable(name) || !is_valid_identifier(name)) {
        return false;
    }

    const bool use_local = local_scope && !force_global && !local_variable_stack.empty();
    if (config::dialect_policy().variables.dense_arrays) {
        if (name == "argv") {
            if (use_local) {
                declare_local_unset(name);
            }
            return !associative;
        }
        if (!use_local && special_array(name)) {
            return !associative;
        }
        if (use_local && !associative && !parameter_local(name)) {
            declare_special_parameter(name);
        }
        // A local declaration already created a binding. The -g option can select a caller's frame.
        size_t frame = use_local ? find_local_frame(name) : local_variable_stack.size();
        if (use_local && frame == local_variable_stack.size()) {
            --frame;
        }
        auto& indexed = use_local ? local_array_stack[frame] : global_array_variables;
        auto& maps =
            use_local ? local_associative_array_stack[frame] : global_associative_array_variables;
        if (associative ? maps.count(name) : indexed.count(name)) {
            return true;
        }
        reset_parameter_attributes(name, frame);
        if (use_local) {
            local_variable_stack[frame].erase(name);
            local_nameref_stack[frame].erase(name);
        } else {
            global_nameref_variables.erase(name);
            replace_global_scalar_with_array(name);
        }
        if (associative) {
            indexed.erase(name);
            maps.try_emplace(name);
        } else {
            maps.erase(name);
            indexed.try_emplace(name);
        }
        return true;
    }

    if (use_local) {
        // readonly -a can change a local of a caller.
        const size_t frame = std::min(find_local_frame(name), local_variable_stack.size() - 1);
        if (local_array_stack[frame].count(name) != 0) {
            return !associative;
        }
        if (local_associative_array_stack[frame].count(name) != 0) {
            return associative;
        }
        if (associative) {
            (void)local_associative_array_stack[frame][name];
        } else {
            (void)local_array_stack[frame][name];
        }
        // As in bash, a local scalar that becomes an array loses its value.
        auto& scalars = local_variable_stack[frame];
        bool assigned = false;
        if (const auto scalar = scalars.find(name); scalar != scalars.end()) {
            assigned = scalar->second.has_value();
            scalars.erase(scalar);
        } else {
            inherit_export(name);
        }
        if (assigned) {
            record_array_write(name, frame);
        }
        (void)local_nameref_stack[frame].erase(name);
        set_unassigned_attribute(name, frame, !assigned);
        return true;
    }

    if (associative) {
        if (global_array_variables.count(name) != 0) {
            return false;
        }
        if (global_associative_array_variables.count(name) != 0) {
            return true;
        }
        auto& target = global_associative_array_variables[name];
        if (has_global_scalar_binding(name)) {
            target["0"] = get_global_scalar_value(name);
            replace_global_scalar_with_array(name);
        }
        set_unassigned_attribute(name, local_variable_stack.size(), target.empty());
        (void)global_nameref_variables.erase(name);
        return true;
    }
    if (global_associative_array_variables.count(name) != 0) {
        return false;
    }
    if (global_array_variables.count(name) != 0) {
        return true;
    }
    auto& target = global_array_variables[name];
    if (has_global_scalar_binding(name)) {
        target[0] = get_global_scalar_value(name);
        replace_global_scalar_with_array(name);
    }
    set_unassigned_attribute(name, local_variable_stack.size(), target.empty());
    (void)global_nameref_variables.erase(name);
    return true;
}

bool VariableManager::is_indexed_array(const std::string& name) const {
    if (config::active_profile().parameter_tie && !is_local_variable(name) && special_array(name)) {
        return true;
    }
    if (is_dynamic_array(name)) {
        const auto* params = config::active_profile().parameters;
        return !params->requires_elements || !params->requires_elements(name) ||
               !read_dynamic_array(name).empty();
    }
    const std::string resolved = resolve_nameref_reference(name);
    const size_t frame = find_value_frame(resolved);
    const auto& arrays =
        frame < local_variable_stack.size() ? local_array_stack[frame] : global_array_variables;
    return arrays.count(resolved) != 0;
}

bool VariableManager::is_associative_array(const std::string& name) const {
    const auto resolved = resolve_nameref_reference(name);
    return find_value_frame(resolved) < local_variable_stack.size()
               ? get_local_associative_array(resolved) != nullptr
               : is_global_associative_array(resolved);
}

const AssociativeArray* VariableManager::get_associative_array(const std::string& name) const {
    const std::string resolved = resolve_nameref_reference(name);
    const size_t frame = find_value_frame(resolved);
    return frame < local_variable_stack.size() ? get_local_associative_array(resolved)
                                               : get_global_associative_array(resolved);
}

std::string VariableManager::quote_associative_subscript(std::string reference) const {
    ParsedArrayReference parsed;
    if (parse_array_reference(reference, parsed) && parsed.has_index &&
        is_associative_array(parsed.name)) {
        if (config::dialect_policy().variables.dense_arrays) {
            return reference;
        }
        return parsed.name + '[' + cjsh_env::quote_shell_value(parsed.index) + ']';
    }
    return reference;
}

std::vector<std::pair<std::string, std::string>> VariableManager::get_array_entries(
    const std::string& name) const {
    std::string resolved = resolve_nameref_reference(name);
    const std::string& array_name = resolved.empty() ? name : resolved;

    if (array_name == "history" && config::active_profile().history &&
        module_association(array_name)) {
        const auto& history = shell->dialect_history();
        std::vector<std::pair<std::string, std::string>> entries;
        const auto& list = history.events();
        entries.reserve(list.size());
        for (auto event = list.rbegin(); event != list.rend(); ++event) {
            if (event->number != history.current_number()) {
                entries.emplace_back(std::to_string(event->number), event->text);
            }
        }
        return entries;
    }
    if (is_dynamic_array(array_name)) {
        const auto dyn = read_dynamic_array(array_name);
        std::vector<std::pair<std::string, std::string>> entries;
        entries.reserve(dyn.size());
        for (size_t i = 0; i < dyn.size(); ++i) {
            entries.emplace_back(std::to_string(i), dyn[i]);
        }
        return entries;
    }

    std::vector<std::pair<std::string, std::string>> entries;
    const bool local_scope = find_value_frame(array_name) < local_variable_stack.size();
    const IndexedArray* indexed =
        local_scope ? get_local_array(array_name) : get_global_array(array_name);
    if (indexed != nullptr) {
        entries.reserve(indexed->size());
        const bool dense = config::dialect_policy().variables.dense_arrays;
        for (const auto& [index, value] : *indexed) {
            if (dense) {
                if (index >= static_cast<long long>(ExpansionEngine::MAX_EXPANSION_SIZE)) {
                    throw SubscriptError(array_name + ": array expansion exceeds the size limit");
                }
                while (static_cast<long long>(entries.size()) < index) {
                    entries.emplace_back(std::to_string(entries.size()), "");
                }
            }
            entries.emplace_back(std::to_string(index), value);
        }
        return entries;
    }
    if (const AssociativeArray* associative = local_scope
                                                  ? get_local_associative_array(array_name)
                                                  : get_global_associative_array(array_name);
        associative != nullptr) {
        entries = associative->entries();
    }
    return entries;
}

std::optional<std::vector<std::string>> VariableManager::get_indexed_array_slice(
    const std::string& name, long long start, long long count) const {
    std::string resolved = resolve_nameref_reference(name);
    const std::string& array_name = resolved.empty() ? name : resolved;
    if (is_dynamic_array(array_name)) {
        return std::nullopt;
    }
    const IndexedArray* indexed = find_value_frame(array_name) < local_variable_stack.size()
                                      ? get_local_array(array_name)
                                      : get_global_array(array_name);
    if (indexed == nullptr) {
        return std::nullopt;
    }
    std::vector<std::string> values;
    if (start < 0 && !indexed->empty()) {
        start = indexed->rbegin()->first + (start + 1);
    }
    if (start < 0 && config::dialect_policy().variables.dense_arrays) {
        start = 0;
    }
    if (start < 0) {
        return values;
    }
    if (config::dialect_policy().variables.dense_arrays && !indexed->empty() && count > 0 &&
        start <= indexed->rbegin()->first) {
        const auto available = indexed->rbegin()->first - start;
        if (count - 1 > available) {
            count = available + 1;
        }
        if (count > static_cast<long long>(ExpansionEngine::MAX_EXPANSION_SIZE)) {
            throw SubscriptError(name + ": array expansion exceeds the size limit");
        }
        values.resize(static_cast<size_t>(count));
        for (auto it = indexed->lower_bound(start);
             it != indexed->end() && it->first - start < count; ++it) {
            values[static_cast<size_t>(it->first - start)] = it->second;
        }
        return values;
    }
    for (auto it = indexed->lower_bound(start); it != indexed->end() && count > 0; ++it, --count) {
        values.push_back(it->second);
    }
    return values;
}

bool VariableManager::assign_parameter_range(const std::string& name, std::string_view subscript,
                                             const std::vector<ArrayElement>& elements, bool append,
                                             bool local_scope, bool unset) {
    const auto frame = local_scope ? find_local_frame(name) : local_variable_stack.size();
    const bool numeric = config::is_numeric_positional(name);
    const bool positional = numeric || name == "argv";
    IndexedArray arguments;
    if (positional) {
        arguments = positional_array();
    }
    const auto* current =
        positional ? &arguments : (local_scope ? get_local_array(name) : get_global_array(name));
    const auto prepare = [&]() -> IndexedArray& {
        return positional ? arguments : prepare_indexed_array(name, local_scope, true);
    };
    const auto length = [&](const IndexedArray& array) {
        if (array.empty()) {
            return 0LL;
        }
        if (array.rbegin()->first == std::numeric_limits<long long>::max()) {
            throw SubscriptError(name + ": array index overflow");
        }
        return array.rbegin()->first + 1;
    };
    const auto size = current == nullptr ? 0LL : length(*current);
    // A numbered parameter always starts at one, even with KSH_ARRAYS.
    int number = 0;
    if (numeric) {
        if (!numeric_utils::parse_int_strict(name, number)) {
            throw SubscriptError(name + ": array index overflow");
        }
        if (number == 0) {
            throw InterpreterError(name + ": cannot assign an array to this parameter",
                                   InterpreterError::Kind::InputAbort);
        }
    }
    const auto selection = numeric
                               ? config::SubscriptRange{{number - 1LL, number - 1LL}}
                               : shell->get_interpreter()->subscript_range(subscript, size, name);
    const auto [start, last] = selection.bounds;
    if (unset && (selection.raw_start < -1 || (selection.raw_start > size && !positional))) {
        return true;
    }
    if (!append && last >= 0 && elements.size() == 1 && !elements.front().key &&
        (start == last || elements.front().append)) {
        const auto& element = elements.front();
        auto& target = prepare();
        auto& slot = target[last];
        slot = transform_assigned_value(name, frame, slot, element.value, element.append);
        record_array_write(name, frame);
        finish_indexed_assignment(name, frame, target);
        return true;
    }
    const auto end = numeric ? last + 1 : std::max({0LL, start, std::min(last, size - 1) + 1});
    const auto first = append ? end : std::max(0LL, start);
    IndexedArray replacement;
    assign_indexed_elements(name, frame, replacement, elements);
    const auto count = length(replacement);
    if (std::max(size - end, 0LL) > std::numeric_limits<long long>::max() - first - count) {
        throw SubscriptError(name + ": array index overflow");
    }
    // Shift only stored elements. A gap can span millions of empty array entries.
    auto& target = prepare();
    IndexedArray tail;
    for (auto it = target.lower_bound(end); it != target.end(); ++it) {
        tail.emplace_hint(tail.end(), first + count + (it->first - end), std::move(it->second));
    }
    target.erase(target.lower_bound(first), target.end());
    if (count == 0 && first > size) {
        target[first - 1] = "";
    }
    for (auto& [index, value] : replacement) {
        target.emplace_hint(target.end(), first + index, std::move(value));
    }
    target.merge(tail);
    record_array_write(name, frame);
    finish_indexed_assignment(name, frame, target);
    return true;
}

void VariableManager::assign_indexed_elements(const std::string& name, size_t frame,
                                              IndexedArray& array,
                                              const std::vector<ArrayElement>& elements) {
    // The next index without a subscript. There is none after the maximum index, as in Bash.
    std::optional<long long> next = 0;
    const auto advance_after = [&](long long index) {
        next = index == std::numeric_limits<long long>::max() ? std::nullopt
                                                              : std::optional<long long>(index + 1);
    };
    if (!array.empty()) {
        advance_after(array.rbegin()->first);
    }
    for (const ArrayElement& element : elements) {
        std::optional<long long> index = next;
        bool out_of_bounds = false;
        if (element.key) {
            if (is_array_join_index(*element.key)) {
                throw InterpreterError(
                    array_element_text(element) + ": cannot assign to non-numeric index",
                    InterpreterError::Kind::ListAbort);
            }
            index = trim_ascii_view(*element.key).empty()
                        ? std::nullopt
                        : evaluate_array_index_expression(*element.key, &array, &out_of_bounds);
        }
        if (!index) {
            const std::string message = array_element_text(element) + ": bad array subscript";
            throw InterpreterError(message, InterpreterError::Kind::ListAbort);
        }
        std::string& slot = array[*index];
        slot = transform_assigned_value(name, frame, slot, element.value, element.append);
        advance_after(*index);
    }
}

void VariableManager::normalize_unique_indexed_array(const std::string& name, size_t frame,
                                                     IndexedArray& array) const {
    if ((attributes_for_frame(name, frame) & AttrUnique) == 0) {
        return;
    }
    std::unordered_set<std::string> seen;
    IndexedArray normalized;
    long long index = 0;
    for (const auto& [unused, value] : array) {
        (void)unused;
        if (seen.insert(value).second) {
            normalized.emplace(index++, value);
        }
    }
    array = std::move(normalized);
}

VariableManager::ArrayLookup VariableManager::lookup_array_join(
    const std::string& reference) const {
    std::string resolved_name = resolve_nameref_reference(reference);
    if (resolved_name != reference) {
        return lookup_array_join(resolved_name);
    }
    ParsedArrayReference parsed;
    if (!parse_array_reference(reference, parsed) || !parsed.has_index ||
        !is_array_join_index(parsed.index)) {
        return {};
    }
    const std::string& name = parsed.name;
    if (find_value_frame(name) < local_variable_stack.size()) {
        const auto* indexed = get_local_array(name);
        const auto* associative = get_local_associative_array(name);
        return {
            indexed, associative,
            indexed == nullptr && associative == nullptr && lookup_variable(name, false).is_set};
    }
    if (const IndexedArray* array = get_global_array(name); array != nullptr) {
        return {array, nullptr, false};
    }
    if (const AssociativeArray* array = get_global_associative_array(name); array != nullptr) {
        return {nullptr, array, false};
    }
    return {nullptr, nullptr, has_global_scalar_binding(name)};
}

std::optional<size_t> VariableManager::get_array_length(const std::string& var_name) const {
    ParsedArrayReference parsed;
    if (parse_array_reference(var_name, parsed) && parsed.has_index &&
        is_array_join_index(parsed.index) && is_dynamic_array(parsed.name)) {
        return read_dynamic_array(parsed.name).size();
    }
    const ArrayLookup array = lookup_array_join(var_name);
    if (array.indexed != nullptr) {
        if (config::dialect_policy().variables.dense_arrays && !array.indexed->empty()) {
            return static_cast<size_t>(array.indexed->rbegin()->first) + 1;
        }
        return array.indexed->size();
    }
    if (array.associative != nullptr) {
        return array.associative->size();
    }
    if (array.has_scalar) {
        return 1;
    }
    return std::nullopt;
}

std::string VariableManager::get_array_keys(const std::string& var_name) const {
    ParsedArrayReference parsed;
    if (parse_array_reference(var_name, parsed) && parsed.has_index &&
        is_array_join_index(parsed.index) && is_dynamic_array(parsed.name)) {
        const auto dyn = read_dynamic_array(parsed.name);
        std::string keys;
        for (size_t i = 0; i < dyn.size(); ++i) {
            if (i > 0) {
                keys.push_back(' ');
            }
            keys += std::to_string(i);
        }
        return keys;
    }
    const ArrayLookup array = lookup_array_join(var_name);
    if (array.indexed != nullptr) {
        return join_array_keys(*array.indexed);
    }
    if (array.associative != nullptr) {
        return join_associative_keys(*array.associative);
    }
    return array.has_scalar ? "0" : "";
}

bool VariableManager::parse_array_reference_view(std::string_view target, std::string_view& name,
                                                 std::string_view& index, bool& has_index) {
    const std::string_view trimmed = trim_ascii_view(target);
    if (trimmed.empty()) {
        return false;
    }

    const size_t left_bracket = trimmed.find('[');
    if (left_bracket == std::string_view::npos) {
        if (!is_valid_identifier(trimmed)) {
            return false;
        }
        name = trimmed;
        index = {};
        has_index = false;
        return true;
    }

    if (trimmed.back() != ']') {
        return false;
    }

    const std::string_view candidate_name = trimmed.substr(0, left_bracket);
    if (!is_valid_identifier(candidate_name) &&
        !(candidate_name == "0" && config::dialect_policy().variables.positional_parameters)) {
        return false;
    }

    const std::string_view candidate_index =
        trimmed.substr(left_bracket + 1, trimmed.size() - left_bracket - 2);
    if (candidate_index.empty()) {
        return false;
    }

    name = candidate_name;
    index = candidate_index;
    has_index = true;
    return true;
}

bool VariableManager::parse_array_reference(const std::string& target,
                                            ParsedArrayReference& parsed) const {
    std::string_view name;
    std::string_view index;
    bool has_index = false;
    if (!parse_array_reference_view(target, name, index, has_index)) {
        return false;
    }
    parsed.name.assign(name);
    if (has_index) {
        parsed.index.assign(index);
    } else {
        parsed.index.clear();
    }
    parsed.has_index = has_index;
    return true;
}

std::optional<long long> VariableManager::parse_decimal_index(std::string_view text) {
    if (text.empty() || text.front() < '0' || text.front() > '9' ||
        (text.front() == '0' && text.size() > 1)) {
        return std::nullopt;
    }
    long long value = 0;
    const char* end = text.data() + text.size();
    const auto parsed = std::from_chars(text.data(), end, value);
    if (parsed.ec != std::errc{} || parsed.ptr != end) {
        return std::nullopt;
    }
    return value;
}

std::optional<long long> VariableManager::evaluate_array_index_expression(
    std::string_view expr, const IndexedArray* array, bool* out_of_bounds) const {
    std::string_view trimmed = trim_ascii_view(expr);
    const auto positive_index = [](long long value) -> std::optional<long long> {
        if (config::uses_one_based_arrays()) {
            if (value == 0) {
                return shell->get_shell_option(ShellOption::KshZeroSubscript)
                           ? std::optional<long long>{0}
                           : std::nullopt;
            }
            return value - 1;
        }
        return value;
    };
    if (trimmed.empty()) {
        return 0;
    }
    if (is_array_join_index(trimmed)) {
        return std::nullopt;
    }

    if (const auto value = parse_decimal_index(trimmed)) {
        return positive_index(*value);
    }

    if (is_valid_identifier(trimmed)) {
        const std::string var_name(trimmed);
        const auto lookup = find_plain_scalar_ptr(var_name);
        // The evaluator reports an unset name when set -u is on.
        if (lookup.resolved && lookup.value != nullptr) {
            const std::string_view raw = trim_ascii_view(*lookup.value);
            if (raw.empty()) {
                return 0;
            }
            long long value = 0;
            const char* begin = raw.data();
            const char* end = begin + raw.size();
            const auto parsed = std::from_chars(begin, end, value);
            if (parsed.ec == std::errc{} && parsed.ptr == end &&
                (raw[0] != '0' || raw.size() == 1)) {
                if (value >= 0) {
                    return positive_index(value);
                }
                if (array != nullptr && !array->empty()) {
                    value = array->rbegin()->first + (value + 1);
                }
                if (value < 0) {
                    if (out_of_bounds != nullptr) {
                        *out_of_bounds = true;
                    }
                    return std::nullopt;
                }
                return value;
            }
        }
    }

    long long result = 0;
    if (auto* interpreter = shell ? shell->get_interpreter() : nullptr; interpreter != nullptr) {
        result = interpreter->evaluate_value_subscript(trimmed);
    }
    if (result >= 0) {
        return positive_index(result);
    }
    if (array != nullptr && !array->empty()) {
        result = array->rbegin()->first + (result + 1);
    }
    if (result < 0) {
        if (out_of_bounds != nullptr) {
            *out_of_bounds = true;
        }
        return std::nullopt;
    }
    return result;
}

std::string VariableManager::join_array_values(const IndexedArray& array) const {
    if (array.empty()) {
        return "";
    }

    const bool zsh_sparse = config::uses_one_based_arrays();
    std::string ifs_storage;
    const std::string_view separator =
        config::dialect_policy().expansion.join_arrays_with_ifs
            ? string_utils::first_character(cjsh_env::get_ifs_delimiters_view(ifs_storage))
            : std::string_view(" ");
    std::string joined;
    long long previous = -1;
    for (const auto& [index, value] : array) {
        if (zsh_sparse && index >= static_cast<long long>(ExpansionEngine::MAX_EXPANSION_SIZE)) {
            throw SubscriptError("array expansion exceeds the size limit");
        }
        const long long delimiters =
            zsh_sparse ? (previous < 0 ? index : index - previous) : (previous < 0 ? 0 : 1);
        for (long long i = 0; i < delimiters; ++i) {
            joined.append(separator);
        }
        joined += value;
        previous = index;
    }
    return joined;
}

std::string VariableManager::join_array_keys(const IndexedArray& array) const {
    if (array.empty()) {
        return "";
    }

    std::string joined;
    bool first = true;
    for (const auto& [index, _] : array) {
        if (!first) {
            joined.push_back(' ');
        }
        joined += std::to_string(index);
        first = false;
    }
    return joined;
}

std::string VariableManager::join_associative_values(const AssociativeArray& array) const {
    std::string ifs_storage;
    const std::string_view separator =
        config::dialect_policy().expansion.join_arrays_with_ifs
            ? string_utils::first_character(cjsh_env::get_ifs_delimiters_view(ifs_storage))
            : std::string_view(" ");
    std::string joined;
    bool first = true;
    for (const auto& [_, value] : array.entries()) {
        if (!first) {
            joined.append(separator);
        }
        joined += value;
        first = false;
    }
    return joined;
}

std::string VariableManager::join_associative_keys(const AssociativeArray& array) const {
    std::string joined;
    for (const auto& [key, _] : array.entries()) {
        if (!joined.empty()) {
            joined.push_back(' ');
        }
        joined += key;
    }
    return joined;
}

VariableManager::IndexedArray* VariableManager::get_local_array(const std::string& name) {
    const size_t frame = find_local_frame(name);
    return frame < local_array_stack.size() ? find_array_binding(local_array_stack[frame], name)
                                            : nullptr;
}

const VariableManager::IndexedArray* VariableManager::get_local_array(
    const std::string& name) const {
    const size_t frame = find_local_frame(name);
    return frame < local_array_stack.size() ? find_array_binding(local_array_stack[frame], name)
                                            : nullptr;
}

VariableManager::IndexedArray* VariableManager::get_global_array(const std::string& name) {
    if (config::dialect_policy().variables.dense_arrays) {
        if (auto* array = special_array(name)) {
            return array;
        }
    }
    return find_array_binding(global_array_variables, name);
}

const VariableManager::IndexedArray* VariableManager::get_global_array(
    const std::string& name) const {
    if (config::dialect_policy().variables.dense_arrays) {
        if (auto* array = special_array(name)) {
            return array;
        }
    }
    return find_array_binding(global_array_variables, name);
}

VariableManager::AssociativeArray* VariableManager::get_local_associative_array(
    const std::string& name) {
    const size_t frame = find_local_frame(name);
    return frame < local_associative_array_stack.size()
               ? find_array_binding(local_associative_array_stack[frame], name)
               : nullptr;
}

const VariableManager::AssociativeArray* VariableManager::get_local_associative_array(
    const std::string& name) const {
    const size_t frame = find_local_frame(name);
    return frame < local_associative_array_stack.size()
               ? find_array_binding(local_associative_array_stack[frame], name)
               : nullptr;
}

VariableManager::AssociativeArray* VariableManager::get_global_associative_array(
    const std::string& name) {
    return find_array_binding(global_associative_array_variables, name);
}

const VariableManager::AssociativeArray* VariableManager::get_global_associative_array(
    const std::string& name) const {
    if (const auto* stored = find_array_binding(global_associative_array_variables, name)) {
        return stored;
    }
    return module_association(name) ? module_table(name) : nullptr;
}

VariableManager::IndexedArray& VariableManager::prepare_indexed_array(const std::string& name,
                                                                      bool local_scope,
                                                                      bool keep_existing_values) {
    if (is_empty_nameref(name, !local_scope) &&
        !config::dialect_policy().variables.typeset_attributes) {
        replace_nameref_with_array(name, !local_scope);
    }
    const size_t frame = local_scope ? find_local_frame(name) : local_variable_stack.size();
    if (!local_scope && config::dialect_policy().variables.dense_arrays) {
        if (auto* special = special_array(name, true)) {
            if (!keep_existing_values) {
                special->clear();
            }
            return *special;
        }
    }
    auto& arrays = local_scope ? local_array_stack[frame] : global_array_variables;
    auto [array_it, inserted] = arrays.try_emplace(name);
    auto& target = array_it->second;

    if (!keep_existing_values) {
        target.clear();
    } else if (!inserted) {
        return target;
    }

    const bool convert = inserted && config::dialect_policy().variables.dense_arrays;
    const auto keep_scalar = [&](std::string value) {
        if (convert && (attributes_for_frame(name, frame) & AttrInteger)) {
            value = format_display_value(name, frame, std::move(value), false);
        }
        target.emplace(0, std::move(value));
    };
    if (local_scope) {
        auto& scalars = local_variable_stack[frame];
        const auto scalar = scalars.find(name);
        if (scalar != scalars.end()) {
            if (keep_existing_values && scalar->second) {
                keep_scalar(std::move(*scalar->second));
            }
            scalars.erase(scalar);
        }
        if (convert) {
            unexport_local(name, frame);
        }
        record_array_write(name, frame);
    } else if (!keep_existing_values || has_global_scalar_binding(name)) {
        if (keep_existing_values) {
            keep_scalar(get_global_scalar_value(name));
        }
        if (convert) {
            remove_global_scalar_binding(name);
        } else {
            replace_global_scalar_with_array(name);
        }
    }
    if (convert) {
        // Assignment keeps uniqueness. A declaration keeps the export flag instead.
        reset_parameter_attributes(name, frame, true);
    }
    return target;
}

bool VariableManager::assign_array_element_value(const std::string& name,
                                                 const std::string& index_expr,
                                                 const std::string& value, bool append,
                                                 bool local_scope, bool expand_subscript) {
    if (!writable(name)) {
        return false;
    }
    if (local_scope && local_array_stack.empty()) {
        return false;
    }

    const auto bad_subscript = [&] {
        return InterpreterError(name + "[" + index_expr + "]: bad array subscript",
                                InterpreterError::Kind::ListAbort);
    };
    if (!local_scope && module_association(name)) {
        const auto key = normalize_associative_key(index_expr, expand_subscript);
        if (key.empty()) {
            throw bad_subscript();
        }
        return write_module_table(name, key, value, append);
    }
    if (const auto* writer = dynamic_array_writer(name); writer && writer->element) {
        const auto entries = read_dynamic_array(name);
        const auto index = evaluate_array_index_expression(index_expr);
        return writer->element(name, entries, index, value, append);
    }
    const size_t frame = local_scope ? find_local_frame(name) : local_variable_stack.size();

    AssociativeArray* associative =
        local_scope ? get_local_associative_array(name) : get_global_associative_array(name);
    if (associative != nullptr) {
        std::string key = normalize_associative_key(index_expr, expand_subscript);
        if (key.empty()) {
            throw bad_subscript();
        }
        auto& elem = (*associative)[key];
        elem = transform_assigned_value(name, frame, elem, value, append);
        record_array_write(name, frame);
        return true;
    }

    IndexedArray* array = local_scope ? get_local_array(name) : get_global_array(name);
    if (config::dialect_policy().variables.positional_parameters && name == "argv") {
        return assign_parameter_range(name, index_expr, {{value, std::nullopt, append}}, false,
                                      local_scope);
    }
    if (config::dialect_policy().variables.dense_arrays && !is_dynamic_array(name)) {
        if (array == nullptr && variable_is_set(name)) {
            auto scalar = get_declared_value(name);
            const auto offsets = string_utils::character_offsets(scalar);
            const auto size = static_cast<long long>(offsets.size() - 1);
            const auto [first, last] =
                shell->get_interpreter()->subscript_range(index_expr, size, name, scalar).bounds;
            const auto end = offsets[static_cast<size_t>(std::clamp(last, -1LL, size - 1) + 1)];
            const auto pos =
                append ? end : offsets[static_cast<size_t>(std::clamp(first, 0LL, size))];
            scalar = scalar.substr(0, pos) + value + scalar.substr(end);
            return name == "0" ? assign_variable(name, scalar)
                               : assign_scalar_in_frame(name, scalar, false, frame);
        }
        return assign_parameter_range(name, index_expr, {{value, std::nullopt, append}}, false,
                                      local_scope);
    }
    bool out_of_bounds = false;
    auto index = evaluate_array_index_expression(index_expr, array, &out_of_bounds);
    if (!index.has_value()) {
        throw bad_subscript();
    }

    IndexedArray& target =
        array != nullptr ? *array : prepare_indexed_array(name, local_scope, true);
    auto& elem = target[*index];
    elem = transform_assigned_value(name, frame, elem, value, append);
    finish_indexed_assignment(name, frame, target);
    record_array_write(name, frame);
    return true;
}

void VariableManager::replace_global_scalar_with_array(const std::string& name) {
    // The check of the name set comes first. PIPESTATUS takes this path after each command.
    const bool exported =
        cjsh_env::is_marked_exported(name) || cjsh_env::supplies_process_env(name);
    remove_global_scalar_binding(name);
    if (exported) {
        cjsh_env::mark_exported(name);
    }
}

std::string VariableManager::normalize_associative_key(std::string_view key, bool expand) const {
    if (config::active_profile().expansion && key.size() >= 2 &&
        ((key.front() == '\'' && key.back() == '\'') ||
         (key.front() == '"' && key.back() == '"'))) {
        return std::string(key);
    }
    // The executor quotes a key after it expands the key.
    if (key.size() >= 2 && key.front() == '\'' && key.back() == '\'') {
        std::string literal;
        literal.reserve(key.size() - 2);
        size_t i = 1;
        for (; i + 1 < key.size(); ++i) {
            if (key[i] != '\'') {
                literal += key[i];
            } else if (key.compare(i, 4, "'\\''") == 0) {
                literal += '\'';
                i += 3;
            } else {
                break;
            }
        }
        if (i + 1 == key.size()) {
            return literal;
        }
    }
    auto* interpreter = shell ? shell->get_interpreter() : nullptr;
    return !expand || interpreter == nullptr ||
                   key.find_first_of("$`\\\"'~") == std::string_view::npos
               ? std::string(key)
               : interpreter->expand_subscript(key, false);
}
