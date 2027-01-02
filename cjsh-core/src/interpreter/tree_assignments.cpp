/*
  tree_assignments.cpp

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

#include <algorithm>
#include <cstddef>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "error_out.h"
#include "grammar_rules.h"
#include "interpreter.h"
#include "interpreter_error.h"
#include "interpreter_utils.h"
#include "parser_utils.h"
#include "prompt.h"
#include "readonly_command.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"
#include "syntax_parser.h"
#include "syntax_tree.h"
#include "tree_executor_internal.h"
#include "variable_manager.h"

using namespace cjsh::tree_detail;

namespace {

// True when expand_value_part can expand the part, without side effects.
bool value_part_supported(const syntax::WordPart& part, std::string_view source, bool quoted) {
    switch (part.kind) {
        case syntax::WordPartKind::Literal:
        case syntax::WordPartKind::Escape:
        case syntax::WordPartKind::SingleQuoted:
        case syntax::WordPartKind::DollarSingleQuoted:
        case syntax::WordPartKind::CommandSubstitution:
        case syntax::WordPartKind::Backquote:
            return true;
        case syntax::WordPartKind::Arithmetic:
            return std::all_of(part.parts().begin(), part.parts().end(), [&](const auto& child) {
                return child.kind == syntax::WordPartKind::DollarSingleQuoted ||
                       value_part_supported(child, source, true);
            });
        case syntax::WordPartKind::DoubleQuoted:
            return std::all_of(part.parts().begin(), part.parts().end(),
                               [&](const syntax::WordPart& inner) {
                                   return value_part_supported(inner, source, true);
                               });
        case syntax::WordPartKind::ExtendedGlob:
            return config::extglob_enabled && !quoted &&
                   std::all_of(part.parts().begin(), part.parts().end(), [&](const auto& child) {
                       return value_part_supported(child, source, false);
                   });
        case syntax::WordPartKind::Parameter:
            return std::all_of(part.parts().begin(), part.parts().end(), [&](const auto& child) {
                return value_part_supported(child, source, quoted);
            });
        default:
            return false;
    }
}

// Return the array literal when LIST is only name=( ... ) up to END.
const syntax::WordPart* single_array_assignment(const syntax::List& list, size_t end) {
    if (list.items.size() != 1 || list.items.front().and_or.pipelines.size() != 1 ||
        list.items.front().and_or.pipelines.front().commands.size() != 1) {
        return nullptr;
    }
    const auto& command = list.items.front().and_or.pipelines.front().commands.front();
    if (command.assignments.size() != 1 || !command.words.empty() ||
        !command.redirections.empty()) {
        return nullptr;
    }
    const auto& parts = command.assignments.front().parts;
    return parts.back().kind == syntax::WordPartKind::ArrayLiteral && parts.back().span.end == end
               ? &parts.back()
               : nullptr;
}

bool part_runs_command(const syntax::WordPart& part, std::string_view source) {
    switch (part.kind) {
        case syntax::WordPartKind::CommandSubstitution:
        case syntax::WordPartKind::Backquote:
        case syntax::WordPartKind::ProcessSubstitution:
            return true;
        case syntax::WordPartKind::Parameter:
        case syntax::WordPartKind::Arithmetic: {
            // Nested text can hold a substitution that has no part of its own.
            const auto text =
                source.substr(part.span.begin + 1, part.span.end - part.span.begin - 1);
            return text.find('`') != std::string_view::npos ||
                   text.find("$(") != std::string_view::npos;
        }
        default:
            return std::any_of(part.parts().begin(), part.parts().end(),
                               [&](const auto& child) { return part_runs_command(child, source); });
    }
}

// For name="$name..." only expand the suffix if no other part can change the variable.
const syntax::WordPart* self_append_parameter(const syntax::Word& word, std::string_view source,
                                              size_t value_begin, std::string_view name) {
    if (word.parts.size() < 2 || word.parts[1].span.begin != value_begin ||
        (word.parts[1].kind != syntax::WordPartKind::Parameter &&
         word.parts[1].kind != syntax::WordPartKind::DoubleQuoted)) {
        return nullptr;
    }
    const auto* first = &word.parts[1];
    if (first->kind == syntax::WordPartKind::DoubleQuoted && !first->parts().empty() &&
        first->parts().front().span.begin == first->span.begin + 1) {
        first = &first->parts().front();
    }
    std::string_view parameter;
    if (!extract_plain_param_name(*first, source, parameter) || parameter != name) {
        return nullptr;
    }
    const auto can_change_value = [&](const auto& self, const syntax::WordPart& part) -> bool {
        switch (part.kind) {
            case syntax::WordPartKind::Parameter:
                return &part != first && !is_plain_parameter(parameter_name(source.substr(
                                             part.span.begin, part.span.end - part.span.begin)));
            case syntax::WordPartKind::Arithmetic:
            case syntax::WordPartKind::CommandSubstitution:
            case syntax::WordPartKind::Backquote:
                return true;
            default:
                return std::any_of(part.parts().begin(), part.parts().end(),
                                   [&](const auto& child) { return self(self, child); });
        }
    };
    for (const auto& part : word.parts) {
        if (can_change_value(can_change_value, part)) {
            return nullptr;
        }
    }
    return first;
}

}  // namespace

std::optional<int> ShellScriptInterpreter::try_tree_assignments(
    const syntax::Command& command, std::string_view source, bool redirections_applied,
    int default_status, VariableManager::ParameterScope* prefix_scope) try {
    if (command.kind != syntax::CommandKind::Simple || command.assignments.empty() ||
        (!command.words.empty() && !prefix_scope) ||
        (!command.redirections.empty() && !redirections_applied)) {
        return std::nullopt;
    }
    const bool xtrace_enabled = shell && shell->get_shell_option(ShellOption::Xtrace);
    for (const auto& word : command.assignments) {
        const auto& parts = word.parts;
        // A line continuation can split the text before the array into several literals.
        if (config::dialect_policy().variables.extended_assignments && parts.size() > 1 &&
            parts.back().kind == syntax::WordPartKind::ArrayLiteral &&
            std::all_of(parts.begin(), parts.end() - 1, [](const auto& part) {
                return part.kind == syntax::WordPartKind::Literal;
            })) {
            const auto target = syntax::join_word_prefix(word, source, parts.back().span.begin);
            if (target.empty() || target.back() != '=') {
                return std::nullopt;
            }
            bool append = false;
            const auto name =
                normalize_assignment_target(target.substr(0, target.size() - 1), append);
            if (!prefix_scope && command.assignments.size() == 1 && !xtrace_enabled &&
                default_status == 0) {
                pending_assignment_exit_status.reset();
                auto expansion = expand_array_assignment(
                    parts.back(), source, variable_manager.is_associative_array(name));
                return set_last_status(assign_array_values(name, expansion, append));
            }
            continue;
        }
        for (const auto& part : word.parts) {
            if (config::dialect_policy().variables.dense_arrays &&
                part.kind == syntax::WordPartKind::ArrayLiteral && &part == &parts.back()) {
                continue;
            }
            if (!value_part_supported(part, source, false)) {
                return std::nullopt;
            }
        }
    }
    // A single NAME=value or NAME+=value needs no list of assignment targets.
    const bool command_trace =
        xtrace_enabled && config::dialect_policy().execution.trace_redirections;
    if (!prefix_scope && command.assignments.size() == 1 && !command_trace) {
        const syntax::Word& word = command.assignments.front();
        const auto literal = source.substr(word.span.begin, word.span.end - word.span.begin);
        const size_t equals = literal.find('=');
        const syntax::WordPart* head = word.parts.empty() ? nullptr : &word.parts.front();
        if (equals != std::string_view::npos && equals > 0 && head != nullptr &&
            head->kind == syntax::WordPartKind::Literal && head->generated_text().empty() &&
            head->span.begin == word.span.begin && head->span.end > word.span.begin + equals) {
            const bool append = literal[equals - 1] == '+';
            const std::string name(literal.substr(0, append ? equals - 1 : equals));
            const size_t value_begin = word.span.begin + equals + 1;
            const auto* first =
                append ? nullptr : self_append_parameter(word, source, value_begin, name);
            if (first && !readonly_manager_is(name)) {
                pending_assignment_exit_status.reset();
                // The parameter that the append keeps is still checked for set -u.
                check_parameter_set(name);
                std::string suffix;
                // An expansion error throws, so a guard clears the skipped part.
                struct SkipScope {
                    const syntax::WordPart*& part;
                    ~SkipScope() {
                        part = nullptr;
                    }
                } skip_scope{skipped_part_};
                skipped_part_ = first;
                const bool expanded = expand_word_value(word, source, value_begin, suffix);
                if (!expanded || parameter_expansion_failed()) {
                    return set_last_status(1);
                }
                // A child that SIGINT ended can make this shell end by SIGINT too.
                if (auto signal =
                        shell_script_interpreter::detail::collect_expansion_signal_exit_code()) {
                    return set_last_status(*signal);
                }
                if (!variable_manager.assign_variable(name, suffix, true)) {
                    return set_last_status(1);
                }
                if (shell && shell->get_shell_option(ShellOption::Xtrace)) {
                    const std::string new_value = variable_manager.get_variable_value(name);
                    prompt::write_trace_line(name + '=' +
                                             (new_value.empty()
                                                  ? std::string()
                                                  : cjsh_env::quote_trace_value(new_value)));
                }
                const int status = pending_assignment_exit_status.value_or(default_status);
                pending_assignment_exit_status.reset();
                return set_last_status(status);
            }
            if (!xtrace_enabled && is_valid_identifier(name) &&
                word.parts.back().kind != syntax::WordPartKind::ArrayLiteral) {
                if (!append && !config::dialect_policy().variables.dense_arrays &&
                    word.parts.size() == 2 && word.parts[0].span.end == value_begin &&
                    word.parts[1].kind == syntax::WordPartKind::Arithmetic &&
                    word.parts[1].span.begin == value_begin &&
                    word.parts[1].span.end == word.span.end && !readonly_manager_is(name) &&
                    !variable_manager.is_nameref(name)) {
                    pending_assignment_exit_status.reset();
                    long long numeric_value = 0;
                    if (!evaluate_arithmetic_part(word.parts[1], source, numeric_value) ||
                        parameter_expansion_failed()) {
                        return set_last_status(1);
                    }
                    if (auto signal = shell_script_interpreter::detail::
                            collect_expansion_signal_exit_code()) {
                        return set_last_status(*signal);
                    }
                    const std::optional<int> substitution_status = pending_assignment_exit_status;
                    if (!variable_manager.assign_numeric_variable(name, numeric_value)) {
                        return set_last_status(
                            handle_env_assignment({name + "=" + std::to_string(numeric_value)}));
                    }
                    return set_last_status(substitution_status.value_or(default_status));
                }
                pending_assignment_exit_status.reset();
                std::string value;
                if (!expand_word_value(word, source, value_begin, value) ||
                    parameter_expansion_failed()) {
                    return set_last_status(1);
                }
                if (auto signal =
                        shell_script_interpreter::detail::collect_expansion_signal_exit_code()) {
                    return set_last_status(*signal);
                }
                const std::optional<int> substitution_status = pending_assignment_exit_status;
                const bool is_ro = readonly_manager_is(name) ||
                                   (variable_manager.is_nameref(name) &&
                                    readonly_manager_is(variable_manager.write_target_name(name)));
                if (is_ro) {
                    const int status =
                        handle_env_assignment({name + (append ? "+=" : "=") + value});
                    if (config::dialect_policy().execution.assignment_failure_aborts_list &&
                        status != 0) {
                        list_abort_ = true;
                    }
                    return set_last_status(status);
                }
                if (!variable_manager.assign_variable(
                        name, value, append, !config::dialect_policy().variables.dense_arrays)) {
                    if (config::dialect_policy().execution.assignment_failure_aborts_list) {
                        list_abort_ = true;
                    }
                    return set_last_status(1);
                }
                return set_last_status(substitution_status.value_or(default_status));
            }
        }
    }
    std::vector<std::string> assignments;
    std::vector<size_t> value_offsets;
    std::vector<bool> append_targets;
    std::vector<bool> dynamic_targets;
    auto find_assignment_equals = [](std::string_view text, bool allow_indexed) -> size_t {
        if (text.empty() || !is_valid_identifier_start(text[0])) {
            return text.find('=');
        }
        size_t idx = 1;
        while (idx < text.size() && is_valid_identifier_char(text[idx])) {
            ++idx;
        }
        if (allow_indexed && idx < text.size() && text[idx] == '[') {
            int depth = 0;
            char quote = '\0';
            while (idx < text.size()) {
                const char ch = text[idx];
                if (ch == '\\' && quote != '\'' && idx + 1 < text.size()) {
                    idx += 2;
                    continue;
                }
                if (quote != '\0') {
                    if (ch == quote) {
                        quote = '\0';
                    }
                    ++idx;
                    continue;
                }
                if (ch == '\'' || ch == '"') {
                    quote = ch;
                    ++idx;
                    continue;
                }
                if (ch == '[') {
                    ++depth;
                } else if (ch == ']') {
                    --depth;
                    if (depth == 0) {
                        ++idx;
                        break;
                    }
                }
                ++idx;
            }
        }
        if (idx < text.size() && text[idx] == '+') {
            ++idx;
        }
        if (idx < text.size() && text[idx] == '=') {
            return idx;
        }
        return text.find('=');
    };
    for (const auto& word : command.assignments) {
        const auto literal = source.substr(word.span.begin, word.span.end - word.span.begin);
        const size_t equals = find_assignment_equals(
            literal, config::dialect_policy().variables.extended_assignments);
        if (equals == std::string_view::npos || !equals) {
            return std::nullopt;
        }
        const size_t equals_offset = word.span.begin + equals;
        const bool dynamic_target =
            std::any_of(word.parts.begin(), word.parts.end(), [&](const auto& part) {
                return part.span.begin < equals_offset &&
                       (word_part_has_expansion(part) ||
                        part.kind != syntax::WordPartKind::Literal);
            });
        std::string prefix = syntax::join_word_prefix(word, source, equals_offset + 1);
        std::string target(prefix.substr(0, prefix.size() - 1));
        bool append = false;
        target = normalize_assignment_target(std::move(target), append);
        const std::string base_name = assignment_target_base_name(target);
        if (!is_valid_identifier(base_name) && !config::is_numeric_positional(base_name)) {
            return std::nullopt;
        }
        assignments.push_back(std::move(prefix));
        value_offsets.push_back(equals_offset + 1);
        append_targets.push_back(append);
        dynamic_targets.push_back(dynamic_target);
    }
    // The status of the last command substitution becomes the status of the command.
    pending_assignment_exit_status.reset();
    // Each assignment expands and takes effect before the next one, as POSIX and
    // bash 5.3 do: x=a y=$x sets y to a.
    const auto trace_xtrace_value = [](const std::string& val) -> std::string {
        return val.empty() ? std::string() : cjsh_env::quote_trace_value(val);
    };
    // Zsh applies an external prefix in the child. A readonly error ends only that command.
    const bool external_prefix = prefix_scope && prefix_scope->is_external();
    const bool combined_trace =
        xtrace_enabled && config::dialect_policy().execution.trace_after_assignments;
    std::string trace_line;
    std::optional<int> substitution_status;
    for (size_t i = 0; i < assignments.size(); ++i) {
        const syntax::Word& word = command.assignments[i];
        const std::string target = assignments[i].substr(0, assignments[i].size() - 1);
        bool append = append_targets[i];
        std::string expanded_target = target;
        const bool tilde_key =
            target.find("[~") != std::string::npos &&
            variable_manager.is_associative_array(assignment_target_base_name(target));
        if (dynamic_targets[i] || tilde_key) {
            syntax::Word target_word = word;
            const size_t end = value_offsets[i] - 1;
            target_word.span.end = end;
            target_word.parts.erase(
                std::remove_if(target_word.parts.begin(), target_word.parts.end(),
                               [end](const auto& part) { return part.span.begin >= end; }),
                target_word.parts.end());
            if (!target_word.parts.empty() && target_word.parts.back().span.end > end) {
                target_word.parts.back().span.end = end;
            }
            expanded_target.clear();
            if (!expand_assignment_target(target_word, source, tilde_key, expanded_target) ||
                parameter_expansion_failed()) {
                return set_last_status(1);
            }
        }
        std::string normalized_target = variable_manager.quote_associative_subscript(
            normalize_assignment_target(expanded_target, append));
        const std::string name = assignment_target_base_name(normalized_target);
        if (normalized_target.size() == name.size() + 2 &&
            config::dialect_policy().variables.extended_assignments) {
            // An expansion can give an empty subscript, which is element 0.
            if (!dynamic_targets[i] || variable_manager.is_associative_array(name)) {
                throw InterpreterError(normalized_target + ": bad array subscript",
                                       InterpreterError::Kind::ListAbort);
            }
            normalized_target.insert(normalized_target.size() - 1, 1, '0');
        }
        std::optional<DialectState::TraceScope> partial;
        if (prefix_scope) {
            prefix_scope->save(name);
        }
        if (command_trace) {
            trace_line += normalized_target + (append ? "+=" : "=");
            partial.emplace(shell->dialect_state.trace,
                            DialectState::Trace{shell->dialect_state.trace.output, &trace_line});
        }
        if (word.parts.back().kind == syntax::WordPartKind::ArrayLiteral) {
            auto expansion = expand_array_assignment(word.parts.back(), source,
                                                     variable_manager.is_associative_array(name));
            if (pending_assignment_exit_status) {
                substitution_status = std::exchange(pending_assignment_exit_status, std::nullopt);
            }
            if (command_trace) {
                append_command_trace_array(trace_line, expansion);
                trace_line.push_back(' ');
            } else {
                trace_array_assignment(normalized_target + (append ? "+=" : "="), word.parts.back(),
                                       source, expansion);
            }
            const int status =
                assign_array_values(normalized_target, expansion, append, external_prefix);
            if (status != 0) {
                return set_last_status(status);
            }
            continue;
        }
        const size_t rhs_start = assignments[i].size();
        if (!expand_word_value(word, source, value_offsets[i], assignments[i]) ||
            parameter_expansion_failed()) {
            return set_last_status(1);
        }
        if (auto signal = shell_script_interpreter::detail::collect_expansion_signal_exit_code()) {
            return set_last_status(*signal);
        }
        if (pending_assignment_exit_status) {
            substitution_status = pending_assignment_exit_status;
        }
        if (!config::dialect_policy().variables.extended_assignments &&
            normalized_target.find('[') != std::string::npos) {
            print_error({ErrorType::SYNTAX_ERROR,
                         "assignment",
                         "[POSIX005] Arrays are disabled in POSIX mode",
                         {}});
            return set_last_status(cjsh_env::posix_error_exit(2));
        }
        const std::string rhs_value = assignments[i].substr(rhs_start);
        if (command_trace) {
            trace_line += cjsh_env::quote_trace_value(rhs_value) + " ";
        } else if (combined_trace) {
            if (!trace_line.empty()) {
                trace_line += ' ';
            }
            trace_line += normalized_target + (append ? "+=" : "=") + trace_xtrace_value(rhs_value);
        } else if (xtrace_enabled) {
            prompt::write_trace_line(normalized_target + (append ? "+=" : "=") +
                                     trace_xtrace_value(rhs_value));
        }
        // A readonly target, or a nameref to one, reports its error and ends the command.
        if (readonly_manager_is(name) ||
            readonly_manager_is(variable_manager.write_target_name(normalized_target))) {
            const int status = handle_env_assignment({assignments[i]}, 0, external_prefix);
            if (config::dialect_policy().execution.assignment_failure_aborts_list && status != 0) {
                list_abort_ = true;
            }
            return set_last_status(status);
        }
        if (!variable_manager.assign_variable(normalized_target, rhs_value, append,
                                              !config::dialect_policy().variables.dense_arrays)) {
            (void)variable_manager.report_element_of_nameref(normalized_target, true);
            if (config::dialect_policy().execution.assignment_failure_aborts_list) {
                list_abort_ = true;
            }
            return set_last_status(1);
        }
    }
    if (prefix_scope) {
        prefix_scope->trace = std::move(trace_line);
        pending_assignment_exit_status.reset();
        return 0;
    }
    if (command_trace || combined_trace) {
        prompt::write_trace_line(trace_line);
    }
    return set_last_status(substitution_status.value_or(default_status));
} catch (const std::runtime_error& error) {
    // The expansion stops at a signal or an expansion error with an exception.
    return set_last_status(handle_runtime_exception(error));
}

// Expand NAME[key] with the text after it. With EXPAND_TILDE, the key can start with a tilde
// prefix. With KEY_ONLY, the text is the key of an array element and has no name.
bool ShellScriptInterpreter::expand_assignment_target(const syntax::Word& target,
                                                      std::string_view source, bool expand_tilde,
                                                      std::string& out, bool key_only) {
    const ValueJoinScope join(*this, true);
    const auto text = source.substr(target.span.begin, target.span.end - target.span.begin);
    const size_t subscript_open = text.find('[');
    const size_t subscript_close = text.rfind(']');
    if (config::dialect_policy().variables.dense_arrays &&
        subscript_open != std::string_view::npos && subscript_close > subscript_open &&
        variable_manager.is_associative_array(std::string(text.substr(0, subscript_open)))) {
        const auto subscript =
            text.substr(subscript_open + 1, subscript_close - subscript_open - 1);
        if (zsh_associative_quote(subscript)) {
            if (subscript.find('$') == std::string_view::npos &&
                subscript.find(static_cast<char>(0x60)) == std::string_view::npos) {
                out.assign(text);
                return true;
            }
            std::string expanded;
            if (!expand_word_value(target, source, target.span.begin, expanded)) {
                return false;
            }
            const size_t expanded_open = expanded.find('[');
            const size_t expanded_close = expanded.rfind(']');
            if (expanded_open == std::string::npos || expanded_close <= expanded_open) {
                return false;
            }
            out.assign(expanded.substr(0, expanded_open + 1));
            out += subscript.front();
            out.append(expanded, expanded_open + 1, expanded_close - expanded_open - 1);
            out += subscript.back();
            out.append(expanded.substr(expanded_close));
            return true;
        }
    }
    const size_t open = text.find("[~");
    const size_t close = text.rfind(']');
    if (expand_tilde && open < close && close != std::string_view::npos) {
        syntax::Word key;
        key.span = {target.span.begin + open + 1, target.span.begin + close};
        append_word_range(key, target, key.span.begin, key.span.end);
        const auto prefix = tilde_prefix(key, source);
        if (const auto home = prefix ? tilde_home(*prefix, source) : std::nullopt) {
            const auto rest = word_after_tilde_prefix(key, *prefix);
            out.append(text.substr(0, open + 1));
            out += *home;
            const bool expanded = expand_word_value(rest, source, rest.span.begin, out);
            out.append(text.substr(close));
            return expanded;
        }
    }
    // The subscript of an indexed array is arithmetic text, where single quotes stay.
    const bool single_quoted =
        std::any_of(target.parts.begin(), target.parts.end(), [](const auto& part) {
            return part.kind == syntax::WordPartKind::SingleQuoted ||
                   part.kind == syntax::WordPartKind::DollarSingleQuoted;
        });
    const size_t name_end = text.find('[');
    if (single_quoted && !key_only && name_end != std::string_view::npos &&
        !variable_manager.is_associative_array(std::string(text.substr(0, name_end)))) {
        return expand_arithmetic_text(target.parts, source, target.span.begin, target.span.end,
                                      out);
    }
    return expand_word_value(target, source, target.span.begin, out);
}

std::vector<VariableManager::ArrayElement> ShellScriptInterpreter::expand_array_assignment(
    const syntax::WordPart& array, std::string_view source, bool associative, bool declaration,
    bool splits_pairs) {
    const auto& words = std::get<syntax::WordPart::Elements>(array.payload);

    const bool keyed = !words.empty() && syntax::array_element_key(words.front(), source);
    const bool pairs = associative && !keyed;

    std::vector<VariableManager::ArrayElement> out;
    out.reserve(words.size());
    std::vector<std::string> fields;
    for (const auto& word : words) {
        const auto element_key = syntax::array_element_key(word, source);
        const auto key = pairs ? std::nullopt : element_key;
        // In k=(key [x]=$y), the last word is a value. It has the form of an element, so it does
        // not split.
        if (!key && (!associative || (pairs && splits_pairs && !element_key) ||
                     config::dialect_policy().variables.dense_arrays)) {
            fields.clear();
            expand_word_fields(word, source, fields, nullptr,
                               config::dialect_policy().variables.dense_arrays
                                   ? Pathnames::ArrayElement
                                   : Pathnames::All);
            for (auto& field : fields) {
                out.push_back({std::move(field), std::nullopt, false});
            }
            continue;
        }
        VariableManager::ArrayElement element;
        size_t value_begin = word.span.begin;
        if (key) {
            syntax::Word target;
            target.span = {word.span.begin, key->close + 1};
            append_word_range(target, word, target.span.begin, target.span.end);
            std::string text;
            (void)expand_assignment_target(target, source, associative, text, true);
            element.key = text.substr(1, text.size() - 2);
            element.append = source[key->equals - 1] == '+';
            value_begin = key->equals + 1;
        }
        if (value_begin < word.span.end) {
            // In k=(key value), only the key uses a space. In a declaration, both words do.
            const ValueJoinScope join(*this, pairs && (declaration || out.size() % 2 == 0));
            (void)expand_word_value(word, source, value_begin, element.value);
        }

        out.push_back(std::move(element));
    }
    check_expansion_signals();

    return out;
}

bool ShellScriptInterpreter::assign_array_text(const std::string& text, const std::string& name,
                                               bool append, bool force_global) {
    return variable_manager.assign_array_literal(
        name, expand_array_text(text, name, variable_manager.is_associative_array(name)), append,
        force_global);
}

std::vector<VariableManager::ArrayElement> ShellScriptInterpreter::expand_array_text(
    const std::string& text, const std::string& name, bool associative) {
    const std::string source = "a=" + text;
    std::optional<syntax::List> list;
    try {
        list = syntax::parse_program(
            source, syntax::with_runtime_extensions(syntax::current_grammar_rules()));
    } catch (const syntax::SyntaxError& error) {
        throw InterpreterError(name + ": " + error.what() + ": array declaration failed",
                               InterpreterError::Kind::ListAbort);
    }
    const syntax::WordPart* array = single_array_assignment(*list, source.size());
    if (array == nullptr) {
        throw InterpreterError(name + ": syntax error: array declaration failed",
                               InterpreterError::Kind::ListAbort);
    }
    // The text can come from data, so it cannot run a command.
    for (const auto& word : std::get<syntax::WordPart::Elements>(array->payload)) {
        if (std::any_of(word.parts.begin(), word.parts.end(),
                        [&](const auto& part) { return part_runs_command(part, source); })) {
            throw InterpreterError(
                name + ": an array value cannot run a command: array declaration failed",
                InterpreterError::Kind::ListAbort);
        }
    }
    return expand_array_assignment(*array, source, associative);
}

bool ShellScriptInterpreter::traces() const {
    return shell && shell->get_shell_option(ShellOption::Xtrace);
}

void ShellScriptInterpreter::trace_arithmetic_command(std::string_view expression) {
    prompt::write_trace_line("(( " + std::string(expression) + " ))");
}

void ShellScriptInterpreter::append_command_trace_array(
    std::string& line, const std::vector<VariableManager::ArrayElement>& elements) {
    line += "( ";
    for (const auto& element : elements) {
        if (element.key) {
            line +=
                "[" + cjsh_env::quote_trace_value(*element.key) + (element.append ? "]+=" : "]=");
        }
        line += cjsh_env::quote_trace_value(element.value) + " ";
    }
    line.push_back(')');
}

void ShellScriptInterpreter::trace_array_assignment(
    const std::string& target, const syntax::WordPart& array, std::string_view source,
    const std::vector<VariableManager::ArrayElement>& elements, bool declaration) const {
    if (!traces()) {
        return;
    }
    std::string line = target + "(";
    if (declaration) {
        // Bash quotes each expanded element of a declaration utility.
        for (const auto& element : elements) {
            if (element.key) {
                line += "[" + cjsh_env::quote_shell_value(*element.key) +
                        (element.append ? "]+=" : "]=");
            }
            line += cjsh_env::quote_shell_value(element.value) + " ";
        }
    } else if (config::dialect_policy().variables.trace_array_source) {
        // Bash traces the text of the elements.
        for (const auto& word : std::get<syntax::WordPart::Elements>(array.payload)) {
            line.append(source.substr(word.span.begin, word.span.end - word.span.begin)) += ' ';
        }
    } else {
        for (const auto& element : elements) {
            if (element.key) {
                line += "[" + *element.key + (element.append ? "]+=" : "]=");
            }
            line += (element.value.empty() ? std::string()
                                           : cjsh_env::quote_trace_value(element.value)) +
                    " ";
        }
    }
    if (line.back() == ' ') {
        line.pop_back();
    }
    prompt::write_trace_line(line + ")");
}

// Assign the array of a declaration operand such as declare -a name=( ... ). The variable
// gets its attributes first. The utility then receives only the name.
void ShellScriptInterpreter::assign_declaration_array(const std::string& utility,
                                                      const std::vector<std::string>& options,
                                                      std::string target,
                                                      const syntax::WordPart& array,
                                                      std::string_view source) {
    const std::string text = target;
    target.pop_back();
    bool append = false;
    std::string name = normalize_assignment_target(target, append);
    const bool makes_local = utility != "export" && utility != "readonly";
    std::string flags;
    for (const auto& option : options) {
        for (const char flag : option.substr(option.front() == '-' ? 1 : option.size())) {
            if (std::string_view(makes_local ? "aAcgIiluEF" : "aA").find(flag) !=
                std::string_view::npos) {
                flags.push_back(flag);
            }
        }
    }
    if (makes_local && is_valid_identifier(name) && variable_manager.has_any_nameref()) {
        const bool global = in_function_scope() && flags.find('g') != std::string::npos;
        const std::string resolved = variable_manager.declaration_target(name, global);
        // As in Bash, -a and -A make the first name the array if no reference has a target.
        if ((resolved != name || global || !in_function_scope()) &&
            flags.find_first_of("aA") != std::string::npos &&
            !config::dialect_policy().variables.typeset_attributes &&
            variable_manager.is_empty_nameref(resolved, global)) {
            variable_manager.replace_nameref_with_array(name, global, true);
        } else {
            name = resolved;
        }
    }
    // readonly -a and readonly -A declare the variable that a reference selects.
    std::optional<VariableManager::GlobalReadonly> circular_readonly;
    if (!makes_local && is_valid_identifier(name) && variable_manager.has_any_nameref()) {
        bool circular = false;
        const std::string resolved = variable_manager.resolve_nameref_reference(name, &circular);
        if (circular && !is_valid_identifier(resolved)) {
            return;  // A cycle through an array element has no variable for the array.
        }
        if (flags.empty()) {
            // The assignment follows the reference.
        } else if (circular) {
            circular_readonly.emplace(variable_manager, name);
            if (!variable_manager.prepare_circular_write(resolved, true)) {
                throw InterpreterError(name + ": array declaration failed",
                                       InterpreterError::Kind::ListAbort);
            }
        } else if (!variable_manager.is_empty_nameref(resolved)) {
            name = resolved;
        }
    }
    const bool circular = circular_readonly.has_value();
    if (is_valid_identifier(name)) {
        const bool global = flags.find('g') != std::string::npos || !in_function_scope();
        const bool shadows_module = makes_local && !global &&
                                    (config::active_profile().modules != nullptr) &&
                                    config::active_profile().readonly_parameter &&
                                    config::active_profile().readonly_parameter(name);
        using HiddenGlobal = cjsh_env::TemporaryEnvAssignmentScope::HiddenGlobal;
        const bool changes_global = makes_local && flags.find('g') != std::string::npos &&
                                    !config::dialect_policy().variables.typeset_attributes;
        const auto is_readonly = [&] {
            // declare -g does not change a readonly local or prefix variable of the same name.
            if (!changes_global) {
                return readonly_manager_is(name);
            }
            if (const HiddenGlobal hidden(name); hidden.exists()) {
                return hidden.is_readonly();
            }
            const VariableManager::GlobalReadonly global_readonly(variable_manager, name);
            return readonly_manager_is(name);
        };
        const bool inherits =
            flags.find('I') != std::string::npos || VariableManager::inherits_locals();
        const bool hides_readonly =
            makes_local && !global && !inherits && variable_manager.hides_caller_readonly(name);
        if (is_readonly() && !shadows_module && !hides_readonly) {
            throw InterpreterError(name + ": readonly variable", InterpreterError::Kind::ListAbort);
        }
        const bool associative = flags.find('A') != std::string::npos;
        std::optional<std::vector<VariableManager::ArrayElement>> visible_expansion;
        std::optional<HiddenGlobal> hidden_global;
        if (makes_local && flags.find('g') != std::string::npos && HiddenGlobal::any_prefix()) {
            // The elements read the prefix value, so expand them before the global replaces it.
            const std::string resolved = variable_manager.write_target_name(name, true);
            const bool indexed = !associative && (flags.find('a') != std::string::npos ||
                                                  !HiddenGlobal(resolved).is_associative());
            if (HiddenGlobal(resolved).exists()) {
                visible_expansion =
                    expand_array_assignment(array, source, !indexed, true, !associative);
            }
            // A substitution that runs in this shell can remove the prefix. Look it up again.
            hidden_global.emplace(resolved);
            if (visible_expansion && hidden_global->exists()) {
                VariableManager::evaluate_elements(
                    *visible_expansion,
                    flags.find('i') != std::string::npos || hidden_global->is_integer(), indexed);
                hidden_global->show();
            }
        }
        const bool declares = makes_local ? (!global || !flags.empty()) : !flags.empty();
        const bool local = makes_local ? !global : is_local_variable(name) && !circular;
        // The type of a hidden variable does not change how the elements of a new local expand.
        // As in Bash, this is also true when the local inherits that type.
        const bool hides_type =
            declares && makes_local && local && !variable_manager.is_current_local_variable(name);
        const bool has_associative_type =
            declares && !local
                ? variable_manager.is_global_associative_array(
                      makes_local ? variable_manager.resolve_global_reference(name) : name)
                : variable_manager.is_associative_array(name);
        // Expand the values first. They can read the variable that the new local hides.
        // As in Bash, a command without -A expands the words before it finds the array type.
        const auto expansion =
            visible_expansion
                ? std::move(*visible_expansion)
                : expand_array_assignment(array, source,
                                          associative || (!hides_type && has_associative_type),
                                          true, !associative);
        if (!makes_local && in_function_scope() &&
            !config::dialect_policy().variables.typeset_attributes &&
            variable_manager.is_empty_nameref(variable_manager.resolve_nameref_reference(name))) {
            // As in Bash, the global variable NAME gets a new array, also for +=. The command then
            // reports a local reference.
            const bool is_local = is_local_variable(name);
            const VariableManager::GlobalReadonly hides_local(variable_manager, name);
            if (readonly_manager_is(name)) {
                throw InterpreterError(name + ": readonly variable",
                                       InterpreterError::Kind::ListAbort);
            }
            if (variable_manager.is_empty_nameref(name, true) || !is_local) {
                variable_manager.replace_nameref_with_array(name, true, true);
            }
            if ((!flags.empty() &&
                 !variable_manager.declare_array_attribute(name, associative, false, true)) ||
                !variable_manager.assign_array_literal(name, expansion, false, true)) {
                throw InterpreterError(name + ": array declaration failed",
                                       InterpreterError::Kind::ListAbort);
            }
            return;
        }
        std::optional<VariableManager::GlobalReadonly> global_readonly;
        if (changes_global && !(hidden_global && hidden_global->exists())) {
            global_readonly.emplace(variable_manager, name);
        }
        if (declares) {
            if (makes_local && local && !variable_manager.is_current_local_variable(name)) {
                // The values are complete, so they cannot write to the variable of the caller.
                const VariableManager::CallerReadonly caller_readonly(variable_manager, name);
                variable_manager.declare_local(name, flags.find('I') != std::string::npos);
            }
            for (const auto [flag, attribute] : {std::pair{'i', VariableManager::AttrInteger},
                                                 std::pair{'l', VariableManager::AttrLowercase},
                                                 std::pair{'u', VariableManager::AttrUppercase},
                                                 std::pair{'c', VariableManager::AttrCapitalize}}) {
                if (flags.find(flag) != std::string::npos) {
                    variable_manager.set_variable_attribute(name, attribute, true, local, !local);
                }
            }
            // A plain local a=( ... ) keeps an associative array of the same scope.
            const bool keeps_type = !associative &&
                                    (!local || variable_manager.is_current_local_variable(name)) &&
                                    flags.find('a') == std::string::npos &&
                                    (local ? variable_manager.is_associative_array(name)
                                           : variable_manager.is_global_associative_array(name));
            // As in Bash, readonly -a NAME+=( ... ) keeps the value of a local as an element.
            const auto old_value = !makes_local && local && append
                                       ? variable_manager.get_variable_if_set(name)
                                       : std::nullopt;
            const bool was_array = variable_manager.is_indexed_array(name) ||
                                   variable_manager.is_associative_array(name);
            if (!keeps_type &&
                !variable_manager.declare_array_attribute(name, associative, local, !local)) {
                throw InterpreterError(
                    name + ": cannot convert " +
                        (associative ? "indexed to associative" : "associative to indexed") +
                        " array: array declaration failed",
                    InterpreterError::Kind::ListAbort);
            }
            if (old_value && !was_array) {
                (void)variable_manager.assign_variable(name, *old_value);
            }
        }
        trace_array_assignment(text, array, source, expansion, true);
        const bool ok = variable_manager.assign_array_literal(name, expansion, append,
                                                              (makes_local && global) || circular);
        if (!ok) {
            throw InterpreterError(name + ": array declaration failed",
                                   InterpreterError::Kind::ListAbort);
        }
        return;
    }
    throw InterpreterError(is_valid_identifier(assignment_target_base_name(name))
                               ? name + ": cannot assign list to array member"
                               : name + ": array declaration failed",
                           InterpreterError::Kind::ListAbort);
}
