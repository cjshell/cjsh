/*
  tree_compound_executor.cpp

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
#include <cctype>
#include <cstddef>
#include <cstring>
#include <exception>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "arithmetic_evaluator.h"
#include "cjsh_filesystem.h"
#include "control_flow.h"
#include "coproc_command.h"
#include "dialect_syntax.h"
#include "double_bracket_command.h"
#include "error_out.h"
#include "flags.h"
#include "function_evaluator.h"
#include "function_export.h"
#include "grammar_rules.h"
#include "interpreter.h"
#include "interpreter_error.h"
#include "interpreter_utils.h"
#include "numeric_utils.h"
#include "parser_utils.h"
#include "prompt.h"
#include "read_command.h"
#include "readonly_command.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"
#include "string_utils.h"
#include "syntax_printer.h"
#include "syntax_tree.h"
#include "test_expression_utils.h"
#include "trap_command.h"
#include "tree_executor_internal.h"
#include "variable_manager.h"

using namespace cjsh::tree_detail;

namespace {

// Read the answer of `select` into REPLY. Return its number, or 0 for an answer without a number.
// An empty optional means that the input ended.
std::optional<long> read_select_answer(Shell* shell) {
    // Read the line as bash does, with the read builtin. Later readers of standard input then
    // get the bytes after this line.
    if (read_command({"read"}, shell) != 0) {
        return std::nullopt;
    }
    const std::string answer =
        shell->get_interpreter()->get_variable_manager().get_variable_value("REPLY");
    std::string_view reply = answer;
    while (!reply.empty() && std::isspace(static_cast<unsigned char>(reply.front()))) {
        reply.remove_prefix(1);
    }
    while (!reply.empty() && std::isspace(static_cast<unsigned char>(reply.back()))) {
        reply.remove_suffix(1);
    }
    long number = 0;
    const bool digits = std::all_of(reply.begin(), reply.end(), [](char ch) {
        return std::isdigit(static_cast<unsigned char>(ch)) != 0;
    });
    return digits && numeric_utils::parse_long_strict(reply, number) ? number : 0;
}

// Move each span of a tree back by offset, for a copy of its source that starts
// there. A backquote body keeps its spans, which index its unescaped text.
void shift_spans(syntax::List& list, size_t offset);

void shift_span(syntax::Span& span, size_t offset) {
    span.begin -= offset;
    span.end -= offset;
}

void shift_spans(syntax::Word& word, size_t offset);

void shift_spans(syntax::WordPart& part, size_t offset) {
    shift_span(part.span, offset);
    if (auto* parts = std::get_if<syntax::WordPart::Parts>(&part.payload)) {
        for (auto& child : *parts) {
            shift_spans(child, offset);
        }
    } else if (auto* elements = std::get_if<syntax::WordPart::Elements>(&part.payload)) {
        for (auto& element : *elements) {
            shift_spans(element, offset);
        }
    } else if (auto* substitution = std::get_if<syntax::WordPart::Substitution>(&part.payload);
               substitution && part.kind != syntax::WordPartKind::Backquote) {
        auto body = std::make_shared<syntax::List>(*substitution->body);
        shift_spans(*body, offset);
        substitution->body = std::move(body);
    }
}

void shift_spans(syntax::Word& word, size_t offset) {
    shift_span(word.span, offset);
    for (auto& part : word.parts) {
        shift_spans(part, offset);
    }
}

void shift_spans(syntax::Command& command, size_t offset) {
    shift_span(command.span, offset);
    if (command.kind == syntax::CommandKind::ArithmeticFor) {
    }
    for (auto* words : {&command.assignments, &command.words}) {
        for (auto& word : *words) {
            shift_spans(word, offset);
        }
    }
    for (auto& redirection : command.redirections) {
        shift_span(redirection.span, offset);
        shift_spans(redirection.target, offset);
        if (redirection.here_document) {
            auto document = std::make_shared<syntax::HereDocument>(*redirection.here_document);
            shift_span(document->body, offset);
            redirection.here_document = std::move(document);
        }
    }
    for (auto& list : command.lists) {
        shift_spans(list, offset);
    }
    for (auto& item : command.items) {
        for (auto& pattern : item.patterns) {
            shift_spans(pattern, offset);
        }
        if (item.body) {
            auto body = std::make_shared<syntax::List>(*item.body);
            shift_spans(*body, offset);
            item.body = std::move(body);
        }
    }
    for (auto& child : command.children) {
        shift_spans(child, offset);
    }
}

void shift_spans(syntax::List& list, size_t offset) {
    shift_span(list.span, offset);
    for (auto& item : list.items) {
        shift_span(item.span, offset);
        shift_span(item.and_or.span, offset);
        for (auto& pipeline : item.and_or.pipelines) {
            shift_span(pipeline.span, offset);
            for (auto& command : pipeline.commands) {
                shift_spans(command, offset);
            }
        }
    }
}

// The end of the last here-document body in the command, or end when it has none.
size_t here_document_end(const syntax::Command& command, size_t end);
size_t here_document_end(const syntax::List& list, size_t end);

size_t here_document_end(const syntax::WordPart& part, size_t end) {
    for (const auto& child : part.parts()) {
        end = here_document_end(child, end);
    }
    if (const auto* substitution = std::get_if<syntax::WordPart::Substitution>(&part.payload);
        substitution && part.kind != syntax::WordPartKind::Backquote) {
        end = here_document_end(*substitution->body, end);
    }
    return end;
}

size_t here_document_end(const syntax::Word& word, size_t end) {
    for (const auto& part : word.parts) {
        end = here_document_end(part, end);
    }
    return end;
}

size_t here_document_end(const syntax::List& list, size_t end) {
    for (const auto& item : list.items) {
        for (const auto& pipeline : item.and_or.pipelines) {
            for (const auto& command : pipeline.commands) {
                end = here_document_end(command, end);
            }
        }
    }
    return end;
}

size_t here_document_end(const syntax::Command& command, size_t end) {
    for (const auto& assignment : command.assignments) {
        end = here_document_end(assignment, end);
    }
    for (const auto& word : command.words) {
        end = here_document_end(word, end);
    }
    for (const auto& redirection : command.redirections) {
        end = here_document_end(redirection.target, end);
        if (redirection.here_document) {
            end = std::max(end, redirection.here_document->body.end);
        }
    }
    for (const auto& list : command.lists) {
        end = here_document_end(list, end);
    }
    for (const auto& item : command.items) {
        for (const auto& pattern : item.patterns) {
            end = here_document_end(pattern, end);
        }
        if (item.body) {
            end = here_document_end(*item.body, end);
        }
    }
    for (const auto& child : command.children) {
        end = here_document_end(child, end);
    }
    return end;
}

// Set the variable of a for or select loop, as the legacy loop evaluator did.
// A readonly variable reports an error and ends the loop.
bool assign_loop_variable(const std::string& name, const std::string& value) {
    if (!readonly_manager_can_assign(name, "assignment")) {
        return false;
    }
    return cjsh_env::set_shell_or_local_variable_value(shell.get(), name, value) ||
           cjsh_env::set_shell_variable_value(name, value);
}

bool is_simple_case_literal_match(std::string_view value, std::string_view pattern, bool& matched) {
    if (pattern == "*") {
        matched = true;
        return true;
    }
    if (syntax::may_have_extended_pattern(pattern) ||
        (!pattern.empty() &&
         (pattern.front() == '~' ||
          (pattern.front() == '=' && config::dialect_policy().expansion.equals_expansion))) ||
        pattern.find_first_of("\\'\"?[()|+@!") != std::string_view::npos) {
        return false;
    }
    const size_t star = pattern.find('*');
    if (star == std::string_view::npos) {
        matched = (value == pattern);
        return true;
    }
    if (star == 0 && pattern.find('*', 1) == std::string_view::npos) {
        const std::string_view suffix = pattern.substr(1);
        matched = value.size() >= suffix.size() &&
                  value.compare(value.size() - suffix.size(), suffix.size(), suffix) == 0;
        return true;
    }
    if (star == pattern.size() - 1) {
        const std::string_view prefix = pattern.substr(0, star);
        matched = value.size() >= prefix.size() && value.compare(0, prefix.size(), prefix) == 0;
        return true;
    }
    return false;
}

bool literal_start(const syntax::Word& word) {
    return !word.parts.empty() && word.parts.front().kind == syntax::WordPartKind::Literal;
}

}  // namespace

int ShellScriptInterpreter::execute_conditional(const std::vector<syntax::Word>& words,
                                                std::string_view source) {
    if (config::is_posix_mode()) {
        print_error({ErrorType::INVALID_ARGUMENT, "[[", "'[[' is disabled in POSIX mode", {}});
        return 2;
    }
    const ValueJoinScope join(*this, true);
    const auto text = [&](size_t i) {
        const auto span = words[i].span;
        return source.substr(span.begin, span.end - span.begin);
    };
    const auto value = [&](size_t i) {
        return words[i].parts.empty() ? std::string(text(i))
                                      : expand_match_word(words[i], source, false, true);
    };
    const auto regex_word = [&](size_t i) {
        syntax::Word word = words[i];
        if (word.parts.empty()) {
            return std::string(text(i));
        }
        std::string expression;
        if (config::active_profile().regex.expand_tilde) {
            const auto tilde = tilde_prefix(word, source);
            if (const auto home = tilde ? tilde_home(*tilde, source) : std::nullopt) {
                // The home directory is text, not an expression.
                for (const char ch : *home) {
                    if (std::string_view("\\.^$|()[]{}*+?").find(ch) != std::string_view::npos) {
                        expression += '\\';
                    }
                    expression += ch;
                }
                word = word_after_tilde_prefix(word, *tilde);
            }
        }
        for (size_t n = 0; n < word.parts.size(); ++n) {
            const auto& part = word.parts[n];
            if (part.kind == syntax::WordPartKind::Literal && n + 1 < word.parts.size() &&
                word.parts[n + 1].kind == syntax::WordPartKind::DoubleQuoted &&
                part.span.end == word.parts[n + 1].span.begin &&
                source.substr(part.span.begin, part.span.end - part.span.begin) == "$") {
                continue;
            }
            const bool quoted = part.kind == syntax::WordPartKind::SingleQuoted ||
                                part.kind == syntax::WordPartKind::DoubleQuoted ||
                                part.kind == syntax::WordPartKind::DollarSingleQuoted ||
                                part.kind == syntax::WordPartKind::Escape;
            const std::string_view literal =
                !quoted || !config::active_profile().regex.literal_quotes ? "" : "\\.^$|()[]{}*+?";
            std::string expanded;
            (void)expand_value_part(part, source, false, expanded);
            for (const char ch : expanded) {
                if (literal.find(ch) != std::string_view::npos) {
                    expression += '\\';
                }
                expression += ch;
            }
        }
        return expression;
    };
    const auto literal = [&](size_t i) {
        return words[i].parts.size() == 1 &&
               words[i].parts.front().kind == syntax::WordPartKind::Literal;
    };
    // The parity of the ! operators directly before a term.
    bool inverted = false;
    const auto trace = [&](std::string_view left, std::string_view op, std::string_view right) {
        const auto operand = [](std::string_view text) { return text.empty() ? "''" : text; };
        std::string line = std::exchange(inverted, false) ? "[[ ! " : "[[ ";
        line.append(left).append(op) += ' ';
        prompt::write_trace_line(line.append(operand(right)) + " ]]");
    };
    const auto binary = [&](size_t left_word, std::string_view op) {
        const auto left = value(left_word);
        const size_t right_word = left_word + 2;
        const auto trace_with = [&](std::string_view right) {
            if (traces()) {
                trace((left.empty() ? "''" : left) + " ", op, right);
            }
        };
        if (op == "=~") {
            const auto expression = regex_word(right_word);
            trace_with(expression);
            return match_regular_expression(left, expression);
        }
        if (op == "==" || op == "=" || op == "!=") {
            struct ScopedExtglob {
                bool saved;
                ~ScopedExtglob() {
                    config::extglob_enabled = saved;
                }
            } extglob_guard{config::extglob_enabled};
            config::extglob_enabled =
                config::dialect_policy().expansion.implicit_condition_extglob ||
                extglob_guard.saved;
            const auto pattern = expand_match_word(words[right_word], source, true, true);
            trace_with(pattern);
            const bool nocasematch =
                shell != nullptr && shell->get_shell_option(ShellOption::Nocasematch);
            const bool match = nocasematch ? match_pattern(string_utils::to_lower_copy(left),
                                                           string_utils::to_lower_copy(pattern))
                                           : match_pattern(left, pattern);
            return match == (op != "!=") ? 0 : 1;
        }
        const auto right = value(right_word);
        trace_with(right);
        if (op == "<" || op == ">") {
            const int order = std::strcoll(left.c_str(), right.c_str());
            return (op == "<" ? order < 0 : order > 0) ? 0 : 1;
        }
        if (const auto result =
                test_expression_utils::evaluate_file_comparison(left, std::string(op), right)) {
            return *result ? 0 : 1;
        }
        try {
            return test_expression_utils::evaluate_arithmetic_comparison(*this, left, op, right)
                       ? 0
                       : 1;
        } catch (const ArithmeticError& error) {
            if (config::dialect_policy().expansion.extended_patterns) {
                throw;
            }
            print_error({ErrorType::RUNTIME_ERROR, "[[", error.what(), {}});
            return 1;
        }
    };
    const auto unary = [&](std::string_view op, size_t operand_word) {
        auto operand = value(operand_word);
        if (traces()) {
            trace("", op, operand);
        }
        if (op == "-v" && literal_start(words[operand_word])) {
            // The expansion of m[$key] is the key itself. A quoted 'm[$key]' is data.
            operand = variable_manager.quote_associative_subscript(std::move(operand));
        }
        return evaluate_unary_condition(std::string(op), operand) ? 0 : 1;
    };
    // The parser accepted the words, so each operator has its operands. With RUN false, the
    // functions only move the position.
    size_t pos = 0;
    const auto is_operator = [&](std::string_view op) {
        return pos < words.size() && words[pos].parts.empty() && text(pos) == op;
    };
    const auto term = [&](const auto& self, const auto& list, bool run) -> int {
        size_t negations = 0;
        while (literal(pos) && text(pos) == "!") {
            ++pos;
            inverted = !inverted;
            ++negations;
        }
        const auto apply_negations = [negations](int status) {
            return (negations % 2 != 0 && status <= 1) ? static_cast<int>(status == 0) : status;
        };
        if (is_operator("(")) {
            ++pos;
            inverted = false;
            const int status = list(self, list, run);
            ++pos;
            return apply_negations(status);
        }
        const size_t first = pos++;
        if (literal(first) && syntax::is_condition_unary_operator(text(first))) {
            ++pos;
            return apply_negations(run ? unary(text(first), first + 1) : 0);
        }
        const bool has_operator = pos < words.size() &&
                                  (words[pos].parts.empty() || literal(pos)) &&
                                  syntax::is_condition_binary_operator(text(pos));
        if (has_operator) {
            const auto op = text(pos);
            pos += 2;
            return apply_negations(run ? binary(first, op) : 0);
        }
        return apply_negations(run ? unary("-n", first) : 0);
    };
    const auto list = [&](const auto& term_function, const auto& self, bool run) -> int {
        const auto conjunction = [&](bool active) {
            int status = term_function(term_function, self, active);
            while (is_operator("&&")) {
                ++pos;
                const int next = term_function(term_function, self, active && status == 0);
                status = status == 0 ? next : status;
            }
            return status;
        };
        int status = conjunction(run);
        while (is_operator("||")) {
            ++pos;
            const int next = conjunction(run && status == 1);
            status = status == 1 ? next : status;
        }
        return status;
    };
    return list(term, list, true);
}

int ShellScriptInterpreter::execute_compound(const syntax::Command& command,
                                             std::string_view source, size_t line) try {
    std::optional<JobSlotScope> job;
    if (config::dialect_policy().expansion.array_conditions &&
        (!command.lists.empty() || !command.items.empty())) {
        job.emplace(command.kind == syntax::CommandKind::Group);
    }
    const auto compound_tail = std::exchange(tail_context_, TailContext::None);
    // Run a nested list of this command. Its lines count from the command.
    const auto run = [&](const syntax::List& list) {
        return execute_tree_list(list, source, command.span.begin, line);
    };
    // Each iteration uses the same list and source. Keep the syntax check local to this loop.
    const auto prepare_loop_list = [&](const syntax::List& list) {
        const size_t first_line = line + count_lines(source, command.span.begin, list.span.begin);
        return [&, first_line, checked = std::optional<config::ShellDialect>{}]() mutable {
            return execute_tree_list(list, source, list.span.begin, first_line, false, &checked);
        };
    };
    // Set BASH_COMMAND and run the DEBUG trap for the head of a loop or a case command.
    const auto announce = [&](const auto& text) {
        if (tracks_command_text_ && !trap_manager_action_running()) {
            variable_manager.set_command_text(text());
        }
        return config::dialect_policy().execution.scoped_traps || run_debug_trap();
    };
    const auto head = [&] { return syntax::print_command_head(command, source); };
    // Trace and announce the head of a loop or a case command.
    const auto announce_head = [&] {
        if (traces() && !config::is_posix_mode()) {
            std::string text = head();
            text.resize(text.find_last_not_of(' ') + 1);
            prompt::write_trace_line(text);
        }
        return announce(head);
    };
    // True when the command must not go on after a list returned status.
    const auto stopped = [&](int status) {
        return control_flow.pending() || cjsh_env::exit_requested() || list_abort_ ||
               input_stop_depth == block_depth() + 1 ||
               shell_script_interpreter::detail::is_terminating_signal_exit_code(status) ||
               parameter_expansion_failed();
    };
    // A failure in a condition is a tested result, not an errexit.
    const auto test = [&](const syntax::List& list) {
        Shell::ErrexitScope scope(shell.get());
        return run(list);
    };
    // After a list of a loop: consume break and continue for this loop. True when
    // the loop ends, with status set to the status of the loop.
    const auto loop_ends = [&](int& status) {
        if (control_flow.pending()) {
            const int flow_status = control_flow.status();
            switch (control_flow.consume_loop()) {
                case ControlFlowKind::Continue:
                    status = 0;
                    return false;
                case ControlFlowKind::Break:
                    status = flow_status;
                    return true;
                default:
                    return true;  // return unwinds through the loop
            }
        }
        return stopped(status);
    };
    switch (command.kind) {
        case syntax::CommandKind::Coprocess:
            return run_coprocess(command.name,
                                 std::string(source.substr(command.span.begin,
                                                           command.span.end - command.span.begin)),
                                 shell.get(), [&] { return run(command.lists.front()); });
        case syntax::CommandKind::Dialect: {
            const auto target = config::parse_shell_dialect(command.name).value();
            config::ScopedDialect scope(target, true, true);
            tail_context_ = compound_tail;
            const int status = run(command.lists.front());
            if (status != 0 || cjsh_env::exit_requested()) {
                scope.discard_captured_options();
            }
            return status;
        }
        case syntax::CommandKind::Group: {
            if (command.lists.size() == 1) {
                tail_context_ = compound_tail;
                return execute_tree_list(command.lists.front(), source, command.span.begin, line);
            }
            // A Zsh always list runs before a return, break, or continue takes effect.
            const auto outer_error = std::exchange(zsh_try_error_, false);
            const auto outer_depth =
                std::exchange(try_input_depth_, eval_execution_depth + sourced_file_depth);
            int status = run(command.lists.front());
            try_input_depth_ = outer_depth;
            const bool error = *std::exchange(zsh_try_error_, outer_error);
            const auto interrupt = error ? interrupt_status_ : std::nullopt;
            if (interrupt) {
                clear_line_error();
                status = *interrupt;
            }
            if (cjsh_env::exit_requested() || parameter_expansion_failed()) {
                return status;
            }
            if (error) {
                list_abort_ = false;
            }
            const auto pending = std::exchange(control_flow, {});
            const auto save_flag = [&](const std::string& name, bool value) {
                std::optional<VariableManager::TempScalarSnapshot> saved;
                if (variable_manager.variable_is_set(name)) {
                    // Zsh sets the flag internally, even for readonly or exported parameters.
                    saved = variable_manager.bind_temporary_scalar(name, value ? "1" : "0", false);
                }
                return saved;
            };
            const auto saved_error = save_flag("TRY_BLOCK_ERROR", error);
            const auto saved_interrupt = save_flag(
                "TRY_BLOCK_INTERRUPT",
                shell_script_interpreter::detail::is_terminating_signal_exit_code(status));
            (void)set_last_status(status);
            (void)run(command.lists.back());
            const bool unhandled =
                error &&
                (!saved_error || variable_manager.get_variable_value("TRY_BLOCK_ERROR") != "0");
            if (saved_error && variable_manager.variable_is_set(saved_error->name)) {
                variable_manager.restore_temporary_scalar(*saved_error);
            }
            if (saved_interrupt && variable_manager.variable_is_set(saved_interrupt->name)) {
                variable_manager.restore_temporary_scalar(*saved_interrupt);
            }
            if (pending.pending()) {
                control_flow = pending;
            } else if (control_flow.consume_return()) {
                control_flow.request_return(status);
            }
            if (unhandled && interrupt) {
                if (!cjsh_env::exit_requested()) {
                    interrupt_evaluation(*interrupt);
                }
                return *interrupt;
            }
            return unhandled ? stop_failed_expansion(status) : status;
        }
        case syntax::CommandKind::If: {
            // lists: condition, body, [condition, body]..., [else body]
            const auto& lists = command.lists;
            size_t i = 0;
            for (; i + 1 < lists.size(); i += 2) {
                const int condition = test(lists[i]);
                if (stopped(condition)) {
                    return condition;
                }
                if (condition == 0) {
                    tail_context_ = compound_tail;
                    return run(lists[i + 1]);
                }
            }
            if (i < lists.size()) {
                tail_context_ = compound_tail;
                return run(lists[i]);
            }
            return 0;
        }
        case syntax::CommandKind::While:
        case syntax::CommandKind::Until: {
            LoopScope loop_scope(*this);
            auto run_condition = prepare_loop_list(command.lists[0]);
            auto run_body = prepare_loop_list(command.lists[1]);
            int status = 0;
            for (;;) {
                if (auto signal =
                        shell_script_interpreter::detail::collect_pending_signal_exit_code()) {
                    return set_last_status(*signal);
                }
                int condition;
                {
                    Shell::ErrexitScope scope(shell.get());
                    condition = run_condition();
                }
                if (control_flow.pending()) {
                    if (loop_ends(condition)) {
                        return condition;
                    }
                    continue;
                }
                if (stopped(condition)) {
                    return condition;
                }
                if ((condition == 0) != (command.kind == syntax::CommandKind::While)) {
                    return status;
                }
                status = run_body();
                if (loop_ends(status)) {
                    return status;
                }
            }
        }
        case syntax::CommandKind::Repeat: {
            const auto& word = command.words.front();
            std::string expression;
            if (!announce_head() || !expand_word_value(word, source, word.span.begin, expression) ||
                parameter_expansion_failed()) {
                return 1;
            }
            const auto count = evaluate_arithmetic_expression(expression);
            LoopScope loop_scope(*this);
            auto run_body = prepare_loop_list(command.lists.front());
            int status = 0;
            for (long long i = 0; i < count; ++i) {
                if (auto signal =
                        shell_script_interpreter::detail::collect_pending_signal_exit_code()) {
                    return set_last_status(*signal);
                }
                status = run_body();
                if (loop_ends(status)) {
                    break;
                }
            }
            return status;
        }
        case syntax::CommandKind::For:
        case syntax::CommandKind::Select: {
            const bool is_for = command.kind == syntax::CommandKind::For;
            std::vector<std::string> items;
            if (!command.has_in) {
                items = flags::get_positional_parameters();
            } else {
                for (const auto& word : command.words) {
                    expand_command_word(word, source, items);
                }
            }
            if (parameter_expansion_failed()) {
                return 1;
            }
            LoopScope loop_scope(*this);
            auto run_body = prepare_loop_list(command.lists.front());
            int status = 0;
            bool show_menu = true;
            if (!is_for && !announce_head()) {
                return 0;
            }
            for (size_t i = 0; is_for ? i < items.size() : !items.empty(); ++i) {
                if (auto signal =
                        shell_script_interpreter::detail::collect_pending_signal_exit_code()) {
                    return set_last_status(*signal);
                }
                if (is_for) {
                    if (!announce_head()) {
                        if (input_abandoned()) {
                            return 2;
                        }
                        continue;
                    }
                    if (variable_manager.is_circular_nameref(command.name)) {
                        if (!variable_manager.assign_variable(command.name, items[i])) {
                            return set_last_status(1);
                        }
                    } else if (variable_manager.is_nameref(command.name) &&
                               readonly_manager_can_assign(command.name, "assignment")) {
                        if (!variable_manager.retarget_nameref(command.name, items[i])) {
                            print_error({ErrorType::INVALID_ARGUMENT,
                                         "",
                                         items[i] + ": not a valid identifier",
                                         {}});
                            return set_last_status(1);
                        }
                    } else if (!assign_loop_variable(command.name, items[i])) {
                        return set_last_status(
                            config::is_posix_mode() ? cjsh_env::posix_error_exit(2) : 1);
                    }
                    for (const auto& name : command.additional_loop_names) {
                        ++i;
                        if (!assign_loop_variable(name, i < items.size() ? items[i] : "")) {
                            return set_last_status(1);
                        }
                    }
                } else {
                    if (show_menu) {
                        for (size_t n = 0; n < items.size(); ++n) {
                            std::cerr << (n + 1) << ") " << items[n] << '\n';
                        }
                        show_menu = false;
                    }
                    std::cerr << (cjsh_env::shell_variable_is_set("PS3")
                                      ? cjsh_env::get_shell_variable_value("PS3")
                                      : std::string("#? "))
                              << std::flush;
                    const auto dialect_answer = config::active_profile().select_answer;
                    const auto number = dialect_answer ? dialect_answer(shell.get())
                                                       : read_select_answer(shell.get());
                    if (!number) {
                        std::cout << '\n' << std::flush;
                        return 1;
                    }
                    if (variable_manager.get_variable_value("REPLY").empty()) {
                        show_menu = true;
                        continue;
                    }
                    // A number outside the list selects nothing.
                    std::string selected_value;
                    if (*number > 0 && static_cast<size_t>(*number) <= items.size()) {
                        selected_value = items[static_cast<size_t>(*number) - 1];
                    }
                    if (!assign_loop_variable(command.name, selected_value)) {
                        return set_last_status(1);
                    }
                }
                status = run_body();
                if (loop_ends(status)) {
                    return status;
                }
            }
            return status;
        }
        case syntax::CommandKind::Case: {
            if (!announce_head()) {
                return 0;
            }
            const syntax::Word& subject_word = command.words.front();
            std::string value_storage;
            std::string_view value_view;
            bool fast_subject = false;
            if (subject_word.parts.size() == 1 && &subject_word.parts[0] != skipped_part_ &&
                !shell->get_shell_option(ShellOption::Nounset)) {
                std::string_view param_name;
                if (extract_plain_param_name(subject_word.parts[0], source, param_name)) {
                    const auto lookup =
                        variable_manager.find_plain_scalar_ptr(std::string(param_name));
                    if (lookup.resolved) {
                        if (lookup.value != nullptr) {
                            value_view = *lookup.value;
                        }
                        fast_subject = true;
                    }
                }
            }
            if (!fast_subject) {
                const ValueJoinScope join(*this, true);
                value_storage = expand_match_word(subject_word, source, false, true);
                if (parameter_expansion_failed()) {
                    return 1;
                }
                value_view = value_storage;
            }
            const bool nocasematch = !config::is_posix_mode() && shell != nullptr &&
                                     shell->get_shell_option(ShellOption::Nocasematch);
            // Copy the subject before code runs that can change or free the variable.
            const auto own_subject = [&] {
                if (fast_subject) {
                    value_storage.assign(value_view.data(), value_view.size());
                    value_view = value_storage;
                    fast_subject = false;
                }
            };
            int status = 0;
            bool fall_through = false;  // the last body ended with ;&
            for (const auto& item : command.items) {
                if (!fall_through) {
                    const auto matches = [&](const syntax::Word& word) {
                        if (!nocasematch && word.parts.size() == 1 &&
                            word.parts[0].kind == syntax::WordPartKind::Literal &&
                            word.parts[0].generated_text().empty() &&
                            &word.parts[0] != skipped_part_) {
                            const std::string_view raw_pattern =
                                source.substr(word.span.begin, word.span.end - word.span.begin);
                            bool matched = false;
                            if (is_simple_case_literal_match(value_view, raw_pattern, matched)) {
                                return matched;
                            }
                        }
                        own_subject();
                        const ValueJoinScope join(*this, true);
                        const std::string pat = expand_match_word(word, source, true, true);
                        if (nocasematch) {
                            return match_pattern(string_utils::to_lower_copy(value_storage),
                                                 string_utils::to_lower_copy(pat), false);
                        }
                        return match_pattern(value_storage, pat, false);
                    };
                    if (!std::any_of(item.patterns.begin(), item.patterns.end(), matches)) {
                        continue;
                    }
                }
                const bool continue_matching = continues_case_matching(item.terminator);
                if (continue_matching) {
                    own_subject();
                }
                if (item.body && item.terminator != ";&" && !continue_matching &&
                    (compound_tail == TailContext::ZshCommand ||
                     config::dialect_policy().execution.reuse_tail_subshell)) {
                    tail_context_ = compound_tail;
                }
                status = item.body ? run(*item.body) : 0;
                if (stopped(status) || (item.terminator != ";&" && !continue_matching)) {
                    return status;
                }
                fall_through = item.terminator == ";&";
            }
            return status;
        }
        case syntax::CommandKind::Function: {
            std::vector<std::string> names;
            if (!command.name.empty()) {
                if (command.words.empty()) {
                    names.push_back(command.name);
                } else {
                    for (const auto& word : command.words) {
                        expand_command_word(word, source, names);
                    }
                    if (parameter_expansion_failed()) {
                        return 1;
                    }
                }
                for (const auto& name : names) {
                    if (readonly_function_manager_is(name)) {
                        print_error({ErrorType::INVALID_ARGUMENT,
                                     "readonly",
                                     name + ": readonly function",
                                     {}});
                        return 1;
                    }
                }
            }
            // The function keeps a copy of the source of its body, with its here-documents.
            const syntax::Command& body = command.children.front();
            const size_t begin = body.span.begin;
            auto definition = std::make_shared<function_evaluator::FunctionDefinition>();
            definition->tree_source = std::make_shared<const std::string>(
                source.substr(begin, here_document_end(body, body.span.end) - begin));
            syntax::List list;
            list.span = body.span;
            list.items.emplace_back();
            list.items.back().span = list.items.back().and_or.span = body.span;
            list.items.back().and_or.pipelines.emplace_back();
            list.items.back().and_or.pipelines.back().span = body.span;
            list.items.back().and_or.pipelines.back().commands.push_back(body);
            shift_spans(list, begin);
            definition->tree_list = std::make_shared<const syntax::List>(std::move(list));
            if (config::supports(config::DialectFeature::EmulationOptions)) {
                definition->emulation = shell->dialect_state.options.sticky;
            }
            definition->header_lines = count_lines(source, command.span.begin, begin);
            definition->tree_line = line + definition->header_lines;
            if (config::dialect_policy().execution.multiline_functions) {
                auto location = shell->dialect_state.definition_location(error_source, line);
                definition->defined_source = std::move(location.file);
                definition->tree_line = location.line - 1 + definition->header_lines;
            } else {
                definition->defined_source =
                    !error_source.empty() ? error_source : variable_manager.get_variable_value("0");
            }
            definition->sticky_dialect = config::sticky_dialect_for_definitions();
            if (command.name.empty()) {
                std::vector<std::string> parameters;
                for (const auto& word : command.words) {
                    expand_command_word(word, source, parameters);
                }
                if (parameter_expansion_failed()) {
                    return 1;
                }
                return execute_function_call({"(anon)", std::move(definition)},
                                             std::move(parameters));
            }
            for (const auto& name : names) {
                functions[name] = definition;
                trap_manager_function_defined(name, definition);
                if (config::dialect_policy().execution.functions_replace_hash) {
                    (void)cjsh_filesystem::remove_path_hash_entry(name);
                }
                if (exported_function_manager_is(name) ||
                    (config::dialect_policy().execution.allexport_functions &&
                     shell->get_shell_option(ShellOption::Allexport))) {
                    (void)exported_function_manager_set(
                        name, get_function_definition_text(name).value_or(name));
                }
            }
            return 0;
        }
        case syntax::CommandKind::Arithmetic: {
            long long value = 0;
            try {
                if (!evaluate_arithmetic_part(command.words.front().parts.front(), source, value,
                                              traces())) {
                    return 1;
                }
            } catch (const ArithmeticError& error) {
                print_error({ErrorType::RUNTIME_ERROR, "((", error.what(), {}});
                return config::dialect_policy().builtin.loop_error_status_two ? 2 : 1;
            } catch (const InterpreterError& error) {
                if (!config::dialect_policy().execution.stop_failed_expansion ||
                    error.kind != InterpreterError::Kind::Nounset) {
                    throw;
                }
                print_error({ErrorType::RUNTIME_ERROR, "((", error.what(), {}});
                return 2;
            }
            return value == 0 ? 1 : 0;
        }
        case syntax::CommandKind::Test:
            return execute_conditional(command.words, source);
        case syntax::CommandKind::ArithmeticFor: {
            const auto& parts = command.words;
            const auto evaluate = [&](const syntax::Word& word, long long& value) {
                if (!announce([&] { return syntax::print_loop_expression(word, source); })) {
                    value = 0;
                    return true;
                }
                std::string expression_storage;
                std::string_view expression;
                if (word.parts.empty()) {
                    const auto raw =
                        source.substr(word.span.begin, word.span.end - word.span.begin);
                    if (raw.find('\\') == std::string_view::npos) {
                        expression = raw;
                    } else {
                        expression_storage =
                            arithmetic_text(source, word.span.begin, word.span.end);
                        expression = expression_storage;
                    }
                } else {
                    if (!expand_arithmetic_text(word.parts, source, word.span.begin, word.span.end,
                                                expression_storage)) {
                        return false;
                    }
                    expression = expression_storage;
                }
                expression.remove_prefix(
                    std::min(expression.find_first_not_of(" \t\n"), expression.size()));
                if (expression.empty()) {
                    expression = "1";
                }
                if (traces()) {
                    trace_arithmetic_command(expression);
                }
                try {
                    value = evaluate_arithmetic_expression(expression);
                    return true;
                } catch (const std::exception& e) {
                    print_error(
                        {ErrorType::RUNTIME_ERROR,
                         "for",
                         std::string("failed to evaluate arithmetic expression: ") + e.what(),
                         {}});
                    return false;
                }
            };
            LoopScope loop_scope(*this);
            long long value = 0;
            if (!evaluate(parts[0], value)) {
                return 1;
            }
            auto run_body = prepare_loop_list(command.lists.front());
            int status = 0;
            for (;;) {
                if (auto signal =
                        shell_script_interpreter::detail::collect_pending_signal_exit_code()) {
                    return set_last_status(*signal);
                }
                if (!evaluate(parts[1], value)) {
                    return 1;
                }
                if (value == 0) {
                    return status;
                }
                status = run_body();
                if (loop_ends(status)) {
                    return status;
                }
                if (!evaluate(parts[2], value)) {
                    return 1;
                }
            }
        }
        default:
            return 1;
    }
} catch (const std::runtime_error& error) {
    compound_header_failed_ = true;
    return handle_runtime_exception(error);
}
