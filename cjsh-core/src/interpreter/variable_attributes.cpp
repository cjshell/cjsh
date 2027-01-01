/*
  variable_attributes.cpp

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
#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "arithmetic_evaluator.h"
#include "interpreter.h"
#include "interpreter_error.h"
#include "parser_utils.h"
#include "readonly_command.h"
#include "shell.h"
#include "shell_dialect.h"
#include "string_utils.h"

namespace {
bool evaluates_optind() {
    return !config::is_posix_mode() && !config::dialect_policy().variables.typeset_attributes &&
           !config::active_profile().parse_optind;
}
}  // namespace

void VariableManager::initialize_optind() {
    if (evaluates_optind()) {
        set_variable_attribute("OPTIND", AttrInteger, true, false, true);
        optind_has_initial_attribute_ = true;
    }
}

void VariableManager::set_variable_attribute(const std::string& name, std::uint16_t mask,
                                             bool enable, bool local_scope, bool force_global) {
    if (!is_valid_identifier(name) || mask == AttrNone) {
        return;
    }
    AttributeMap* attrs_map = nullptr;
    if (local_scope && !force_global && !local_attribute_stack.empty()) {
        const size_t frame = find_local_frame(name);
        attrs_map = frame < local_attribute_stack.size() ? &local_attribute_stack[frame]
                                                         : &local_attribute_stack.back();
    } else {
        attrs_map = &global_variable_attributes;
        if (enable && (mask & AttrInteger) != 0 && name == "OPTIND") {
            optind_has_initial_attribute_ = false;
        }
    }
    std::uint16_t& bits = (*attrs_map)[name];
    const auto previous = bits;
    if (enable) {
        if ((mask & AttrInteger) != 0) {
            bits = static_cast<std::uint16_t>(bits & ~(AttrFloat | AttrExponent));
        }
        if ((mask & (AttrFloat | AttrExponent)) != 0) {
            bits = static_cast<std::uint16_t>(bits & ~(AttrInteger | AttrExponent));
        }
        if ((mask & AttrExponent) != 0) {
            bits = static_cast<std::uint16_t>(bits & ~(AttrInteger | AttrFloat));
        }
        if ((mask & AttrLowercase) != 0) {
            bits = static_cast<std::uint16_t>(bits & ~(AttrUppercase | AttrCapitalize));
        }
        if ((mask & AttrUppercase) != 0) {
            bits = static_cast<std::uint16_t>(bits & ~(AttrLowercase | AttrCapitalize));
        }
        if ((mask & AttrCapitalize) != 0) {
            bits = static_cast<std::uint16_t>(bits & ~(AttrLowercase | AttrUppercase));
        }
        bits = static_cast<std::uint16_t>(bits | mask);
    } else {
        bits = static_cast<std::uint16_t>(bits & ~mask);
    }
    if (enable && (mask & AttrRight)) {
        bits &= ~(AttrLeft | AttrZeros);
    }
    if (enable && (mask & (AttrLeft | AttrZeros))) {
        bits &= ~AttrRight;
    }
    const auto removed = previous & ~bits;
    if ((removed & (AttrFloat | AttrExponent | AttrInteger | AttrJustify)) != 0) {
        const size_t frame =
            local_scope && !force_global ? find_local_frame(name) : local_variable_stack.size();
        auto& values =
            frame < local_display_stack.size() ? local_display_stack[frame] : global_display;
        if (auto it = values.find(name); it != values.end()) {
            auto& state = it->second;
            if ((previous & (AttrFloat | AttrExponent)) && !(bits & (AttrFloat | AttrExponent))) {
                state.number.reset();
                state.precision = 10;
            }
            if (!(bits & AttrInteger)) {
                state.base = 0;
            }
            if ((removed & (AttrInteger | AttrFloat | AttrExponent)) && !(bits & AttrJustify)) {
                state.width = 0;
            }
            if (state.width == 0 && !(bits & (AttrInteger | AttrFloat | AttrExponent))) {
                values.erase(it);
            }
        }
    }
    if (bits == AttrNone) {
        attrs_map->erase(name);
    }
    if (enable && config::dialect_policy().variables.typeset_attributes &&
        (mask & AttrUnique) != 0) {
        const size_t frame =
            local_scope && !force_global ? find_local_frame(name) : local_variable_stack.size();
        if (frame < local_variable_stack.size() && !parameter_local(name)) {
            return;
        }
        if (name == "argv") {
            auto arguments = positional_array();
            finish_indexed_assignment(name, frame, arguments);
            return;
        }
        IndexedArray* array =
            frame < local_variable_stack.size() ? get_local_array(name) : get_global_array(name);
        if (array != nullptr) {
            finish_indexed_assignment(name, frame, *array);
        } else if (const auto tie = parameter_tie(name, frame); tie && name == tie->scalar) {
            auto& elements = tie->global_special() ? *special_array(tie->array, true)
                                                   : (frame < local_array_stack.size()
                                                          ? local_array_stack[frame]
                                                          : global_array_variables)[tie->array];
            normalize_unique_indexed_array(name, frame, elements);
            update_tied_scalar(*tie, frame, elements);
        }
    }
}

void VariableManager::set_float_precision(const std::string& name, int precision, bool local_scope,
                                          bool force_global) {
    if (!is_valid_identifier(name)) {
        return;
    }
    if (local_scope && !force_global && !local_display_stack.empty()) {
        const size_t frame = find_local_frame(name);
        auto& values = frame < local_display_stack.size() ? local_display_stack[frame]
                                                          : local_display_stack.back();
        values[name].precision = precision;
    } else {
        global_display[name].precision = precision;
    }
}

VariableManager::DisplayState VariableManager::display_state(const std::string& name,
                                                             size_t frame) const {
    const auto& values =
        frame < local_display_stack.size() ? local_display_stack[frame] : global_display;
    const auto it = values.find(name);
    return it == values.end() ? DisplayState{} : it->second;
}

std::optional<double> VariableManager::get_float_value(const std::string& name) const {
    if (global_display.empty() && local_display_stack.empty()) {
        return std::nullopt;
    }
    const auto frame = find_local_frame(name);
    if ((attributes_for_frame(name, frame) & (AttrFloat | AttrExponent)) == 0) {
        return std::nullopt;
    }
    return display_state(name, frame).number;
}

std::uint16_t VariableManager::get_variable_attributes(const std::string& name) const {
    return attributes_for_frame(name, find_local_frame(name));
}

std::uint16_t VariableManager::attributes_for_frame(const std::string& name, size_t frame) const {
    const auto& attributes = frame < local_attribute_stack.size() ? local_attribute_stack[frame]
                                                                  : global_variable_attributes;
    const auto it = attributes.find(name);
    auto bits = it == attributes.end() ? AttrNone : it->second;
    if (bits != AttrNone && optind_has_initial_attribute_ && name == "OPTIND" &&
        &attributes == &global_variable_attributes && !evaluates_optind()) {
        bits = static_cast<std::uint16_t>(bits & ~AttrInteger);
    }
    if ((config::is_terminal_dimension(name) || config::is_identity_parameter(name) ||
         (config::active_profile().history && (name == "HISTSIZE" || name == "SAVEHIST"))) &&
        !(bits & AttrOrdinary)) {
        bits |= AttrInteger;
    }
    return bits;
}

std::uint16_t VariableManager::attributes_behind(const std::string& name,
                                                 const std::vector<HidingBinding>& bindings) const {
    for (auto it = bindings.rbegin(); it != bindings.rend(); ++it) {
        if (!it->is_global() &&
            (it->scalar || it->indexed || it->associative || it->empty_nameref)) {
            return static_cast<std::uint16_t>(it->attributes.value_or(AttrNone) |
                                              attributes_for_frame(name, it->frame));
        }
    }
    const bool global = !bindings.empty() && bindings.back().is_global();
    return static_cast<std::uint16_t>(
        (global ? bindings.back().attributes.value_or(AttrNone) : AttrNone) |
        attributes_for_frame(name, local_variable_stack.size()));
}

std::string VariableManager::transform_scalar(const std::string& name, size_t frame,
                                              const std::string& current, const std::string& value,
                                              bool append) {
    std::optional<double> number;
    int base = 0;
    auto text = transform_assigned_value(name, frame, current, value, append, &number, &base);
    const bool infer_width = config::dialect_policy().variables.typeset_attributes &&
                             !text.empty() &&
                             (attributes_for_frame(name, frame) & AttrJustify) != 0;
    if (number || base || infer_width) {
        auto& values =
            frame < local_display_stack.size() ? local_display_stack[frame] : global_display;
        auto& state = values[name];
        state.number = number;
        if (state.base == 0) {
            state.base = base;
        }
        if (infer_width && state.width == 0) {
            state.width = string_utils::character_count(text);
        }
    }
    return text;
}

long long VariableManager::evaluate_integer(const std::string& text, int* base) {
    if (text.empty()) {
        return 0;
    }
    const auto describe = [&](const std::runtime_error& error) {
        return std::string(error.what()) + " while evaluating $((" + text + "))";
    };
    try {
        return shell->get_interpreter()->evaluate_arithmetic_expression(text, nullptr, base);
    } catch (const ArithmeticError& error) {
        throw ArithmeticError(describe(error));
    } catch (const SubscriptError& error) {
        throw SubscriptError(describe(error));
    } catch (const InterpreterError& error) {
        if (error.kind == InterpreterError::Kind::SignalExit) {
            throw;
        }
        if (error.kind == InterpreterError::Kind::Runtime) {
            // The type tells the interpreter to drop the rest of the line, as in Bash.
            throw ArithmeticError(describe(error));
        }
        throw InterpreterError(describe(error), error.kind);
    } catch (const std::runtime_error& error) {
        // The type tells the interpreter to drop the rest of the line, as in Bash.
        throw ArithmeticError(describe(error));
    }
}

void VariableManager::evaluate_elements(std::vector<ArrayElement>& elements, bool integer,
                                        bool indexed) {
    for (auto& element : elements) {
        if (integer) {
            element.value = std::to_string(evaluate_integer(element.value));
        }
        if (indexed && element.key && !element.key->empty() && *element.key != "@" &&
            *element.key != "*") {
            element.key =
                std::to_string(shell->get_interpreter()->evaluate_value_subscript(*element.key));
        }
    }
}

std::string VariableManager::transform_assigned_value(const std::string& name, size_t frame,
                                                      const std::string& current,
                                                      const std::string& value, bool append,
                                                      std::optional<double>* scalar,
                                                      int* literal_base) const {
    const std::uint16_t attrs = attributes_for_frame(name, frame);
    if (attrs == AttrNone) {
        return append ? (current + value) : value;
    }
    std::string out;
    if ((attrs & (AttrFloat | AttrExponent)) != 0 && shell && shell->get_interpreter()) {
        const auto number = [](const std::string& text) {
            std::optional<double> real;
            const auto integer =
                shell->get_interpreter()->evaluate_arithmetic_expression(text, &real);
            return real.value_or(static_cast<double>(integer));
        };
        const auto state = display_state(name, frame);
        double result = number(value);
        if (append) {
            result += state.number ? *state.number : number(current);
        }
        if (scalar) {
            *scalar = result;
        }
        out = ShellScriptInterpreter::format_decimal(result, (attrs & AttrFloat) != 0,
                                                     state.precision);
    } else if ((attrs & AttrInteger) != 0 && shell != nullptr &&
               shell->get_interpreter() != nullptr) {
        const long long rhs = evaluate_integer(value, literal_base);
        // Arithmetic wraps on overflow, as in $(( )).
        auto result = append ? static_cast<long long>(
                                   static_cast<unsigned long long>(evaluate_integer(current)) +
                                   static_cast<unsigned long long>(rhs))
                             : rhs;
        if (result <= 0 && config::is_terminal_dimension(name) && !(attrs & AttrOrdinary)) {
            if (int size = shell->dialect_state.terminal.dimension(name); size > 0) {
                result = size;
            }
        }
        if (result <= 0 && config::dialect_policy().variables.typeset_attributes &&
            !(attrs & AttrOrdinary)) {
            if (name == "HISTSIZE") {
                result = 1;
            } else if (name == "SAVEHIST") {
                result = 0;
            }
        }
        out = std::to_string(result);
    } else {
        out = append ? (current + value) : value;
    }
    // Zsh stores the original spelling. Only scalar expansion and export change the case.
    if (config::dialect_policy().variables.typeset_attributes) {
        return out;
    }
    return apply_case(std::move(out), attrs);
}

std::string VariableManager::apply_case(std::string text, std::uint16_t attrs) {
    if ((attrs & AttrLowercase) != 0) {
        text = string_utils::to_lower_copy(text);
    } else if ((attrs & AttrUppercase) != 0) {
        text = string_utils::to_upper_copy(text);
    } else if ((attrs & AttrCapitalize) != 0) {
        text = string_utils::to_lower_copy(text);
        if (!text.empty()) {
            text.replace(0, 1, string_utils::to_upper_copy(text.substr(0, 1)));
        }
    }
    return text;
}

std::string VariableManager::appended_value(const std::string& name,
                                            const std::string& suffix) const {
    const std::string resolved = resolve_nameref_reference(name);
    return transform_assigned_value(resolved, find_local_frame(resolved),
                                    get_declared_value(resolved), suffix, true);
}

void VariableManager::shadow_readonly(const std::string& name) {
    hidden_readonly_.push_back({local_variable_stack.size(), name, is_local_variable(name)});
    readonly_manager_clear(name);
}

bool VariableManager::hides_caller_readonly(const std::string& name) const {
    return !config::is_posix_mode() && !config::dialect_policy().variables.typeset_attributes &&
           readonly_manager_is_declared(name) && is_local_variable(name) &&
           !is_current_local_variable(name);
}

bool VariableManager::inherits_locals() {
    return config::dialect_policy().variables.inherit_local_attributes && shell &&
           shell->get_shell_option(ShellOption::LocalvarInherit);
}

VariableManager::CallerReadonly::CallerReadonly(VariableManager& variables, std::string name)
    : variables_(variables),
      name_(std::move(name)),
      hidden_(variables.hides_caller_readonly(name_)) {
    if (hidden_) {
        variables_.shadow_readonly(name_);
    }
}

VariableManager::CallerReadonly::~CallerReadonly() {
    if (!hidden_ || variables_.is_current_local_variable(name_)) {
        return;
    }
    // The declaration failed before it created the local, so the variable of the caller is visible.
    variables_.show_caller_readonly(name_, variables_.local_variable_stack.size() - 1);
}

void VariableManager::show_caller_readonly(const std::string& name, size_t frame) {
    const auto hidden =
        std::find_if(hidden_readonly_.begin(), hidden_readonly_.end(), [&](const auto& entry) {
            return entry.local && entry.depth == frame + 1 && entry.name == name;
        });
    if (hidden != hidden_readonly_.end() && find_local_frame(name) < frame) {
        (void)hidden_readonly_.erase(hidden);
        readonly_manager_set(name);
    }
}

bool VariableManager::take_hidden_readonly(const std::string& name) {
    const auto hidden =
        std::find_if(hidden_readonly_.begin(), hidden_readonly_.end(),
                     [&](const auto& entry) { return !entry.local && entry.name == name; });
    if (hidden == hidden_readonly_.end()) {
        return false;
    }
    (void)hidden_readonly_.erase(hidden);
    return true;
}

void VariableManager::set_global_readonly(const std::string& name) {
    size_t depth = 1;
    while (depth <= local_variable_stack.size() && find_local_frame(name, depth) >= depth) {
        ++depth;
    }
    if (depth > local_variable_stack.size()) {
        readonly_manager_set(name);
        return;
    }
    // The entries are in the order of their scopes.
    const auto next = std::find_if(hidden_readonly_.begin(), hidden_readonly_.end(),
                                   [&](const auto& entry) { return entry.depth > depth; });
    (void)hidden_readonly_.insert(next, HiddenReadonly{depth, name, false});
}

VariableManager::GlobalReadonly::GlobalReadonly(VariableManager& variables, const std::string& name)
    : variables_(variables), name_(name), hidden_(variables.is_local_variable(name)) {
    if (hidden_) {
        visible_ = readonly_manager_is_declared(name_);
        variables_.take_hidden_readonly(name_) ? readonly_manager_set(name_)
                                               : readonly_manager_clear(name_);
    }
}

VariableManager::GlobalReadonly::~GlobalReadonly() {
    if (hidden_) {
        if (readonly_manager_is_declared(name_)) {
            variables_.set_global_readonly(name_);
        }
        visible_ ? readonly_manager_set(name_) : readonly_manager_clear(name_);
    }
}
