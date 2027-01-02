/*
  hiding_bindings.cpp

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
// The bindings of a name that a prefix assignment hides, and their return after the command.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "readonly_command.h"
#include "shell_env.h"
#include "variable_manager.h"

std::vector<VariableManager::HidingBinding> VariableManager::take_hiding_bindings(
    const std::string& name, bool attributes) {
    std::vector<HidingBinding> bindings;
    const auto take = [&](auto& map, auto& slot) {
        if (const auto it = map.find(name); it != map.end()) {
            slot = std::move(it->second);
            (void)map.erase(it);
        }
    };
    const size_t scopes = local_variable_stack.size();
    for (size_t frame = 0; frame <= scopes; ++frame) {
        const bool local = frame < scopes;
        HidingBinding binding;
        binding.frame = local ? frame : HidingBinding::kGlobalFrame;
        if (local) {
            take(local_variable_stack[frame], binding.scalar);
            const auto& exported = exported_locals_stack[frame];
            binding.exported = std::find(exported.begin(), exported.end(), name) != exported.end();
        }
        take(local ? local_array_stack[frame] : global_array_variables, binding.indexed);
        take(local ? local_associative_array_stack[frame] : global_associative_array_variables,
             binding.associative);
        // The prefix takes the place of a name reference without a target. Another reference stays
        // visible, so it keeps its attributes.
        auto& references = local ? local_nameref_stack[frame] : global_nameref_variables;
        if (const auto it = references.find(name); it != references.end() && it->second.empty()) {
            (void)references.erase(it);
            binding.empty_nameref = true;
        }
        const bool variable = local ? binding.scalar || binding.indexed || binding.associative ||
                                          binding.empty_nameref
                                    : references.count(name) == 0;
        if (attributes && variable) {
            take(local ? local_attribute_stack[frame] : global_variable_attributes,
                 binding.attributes);
            take(local ? local_display_stack[frame] : global_display, binding.display);
        }
        if (binding.scalar || binding.indexed || binding.associative || binding.empty_nameref ||
            binding.attributes || binding.display) {
            bindings.push_back(std::move(binding));
        }
    }
    return bindings;
}

void VariableManager::discard_global_arrays(const std::string& name) {
    (void)global_array_variables.erase(name);
    (void)global_associative_array_variables.erase(name);
}

std::vector<VariableManager::HidingBinding> VariableManager::take_global_array(
    const std::string& name) {
    HidingBinding binding;
    binding.frame = HidingBinding::kGlobalFrame;
    if (const auto it = global_array_variables.find(name); it != global_array_variables.end()) {
        binding.indexed = std::move(it->second);
    } else if (const auto map = global_associative_array_variables.find(name);
               map != global_associative_array_variables.end()) {
        binding.associative = std::move(map->second);
    } else {
        return {};
    }
    discard_global_arrays(name);
    std::vector<HidingBinding> bindings;
    bindings.push_back(std::move(binding));
    return bindings;
}

void VariableManager::restore_hiding_bindings(const std::string& name,
                                              std::vector<HidingBinding> bindings) {
    for (auto& binding : bindings) {
        const bool local = !binding.is_global();
        const size_t frame = binding.frame;
        const auto restore = [&](auto& map, auto& slot) {
            if (slot) {
                map.insert_or_assign(name, std::move(*slot));
            }
        };
        if (local) {
            restore(local_variable_stack[frame], binding.scalar);
        }
        restore(local ? local_array_stack[frame] : global_array_variables, binding.indexed);
        restore(local ? local_associative_array_stack[frame] : global_associative_array_variables,
                binding.associative);
        if (binding.empty_nameref) {
            (local ? local_nameref_stack[frame] : global_nameref_variables)[name].clear();
        }
        restore(local ? local_attribute_stack[frame] : global_variable_attributes,
                binding.attributes);
        restore(local ? local_display_stack[frame] : global_display, binding.display);
    }
}

bool VariableManager::show_empty_namerefs(const std::string& name,
                                          std::vector<HidingBinding>& bindings) {
    // The newest local is the last entry before the global.
    auto visible = bindings.rbegin();
    if (visible != bindings.rend() && visible->is_global() &&
        std::next(visible) != bindings.rend()) {
        ++visible;
    }
    if (visible == bindings.rend() || !visible->empty_nameref) {
        return false;
    }
    std::vector<HidingBinding> shown;
    for (auto& binding : bindings) {
        HidingBinding entry;
        entry.frame = binding.frame;
        entry.empty_nameref = std::exchange(binding.empty_nameref, false);
        entry.attributes = std::exchange(binding.attributes, std::nullopt);
        entry.display = std::exchange(binding.display, std::nullopt);
        shown.push_back(std::move(entry));
    }
    restore_hiding_bindings(name, std::move(shown));
    bindings.erase(std::remove_if(bindings.begin(), bindings.end(),
                                  [](const auto& binding) {
                                      return !binding.scalar && !binding.indexed &&
                                             !binding.associative;
                                  }),
                   bindings.end());
    return true;
}

std::uint16_t VariableManager::take_global_attributes(const std::string& name) {
    std::uint16_t attributes = AttrNone;
    if (const auto it = global_variable_attributes.find(name);
        it != global_variable_attributes.end()) {
        attributes = it->second;
        (void)global_variable_attributes.erase(it);
    }
    (void)global_display.erase(name);
    return attributes;
}

void VariableManager::add_attributes(const std::string& name, std::uint16_t attributes) {
    if (attributes == AttrNone) {
        return;
    }
    const size_t frame = find_local_frame(name);
    (frame < local_attribute_stack.size() ? local_attribute_stack[frame]
                                          : global_variable_attributes)[name] |= attributes;
}

bool VariableManager::has_binding_in_frame(const std::string& name, size_t frame) const {
    return frame < local_variable_stack.size() && find_local_frame(name, frame + 1) == frame;
}

void VariableManager::discard_local(const std::string& name, size_t frame, bool exported) {
    (void)local_variable_stack[frame].erase(name);
    (void)local_array_stack[frame].erase(name);
    (void)local_associative_array_stack[frame].erase(name);
    (void)local_nameref_stack[frame].erase(name);
    (void)local_attribute_stack[frame].erase(name);
    (void)local_display_stack[frame].erase(name);
    auto& exports = exported_locals_stack[frame];
    exports.erase(std::remove(exports.begin(), exports.end(), name), exports.end());
    if (exported) {
        exports.push_back(name);
    }
    auto& readonly = local_readonly_stack[frame];
    if (const auto it = std::find(readonly.begin(), readonly.end(), name); it != readonly.end()) {
        (void)readonly.erase(it);
        readonly_manager_clear(name);
    }
}

void VariableManager::refresh_local_export(const std::string& name, size_t frame) {
    const auto value = local_scalar(name, frame);
    if (value && is_exported_local(name, frame)) {
        (void)cjsh_env::set_process_env(name.c_str(), value->c_str(), 1);
    }
}

std::optional<std::string> VariableManager::local_scalar(const std::string& name,
                                                         size_t frame) const {
    const auto& scalars = local_variable_stack[frame];
    const auto it = scalars.find(name);
    return it == scalars.end() || local_array_stack[frame].count(name) != 0 ||
                   local_associative_array_stack[frame].count(name) != 0
               ? std::nullopt
               : it->second;
}

std::optional<size_t> VariableManager::local_frame(const std::string& name) const {
    const size_t frame = find_local_frame(name);
    return frame < local_variable_stack.size() ? std::optional(frame) : std::nullopt;
}
