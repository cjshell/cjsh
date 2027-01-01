/*
  tree_executor.cpp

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

#include <fcntl.h>
#include <signal.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "builtin.h"
#include "cjsh_filesystem.h"
#include "control_flow.h"
#include "dialect_builtins.h"
#include "dialect_jobs.h"
#include "dialect_prefixes.h"
#include "dialect_syntax.h"
#include "error_out.h"
#include "exec.h"
#include "flags.h"
#include "function_ref.h"
#include "grammar_rules.h"
#include "interpreter.h"
#include "interpreter_error.h"
#include "interpreter_utils.h"
#include "job_control.h"
#include "numeric_utils.h"
#include "parser.h"
#include "parser_utils.h"
#include "pipeline_status_utils.h"
#include "pipeline_timer.h"
#include "prompt.h"
#include "readonly_command.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"
#include "signal_handler.h"
#include "syntax_parser.h"
#include "syntax_printer.h"
#include "syntax_tree.h"
#include "trap_command.h"
#include "tree_executor_internal.h"
#include "variable_manager.h"

using namespace cjsh::tree_detail;

namespace {

// These commands apply errexit and ERR while executing their bodies.
bool body_checks_status(syntax::CommandKind kind) {
    return kind != syntax::CommandKind::Simple && kind != syntax::CommandKind::Subshell &&
           kind != syntax::CommandKind::Test && kind != syntax::CommandKind::Arithmetic;
}

std::string literal_command_name(const syntax::Command& command, std::string_view source) {
    if (command.kind != syntax::CommandKind::Simple || command.words.empty()) {
        return {};
    }
    // Line continuations split a literal word into parts. A word with a quote is
    // never an alias name.
    std::string name;
    for (const auto& part : command.words.front().parts) {
        if (part.kind != syntax::WordPartKind::Literal) {
            return {};
        }
        name.append(source.substr(part.span.begin, part.span.end - part.span.begin));
    }
    return name;
}

const std::string* command_alias(const syntax::Command& command, std::string_view source) {
    const auto& aliases = shell->get_aliases();
    const auto alias = aliases.find(literal_command_name(command, source));
    return alias == aliases.end() ? nullptr : &alias->second;
}

}  // namespace

int ShellScriptInterpreter::execute_tree_list(
    const syntax::List& list, std::string_view source, size_t begin, size_t line,
    bool source_command, std::optional<config::ShellDialect>* checked_dialect) {
    const auto dialect = config::shell_dialect();
    const auto* validation = config::dialect_profile(dialect).grammar.validation;
    if (validation && !skip_validation_mode && (!checked_dialect || *checked_dialect != dialect)) {
        if (const auto issue = validation->list(list, source)) {
            print_error(
                {ErrorType::SYNTAX_ERROR, "", "[" + issue->code + "] " + issue->message, {}});
            return stop_input(block_depth() == 1 ? cjsh_env::script_error_exit(2)
                                                 : cjsh_env::posix_error_exit(2));
        }
        if (checked_dialect) {
            *checked_dialect = dialect;
        }
    }
    // The line of the source offset counted, for error line numbers.
    size_t counted = begin;
    const auto line_at = [&](size_t offset) {
        if (offset > counted) {
            line += count_lines(source, counted, offset);
            counted = offset;
        }
        return line;
    };

    const auto list_tail = std::exchange(tail_context_, TailContext::None);
    int last_code = 0;
    for (size_t item_idx = 0; item_idx < list.items.size(); ++item_idx) {
        const auto& item = list.items[item_idx];
        const std::string_view item_terminator = background_terminator(item, source);
        const bool is_last_item = (item_idx + 1 == list.items.size()) && item_terminator.empty();
        // Zsh backgrounds only the last pipeline of an and-or list.
        const bool zsh_list =
            config::dialect_policy().execution.scoped_traps && item.and_or.pipelines.size() > 1;
        std::optional<syntax::AndOr> background;
        const bool background_pipeline_with_process_substitution =
            item.background && item.and_or.pipelines.size() == 1 &&
            pipeline_has_process_substitution(item.and_or.pipelines.front());
        const auto* jobs = config::active_profile().jobs;
        if (!item_terminator.empty() && !zsh_list &&
            (item.and_or.pipelines.size() > 1 || item.and_or.pipelines.front().timed ||
             (jobs && jobs->negate_in_background && item.and_or.pipelines.front().negated) ||
             background_pipeline_with_process_substitution)) {
            auto& pipeline = background.emplace().pipelines.emplace_back();
            pipeline.span = item.and_or.span;
            auto& group = pipeline.commands.emplace_back();
            group.kind = syntax::CommandKind::Group;
            group.span = pipeline.span;
            auto& body = group.lists.emplace_back();
            body.span = group.span;
            body.items.push_back(item);
            body.items.back().span = group.span;
            body.items.back().background = false;
            body.items.back().disowned = false;
        }
        const auto& and_or = background ? *background : item.and_or;
        for (size_t i = 0; i < and_or.pipelines.size(); ++i) {
            if (control_flow.pending()) {
                return control_flow.status();
            }
            if (i > 0) {
                if (and_or.operators[i - 1] == "&&" && last_code != 0) {
                    continue;
                }
                if (and_or.operators[i - 1] == "||" && last_code == 0) {
                    continue;
                }
            }
            const auto& pipeline = and_or.pipelines[i];
            // An earlier command can change the dialect.
            if (const auto* current = config::active_profile().grammar.validation;
                current && !skip_validation_mode) {
                if (const auto issue = current->pipeline(pipeline, source, source_command)) {
                    print_error({ErrorType::SYNTAX_ERROR,
                                 "",
                                 "[" + issue->code + "] " + issue->message,
                                 {}});
                    return stop_input(block_depth() == 1 ? cjsh_env::script_error_exit(2)
                                                         : cjsh_env::posix_error_exit(2));
                }
            }
            const std::string_view terminator =
                pipeline.auto_background == syntax::AutoBackground::Notify   ? "&^"
                : pipeline.auto_background == syntax::AutoBackground::Silent ? "&^!"
                : zsh_list && i + 1 < and_or.pipelines.size()                ? std::string_view{}
                                                                             : item_terminator;
            const auto pipeline_tail = is_last_item && (i + 1 == and_or.pipelines.size()) &&
                                               !pipeline.negated && !pipeline.timed &&
                                               terminator.empty() && pipeline.commands.size() == 1
                                           ? list_tail
                                           : TailContext::None;
            // A failure in a pipeline before && or || is a tested result, not an errexit.
            Shell::ErrexitScope scope(shell.get(), i + 1 < and_or.pipelines.size());
            input_stop_depth = 0;
            if (shell->get_shell_option(ShellOption::Noexec)) {
                last_code = 0;
                continue;
            }
            const size_t pipeline_line = line_at(pipeline.span.begin);
            const auto* first = pipeline.commands.empty() ? nullptr : &pipeline.commands.front();
            ActiveLineScope pipeline_line_scope(pipeline_line + 1, source, pipeline.span.begin,
                                                first);
            last_pipeline_line_ = pipeline_line + 1;
            if ((i == 0 || !config::dialect_policy().execution.scoped_traps) &&
                !announce_pipeline(pipeline, source, terminator, pipeline_line)) {
                continue;
            }
            zsh_err_handled_ = false;
            // A command with only assignments runs from its word parts.
            if (pipeline.commands.size() == 1 && terminator.empty() && !pipeline.negated &&
                pipeline.span.begin == pipeline.commands.front().span.begin &&
                pipeline.commands.front().kind == syntax::CommandKind::Simple &&
                pipeline.commands.front().words.empty() &&
                pipeline.commands.front().redirections.empty() &&
                !pipeline.commands.front().assignments.empty()) {
                if (const auto status = try_tree_assignments(pipeline.commands.front(), source)) {
                    cjsh_env::set_underscore_variable("");
                    last_code = *status;
                    control_flow.finish_command(last_code);
                    if (config::dialect_policy().variables.pipestatus_array) {
                        shell->executor->set_last_single_pipeline_status(last_code);
                        (void)set_last_status(last_code);
                    }
                    if (last_code != 0 && !control_flow.pending() &&
                        failure_stops_shell(last_code)) {
                        input_stop_depth = block_depth() + 1;
                        return cjsh_env::errexit_exit(last_code);
                    }
                    if (control_flow.pending() || cjsh_env::exit_requested() || list_abort_ ||
                        shell_script_interpreter::detail::is_terminating_signal_exit_code(
                            last_code) ||
                        parameter_expansion_failed()) {
                        return last_code;
                    }
                    continue;
                }
            }
            // A compound command alone runs here. Its own commands apply errexit.
            if (pipeline.commands.size() == 1 && terminator.empty() && !pipeline.negated &&
                pipeline.span.begin == pipeline.commands.front().span.begin &&
                body_checks_status(pipeline.commands.front().kind) &&
                pipeline.commands.front().redirections.empty()) {
                const syntax::Command& command = pipeline.commands.front();
                tail_context_ = pipeline_tail;
                compound_header_failed_ = false;
                last_code =
                    set_last_status(execute_compound(command, source, line_at(command.span.begin)));
                control_flow.finish_command(last_code);
                const bool header_failed = std::exchange(compound_header_failed_, false);
                tail_context_ = TailContext::None;
                if (header_failed && last_code != 0 && !control_flow.pending() &&
                    failure_stops_shell(last_code)) {
                    input_stop_depth = block_depth() + 1;
                    return cjsh_env::errexit_exit(last_code);
                }
                if (control_flow.pending() || cjsh_env::exit_requested() || list_abort_ ||
                    input_stop_depth == block_depth() + 1 ||
                    shell_script_interpreter::detail::is_terminating_signal_exit_code(last_code) ||
                    parameter_expansion_failed()) {
                    return last_code;
                }
                continue;
            }

            // Standalone (( ... )) and [[ ... ]] without redirections skip pipeline setup.
            if (pipeline.commands.size() == 1 && terminator.empty() && !pipeline.negated &&
                !pipeline.timed && pipeline.span.begin == pipeline.commands.front().span.begin &&
                pipeline.commands.front().redirections.empty() &&
                (pipeline.commands.front().kind == syntax::CommandKind::Arithmetic ||
                 pipeline.commands.front().kind == syntax::CommandKind::Test)) {
                const syntax::Command& command = pipeline.commands.front();
                last_code = with_tree_command(pipeline_line, [&] {
                    if (auto signal =
                            shell_script_interpreter::detail::collect_pending_signal_exit_code()) {
                        return set_last_status(*signal);
                    }
                    if (SignalHandler::startup_interrupted() && !SignalHandler::executing_trap()) {
                        return set_last_status(128 + SIGINT);
                    }
                    int status = execute_compound(command, source, pipeline_line);
                    if (shell && shell->executor) {
                        shell->executor->set_last_single_pipeline_status(status);
                    }
                    (void)set_last_status(status);
                    if (parameter_expansion_failed() || control_flow.pending() ||
                        shell_script_interpreter::detail::is_terminating_signal_exit_code(status)) {
                        return status;
                    }
                    if (auto signal =
                            shell_script_interpreter::detail::collect_pending_signal_exit_code()) {
                        return set_last_status(*signal);
                    }
                    if (failure_stops_shell(status)) {
                        return stop_input(cjsh_env::errexit_exit(status));
                    }
                    return status;
                });
                if (control_flow.pending() || cjsh_env::exit_requested() || list_abort_ ||
                    input_stop_depth == block_depth() + 1 || parameter_expansion_failed() ||
                    shell_script_interpreter::detail::is_terminating_signal_exit_code(last_code)) {
                    return last_code;
                }
                continue;
            }
            if (pipeline.commands.size() == 1 && terminator.empty() && !pipeline.negated &&
                !pipeline.timed && pipeline.span.begin == pipeline.commands.front().span.begin &&
                pipeline.commands.front().kind == syntax::CommandKind::Simple &&
                pipeline.commands.front().assignments.empty() &&
                pipeline.commands.front().redirections.empty() &&
                !pipeline.commands.front().words.empty() &&
                !shell->get_shell_option(ShellOption::Xtrace) && shell->get_aliases().empty() &&
                shell->get_builtins() != nullptr) {
                const syntax::Command& stage = pipeline.commands.front();
                const syntax::Word& head = stage.words.front();
                if (head.parts.size() == 1 &&
                    head.parts.front().kind == syntax::WordPartKind::Literal &&
                    head.parts.front().generated_text().empty()) {
                    const std::string_view cmd_name =
                        source.substr(head.span.begin, head.span.end - head.span.begin);
                    if (builtin_has_flag(cmd_name, kFlagFastStandalone) &&
                        !shell->get_builtins()->is_builtin_disabled(std::string(cmd_name)) &&
                        (functions.empty() || !has_function(std::string(cmd_name))) &&
                        std::none_of(stage.words.begin(), stage.words.end(),
                                     word_has_process_substitution)) {
                        last_code = with_tree_command(pipeline_line, [&] {
                            if (auto signal = shell_script_interpreter::detail::
                                    collect_pending_signal_exit_code()) {
                                return set_last_status(*signal);
                            }
                            if (SignalHandler::startup_interrupted() &&
                                !SignalHandler::executing_trap()) {
                                return set_last_status(128 + SIGINT);
                            }
                            int status = 0;
                            bool handled = false;
                            if (stage.words.size() == 1 &&
                                (cmd_name == ":" || cmd_name == "true" || cmd_name == "false")) {
                                shell->mark_terminal_dirty();
                                cjsh_env::set_underscore_variable(cmd_name);
                                status = cmd_name == "false" ? 1 : 0;
                                handled = true;
                            } else if (stage.words.size() == 1 &&
                                       (cmd_name == "break" || cmd_name == "continue") &&
                                       enclosing_loop_count() > 0) {
                                shell->mark_terminal_dirty();
                                control_flow.request_loop(cmd_name == "break"
                                                              ? ControlFlowKind::Break
                                                              : ControlFlowKind::Continue,
                                                          1);
                                cjsh_env::set_underscore_variable(cmd_name);
                                status = 0;
                                handled = true;
                            } else if (cmd_name == "return" && stage.words.size() <= 2 &&
                                       (in_function_call() || in_source_scope()) &&
                                       !(config::dialect_policy().execution.scoped_traps &&
                                         trap_manager_has_active_err_trap())) {
                                if (stage.words.size() == 1) {
                                    shell->mark_terminal_dirty();
                                    // A trap action returns the status from before the action.
                                    status = trap_manager_active_return_status(
                                                 function_scope_depth(), source_scope_depth())
                                                 .value_or(pipeline_status_utils::last_status());
                                    control_flow.request_return(status);
                                    cjsh_env::set_underscore_variable("return");
                                    handled = true;
                                } else {
                                    const syntax::Word& code_word = stage.words[1];
                                    if (code_word.parts.size() == 1 &&
                                        code_word.parts[0].kind == syntax::WordPartKind::Literal &&
                                        code_word.parts[0].generated_text().empty()) {
                                        const std::string_view code_text = source.substr(
                                            code_word.span.begin,
                                            code_word.span.end - code_word.span.begin);
                                        long long parsed_code = 0;
                                        if (parse_fast_signed_decimal(code_text, parsed_code) &&
                                            parsed_code >= 0 && parsed_code <= 255) {
                                            shell->mark_terminal_dirty();
                                            status = static_cast<int>(parsed_code);
                                            control_flow.request_return(status);
                                            cjsh_env::set_underscore_variable(code_text);
                                            handled = true;
                                        }
                                    }
                                }
                            } else if (cmd_name == "[" || cmd_name == "test") {
                                const bool is_bracket = cmd_name == "[";
                                const size_t expected_binary = is_bracket ? 5 : 4;
                                const size_t expected_unary = is_bracket ? 4 : 3;
                                const bool closing_ok =
                                    !is_bracket ||
                                    (stage.words.back().parts.size() == 1 &&
                                     stage.words.back().parts[0].kind ==
                                         syntax::WordPartKind::Literal &&
                                     stage.words.back().parts[0].generated_text().empty() &&
                                     source.substr(stage.words.back().span.begin,
                                                   stage.words.back().span.end -
                                                       stage.words.back().span.begin) == "]");
                                if (closing_ok && (stage.words.size() == expected_binary ||
                                                   stage.words.size() == expected_unary)) {
                                    const bool is_binary = stage.words.size() == expected_binary;
                                    const syntax::Word& op_word = stage.words[is_binary ? 2 : 1];
                                    if (op_word.parts.size() == 1 &&
                                        op_word.parts[0].kind == syntax::WordPartKind::Literal &&
                                        op_word.parts[0].generated_text().empty()) {
                                        const std::string_view op =
                                            source.substr(op_word.span.begin,
                                                          op_word.span.end - op_word.span.begin);
                                        enum class FastTestOp : std::uint8_t {
                                            None,
                                            Eq,
                                            Ne,
                                            Lt,
                                            Le,
                                            Gt,
                                            Ge,
                                            StrEq,
                                            StrNe,
                                            NonEmpty,
                                            Empty
                                        };
                                        FastTestOp fast_op = FastTestOp::None;
                                        if (is_binary) {
                                            if (op.size() == 3 && op[0] == '-') {
                                                if (op == "-eq") {
                                                    fast_op = FastTestOp::Eq;
                                                } else if (op == "-ne") {
                                                    fast_op = FastTestOp::Ne;
                                                } else if (op == "-lt") {
                                                    fast_op = FastTestOp::Lt;
                                                } else if (op == "-le") {
                                                    fast_op = FastTestOp::Le;
                                                } else if (op == "-gt") {
                                                    fast_op = FastTestOp::Gt;
                                                } else if (op == "-ge") {
                                                    fast_op = FastTestOp::Ge;
                                                }
                                            } else if (op == "=" ||
                                                       (op == "==" && !config::is_posix_mode())) {
                                                fast_op = FastTestOp::StrEq;
                                            } else if (op == "!=") {
                                                fast_op = FastTestOp::StrNe;
                                            }
                                        } else if (op == "-n") {
                                            fast_op = FastTestOp::NonEmpty;
                                        } else if (op == "-z") {
                                            fast_op = FastTestOp::Empty;
                                        }
                                        if (fast_op != FastTestOp::None) {
                                            const bool is_numeric_op = fast_op >= FastTestOp::Eq &&
                                                                       fast_op <= FastTestOp::Ge;
                                            std::string ifs_storage;
                                            const std::string_view ifs =
                                                cjsh_env::get_ifs_delimiters_view(ifs_storage);
                                            const bool default_ifs = (ifs == " \t\n");
                                            const bool noglob =
                                                shell->get_shell_option(ShellOption::Noglob);
                                            const bool nounset =
                                                shell->get_shell_option(ShellOption::Nounset);

                                            struct FastOperand {
                                                const syntax::WordPart* arith = nullptr;
                                                std::string_view text;
                                                long long num = 0;

                                                bool set_text(std::string_view value,
                                                              bool numeric) {
                                                    text = value;
                                                    return !numeric ||
                                                           parse_fast_signed_decimal(value, num);
                                                }
                                            };
                                            const auto prepare_operand =
                                                [&](const syntax::Word& w,
                                                    FastOperand& out) -> bool {
                                                if (w.parts.size() != 1) {
                                                    return false;
                                                }
                                                const syntax::WordPart& part = w.parts[0];
                                                if (&part == skipped_part_ ||
                                                    !part.generated_text().empty()) {
                                                    return false;
                                                }
                                                if (part.kind == syntax::WordPartKind::Literal) {
                                                    const std::string_view raw = source.substr(
                                                        part.span.begin,
                                                        part.span.end - part.span.begin);
                                                    if (!is_numeric_op &&
                                                        ((!raw.empty() && raw[0] == '~') ||
                                                         syntax::may_have_extended_pattern(raw) ||
                                                         raw.find_first_of("{}*?[]") !=
                                                             std::string_view::npos)) {
                                                        return false;
                                                    }
                                                    return out.set_text(raw, is_numeric_op);
                                                }
                                                if (part.kind == syntax::WordPartKind::Arithmetic) {
                                                    if (!default_ifs || !is_numeric_op) {
                                                        return false;
                                                    }
                                                    out.arith = &part;
                                                    return true;
                                                }
                                                if (part.kind == syntax::WordPartKind::Parameter) {
                                                    // A decimal operand cannot contain a NUL
                                                    // separator.
                                                    if (!default_ifs &&
                                                        !(is_numeric_op &&
                                                          ifs == std::string_view(" \t\n\0", 4))) {
                                                        return false;
                                                    }
                                                    std::string_view name_view;
                                                    if (!extract_plain_param_name(part, source,
                                                                                  name_view)) {
                                                        return false;
                                                    }
                                                    const auto lookup =
                                                        variable_manager.find_plain_scalar_ptr(
                                                            std::string(name_view));
                                                    if (!lookup.resolved ||
                                                        lookup.value == nullptr ||
                                                        lookup.value->empty()) {
                                                        return false;
                                                    }
                                                    const std::string_view val = *lookup.value;
                                                    if (!is_numeric_op) {
                                                        for (const char ch : val) {
                                                            if (ch == ' ' || ch == '\t' ||
                                                                ch == '\n' ||
                                                                (!noglob &&
                                                                 (ch == '*' || ch == '?' ||
                                                                  ch == '['))) {
                                                                return false;
                                                            }
                                                        }
                                                    }
                                                    return out.set_text(val, is_numeric_op);
                                                }
                                                if (part.kind ==
                                                    syntax::WordPartKind::DoubleQuoted) {
                                                    const auto& inner_parts = part.parts();
                                                    if (inner_parts.empty()) {
                                                        const std::string_view inner =
                                                            source.substr(part.span.begin + 1,
                                                                          part.span.end -
                                                                              part.span.begin - 2);
                                                        if (!is_numeric_op &&
                                                            inner.find('\\') !=
                                                                std::string_view::npos) {
                                                            return false;
                                                        }
                                                        return out.set_text(inner, is_numeric_op);
                                                    }
                                                    if (inner_parts.size() == 1 &&
                                                        inner_parts[0].span.begin ==
                                                            part.span.begin + 1 &&
                                                        inner_parts[0].span.end ==
                                                            part.span.end - 1) {
                                                        std::string_view name_view;
                                                        if (!extract_plain_param_name(
                                                                inner_parts[0], source,
                                                                name_view)) {
                                                            return false;
                                                        }
                                                        const auto lookup =
                                                            variable_manager.find_plain_scalar_ptr(
                                                                std::string(name_view));
                                                        if (!lookup.resolved) {
                                                            return false;
                                                        }
                                                        if (lookup.value == nullptr) {
                                                            if (nounset) {
                                                                return false;
                                                            }
                                                            if (is_numeric_op) {
                                                                return false;
                                                            }
                                                            out.text = {};
                                                            return true;
                                                        }
                                                        return out.set_text(*lookup.value,
                                                                            is_numeric_op);
                                                    }
                                                }
                                                return false;
                                            };

                                            FastOperand lhs;
                                            FastOperand rhs;
                                            bool ready = prepare_operand(
                                                stage.words[is_binary ? 1 : 2], lhs);
                                            if (ready && is_binary) {
                                                // The left operand can change the right one.
                                                const auto& right = stage.words[3];
                                                ready = (!lhs.arith ||
                                                         (right.parts.size() == 1 &&
                                                          right.parts.front().kind ==
                                                              syntax::WordPartKind::Literal)) &&
                                                        prepare_operand(right, rhs);
                                            }
                                            if (ready) {
                                                bool eval_ok = true;
                                                if (lhs.arith != nullptr) {
                                                    eval_ok = evaluate_arithmetic_part(
                                                                  *lhs.arith, source, lhs.num) &&
                                                              !parameter_expansion_failed();
                                                }
                                                if (eval_ok && is_binary && rhs.arith != nullptr) {
                                                    eval_ok = evaluate_arithmetic_part(
                                                                  *rhs.arith, source, rhs.num) &&
                                                              !parameter_expansion_failed();
                                                }
                                                if (!eval_ok) {
                                                    status = 1;
                                                } else {
                                                    bool result = false;
                                                    switch (fast_op) {
                                                        case FastTestOp::Eq:
                                                            result = lhs.num == rhs.num;
                                                            break;
                                                        case FastTestOp::Ne:
                                                            result = lhs.num != rhs.num;
                                                            break;
                                                        case FastTestOp::Lt:
                                                            result = lhs.num < rhs.num;
                                                            break;
                                                        case FastTestOp::Le:
                                                            result = lhs.num <= rhs.num;
                                                            break;
                                                        case FastTestOp::Gt:
                                                            result = lhs.num > rhs.num;
                                                            break;
                                                        case FastTestOp::Ge:
                                                            result = lhs.num >= rhs.num;
                                                            break;
                                                        case FastTestOp::StrEq:
                                                            result = lhs.text == rhs.text;
                                                            break;
                                                        case FastTestOp::StrNe:
                                                            result = lhs.text != rhs.text;
                                                            break;
                                                        case FastTestOp::NonEmpty:
                                                            result = !lhs.text.empty();
                                                            break;
                                                        case FastTestOp::Empty:
                                                            result = lhs.text.empty();
                                                            break;
                                                        case FastTestOp::None:
                                                            break;
                                                    }
                                                    shell->mark_terminal_dirty();
                                                    status = result ? 0 : 1;
                                                    if (is_bracket) {
                                                        cjsh_env::set_underscore_variable("]");
                                                    } else {
                                                        const FastOperand& last =
                                                            is_binary ? rhs : lhs;
                                                        if (last.arith != nullptr) {
                                                            char num_buf[32];
                                                            const auto [ptr, ec] = std::to_chars(
                                                                num_buf, num_buf + sizeof(num_buf),
                                                                last.num);
                                                            if (ec == std::errc{}) {
                                                                cjsh_env::set_underscore_variable(
                                                                    std::string_view(
                                                                        num_buf,
                                                                        static_cast<size_t>(
                                                                            ptr - num_buf)));
                                                            }
                                                        } else {
                                                            cjsh_env::set_underscore_variable(
                                                                last.text);
                                                        }
                                                    }
                                                }
                                                handled = true;
                                            }
                                        }
                                    }
                                }
                            }
                            if (!handled) {
                                std::vector<std::string> args;
                                args.reserve(stage.words.size());
                                try {
                                    args.emplace_back(cmd_name);
                                    for (size_t w = 1; w < stage.words.size(); ++w) {
                                        expand_command_word(stage.words[w], source, args);
                                    }
                                    shell->mark_terminal_dirty();
                                    const auto builtin_status =
                                        shell->get_builtins()->try_builtin_or_runtime_command(args);
                                    status = builtin_status.value_or(1);
                                    cjsh_env::set_underscore_variable(args.back());
                                } catch (const std::runtime_error& error) {
                                    status = handle_runtime_exception(error);
                                }
                            }
                            if (shell && shell->executor) {
                                shell->executor->set_last_single_pipeline_status(status);
                            }
                            (void)set_last_status(status);
                            if (parameter_expansion_failed() || control_flow.pending() ||
                                shell_script_interpreter::detail::is_terminating_signal_exit_code(
                                    status)) {
                                return status;
                            }
                            if (auto signal = shell_script_interpreter::detail::
                                    collect_pending_signal_exit_code()) {
                                return set_last_status(*signal);
                            }
                            if (failure_stops_shell(status)) {
                                return stop_input(cjsh_env::errexit_exit(status));
                            }
                            return status;
                        });
                        if (control_flow.pending() || cjsh_env::exit_requested() || list_abort_ ||
                            input_stop_depth == block_depth() + 1 || parameter_expansion_failed() ||
                            shell_script_interpreter::detail::is_terminating_signal_exit_code(
                                last_code)) {
                            return last_code;
                        }
                        continue;
                    }
                }
            }
            if (pipeline.commands.empty()) {
                if (pipeline.timed) {
                    const PipelineTimer timer(pipeline.time_posix);
                }
                last_code = set_last_status(pipeline.negated ? 1 : 0);
                continue;
            }
            if (auto status = try_alias_pipeline(pipeline, source, terminator, pipeline_line)) {
                last_code = *status;
                if (control_flow.pending() || cjsh_env::exit_requested() || list_abort_ ||
                    input_stop_depth == block_depth() + 1 || parameter_expansion_failed() ||
                    shell_script_interpreter::detail::is_terminating_signal_exit_code(last_code)) {
                    return last_code;
                }
                continue;
            }
            last_code = with_tree_command(pipeline_line, [&] {
                if (auto signal =
                        shell_script_interpreter::detail::collect_pending_signal_exit_code()) {
                    return set_last_status(*signal);
                }
                if (SignalHandler::startup_interrupted() && !SignalHandler::executing_trap()) {
                    return set_last_status(128 + SIGINT);
                }
                Shell::ErrexitScope negation(shell.get(), pipeline.negated);
                int status;
                try {
                    tree_status_exempt = false;
                    tail_context_ = pipeline_tail;
                    status = execute_expanded_pipeline(pipeline, source, terminator, pipeline_line);
                    tail_context_ = TailContext::None;
                } catch (const std::runtime_error& error) {
                    tail_context_ = TailContext::None;
                    status = handle_runtime_exception(error);
                }
                (void)set_last_status(status);
                if (parameter_expansion_failed() || control_flow.pending() ||
                    shell_script_interpreter::detail::is_terminating_signal_exit_code(status)) {
                    return status;
                }
                if (auto signal =
                        shell_script_interpreter::detail::collect_pending_signal_exit_code()) {
                    return set_last_status(*signal);
                }
                if (std::exchange(tree_status_exempt, false)) {
                    return status;
                }
                if (failure_stops_shell(status)) {
                    return stop_input(cjsh_env::errexit_exit(status));
                }
                return status;
            });
            if (control_flow.pending() || cjsh_env::exit_requested() || list_abort_ ||
                input_stop_depth == block_depth() + 1 || parameter_expansion_failed() ||
                shell_script_interpreter::detail::is_terminating_signal_exit_code(last_code)) {
                return last_code;
            }
        }
    }
    // The legacy line loop stops a script after a command that is not found, also
    // when it ran before && or ||.
    if (last_code == exit_command_not_found && shell->should_abort_on_nonzero_exit(last_code)) {
        input_stop_depth = block_depth() + 1;
        return cjsh_env::errexit_exit(last_code);
    }
    return last_code;
}

std::optional<int> ShellScriptInterpreter::try_alias_pipeline(const syntax::Pipeline& pipeline,
                                                              std::string_view source,
                                                              std::string_view terminator,
                                                              size_t line) {
    if (config::dialect_policy().expansion.aliases != config::AliasExpansion::Pipeline ||
        source.data() == expanded_alias_source || shell->get_aliases().empty() ||
        !shell->get_shell_option(ShellOption::ExpandAliases)) {
        return std::nullopt;
    }
    // A compound body expands its aliases when its own commands run.
    if (std::none_of(pipeline.commands.begin(), pipeline.commands.end(),
                     [&](const syntax::Command& stage) { return command_alias(stage, source); })) {
        return std::nullopt;
    }
    std::string text(source.substr(pipeline.span.begin, pipeline.span.end - pipeline.span.begin));
    if (!terminator.empty()) {
        text += ' ';
        text += terminator;
    }
    // A pending document can follow other pipelines on the same source line.
    bool pending_document = false;
    for (const auto& stage : pipeline.commands) {
        for (const auto& redirect : stage.redirections) {
            const auto& document = redirect.here_document;
            if (!document || document->body.begin < pipeline.span.end) {
                continue;
            }
            if (!pending_document) {
                text += '\n';
                pending_document = true;
            }
            const auto body = document->body;
            text.append(source.substr(body.begin, body.end - body.begin));
            if (body.end < source.size()) {
                text += document->delimiter;
                text += '\n';
            }
        }
    }
    const std::string expanded = parser->expand_aliases(text);
    if (expanded == text) {
        return std::nullopt;
    }
    return with_tree_command(line, [&] {
        int status;
        try {
            const auto replacement = syntax::parse_program(
                expanded, syntax::with_runtime_extensions(syntax::current_grammar_rules()));
            const auto previous = std::exchange(expanded_alias_source, expanded.data());
            status = execute_tree_list(replacement, expanded, 0, line);
            expanded_alias_source = previous;
        } catch (const syntax::SyntaxError&) {
            status = execute_source(expanded, line, true, true);
        }
        return input_stop_depth == block_depth() + 1 ? stop_input(status) : status;
    });
}

int ShellScriptInterpreter::execute_expanded_pipeline(const syntax::Pipeline& pipeline,
                                                      std::string_view source,
                                                      std::string_view terminator,
                                                      size_t pipeline_line) {
    const auto tail = std::exchange(tail_context_, TailContext::None);
    const bool reuse_child = tail == TailContext::Subshell &&
                             config::dialect_policy().execution.reuse_tail_subshell &&
                             !trap_manager_has_active_traps_for_current_pid();
    if (pipeline.commands.empty()) {
        return 0;
    }
    std::optional<PipelineTimer> timer;
    if (pipeline.timed) {
        timer.emplace(pipeline.time_posix);
    }
    const bool background = terminator == "&" || terminator == "&|";
    const size_t stage_count = pipeline.commands.size();
    const auto* search = config::active_profile().search;
    if (stage_count > 1 && search && search->prepare_pipeline_name) {
        for (const auto& stage : pipeline.commands) {
            const auto name = literal_command_name(stage, source);
            if (!name.empty()) {
                if (const int status = search->prepare_pipeline_name(name);
                    status != 0 || cjsh_env::exit_requested() || control_flow.pending()) {
                    return status;
                }
            }
        }
    }
    // The descriptors that a stage keeps open for its command. See pin_command_redirections.
    struct KeptDescriptors {
        std::vector<int> fds;
        ~KeptDescriptors() {
            for (const int fd : fds) {
                cjsh_filesystem::safe_close(fd);
            }
        }
    } kept_descriptors;
    Command single_stage;
    std::vector<Command> pipeline_stages(stage_count > 1 ? stage_count : 0);
    Command* const stages = stage_count == 1 ? &single_stage : pipeline_stages.data();
    const auto prepare_stage = [&](Command& prepared, size_t i, size_t stage_line,
                                   Command::ConnectPipes connect) -> int {
        const auto& stage = pipeline.commands[i];
        ActiveLineScope line_scope(prepared.source_line, source, stage.span.begin, stage_line + 1);
        if (tracks_command_text_ && stage_count > 1 && stage.kind == syntax::CommandKind::Simple &&
            !trap_manager_action_running()) {
            variable_manager.set_command_text(syntax::print_command(stage, source));
        }
        pending_assignment_exit_status.reset();
        try {
            prepared.simple_command = stage.kind == syntax::CommandKind::Simple;
            const bool words_first =
                config::dialect_policy().execution.pipeline_words_first && stage_count > 1;
            if (!words_first) {
                connect(prepared);
            }
            std::optional<TreeNode> deferred_node;
            bool redirections_first = false;
            using Prefix = VariableManager::ParameterScope;
            const auto* prefixes = config::active_profile().prefixes;
            std::optional<Prefix::Mode> prefix_mode;
            bool scoped_declaration = false;
            if (stage.kind == syntax::CommandKind::Subshell) {
                prepared.original_text =
                    source.substr(stage.span.begin, stage.span.end - stage.span.begin);
                // Apply redirects in the child. A final subshell can already own that process.
                prepared.subshell_job = !reuse_child && (shell->is_job_control_enabled() ||
                                                         !stage.redirections.empty());
                prepared.subshell_stage = true;
                const bool final_group =
                    config::dialect_policy().execution.tail_exec_groups &&
                    !trap_manager_has_active_exit_trap_for_current_pid() &&
                    (tail == TailContext::ZshCommand ||
                     (tail == TailContext::Subshell && shell->dialect_state.update_job_marks));
                prepared.tree_action = [this, &stage, source, stage_line, final_group,
                                        job = prepared.subshell_job || reuse_child](Command&) {
                    return execute_subshell_body(
                        [&] {
                            if (config::dialect_policy().execution.implicit_redirect_command) {
                                shell->dialect_state.update_job_marks = final_group;
                            }
                            return execute_tree_list(stage.lists.front(), source, stage.span.begin,
                                                     stage_line);
                        },
                        job, source.substr(stage.span.begin, stage.span.end - stage.span.begin));
                };
            } else if (stage.kind == syntax::CommandKind::Simple && stage.words.empty() &&
                       stage.assignments.empty() && !stage.redirections.empty() &&
                       config::dialect_policy().execution.implicit_redirect_command &&
                       !shell->get_shell_option(ShellOption::ShNullCmd)) {
                auto command = variable_manager.get_variable_if_set("NULLCMD");
                if (shell->get_shell_option(ShellOption::CshNullCmd) || !command) {
                    throw InterpreterError("redirection with no command",
                                           InterpreterError::Kind::InputAbort);
                }
                if (stage.redirections.size() == 1 && stage.redirections.front().op == "<") {
                    command =
                        variable_manager.get_variable_if_set("READNULLCMD").value_or(*command);
                }
                prepared.args.push_back(*command);
            } else if (stage.kind != syntax::CommandKind::Simple || stage.words.empty()) {
                TreeNode node{&stage, source, stage_line, stage_count, 0};
                if (stage_count > 1 || !terminator.empty() || !stage.redirections.empty()) {
                    prepared.original_text =
                        source.substr(stage.span.begin, stage.span.end - stage.span.begin);
                }
                if (words_first && stage.kind == syntax::CommandKind::Simple &&
                    stage.redirections.empty() && !stage.assignments.empty()) {
                    const int status = run_tree_node(node);
                    prepared.tree_action = [status](Command&) { return status; };
                } else {
                    deferred_node = node;
                }
            } else {
                // XCU 2.9.1 applies redirections before the assignments. Zsh also needs the
                // expanded words to distinguish a bare command modifier from a utility.
                redirections_first =
                    !stage.redirections.empty() && !stage.assignments.empty() &&
                    (config::dialect_policy().execution.redirect_before_assignment ||
                     (config::is_posix_mode() &&
                      std::any_of(stage.assignments.begin(), stage.assignments.end(),
                                  [source](const syntax::Word& word) {
                                      if (std::any_of(word.parts.begin(), word.parts.end(),
                                                      word_part_has_expansion)) {
                                          return true;
                                      }
                                      const auto text = source.substr(
                                          word.span.begin, word.span.end - word.span.begin);
                                      const auto name = text.substr(0, text.find_first_of("+="));
                                      return readonly_manager_is_declared(std::string(name));
                                  })));
                const bool scoped_prefix = prefixes && !stage.assignments.empty();
                if (scoped_prefix) {
                    const auto span = stage.words.front().span;
                    const auto utility = source.substr(span.begin, span.end - span.begin);
                    scoped_declaration =
                        declaration_utility(utility) && !resolves_to_function(std::string(utility));
                    if (scoped_declaration) {
                        // Zsh expands declaration operands in the prefix scope.
                        prepared.args.emplace_back(utility);
                    }
                }
                if (!scoped_declaration) {
                    expand_arguments(stage, source, prepared,
                                     redirections_first || scoped_prefix ? ArgumentPhase::Words
                                                                         : ArgumentPhase::All);
                }
                const bool modifier = prefixes && !prepared.args.empty() &&
                                      builtin_has_flag(prepared.args.front(),
                                                       kFlagCommandPrefix | kFlagBuiltinPrefix);
                if (scoped_prefix || modifier) {
                    size_t program = 0;
                    const auto scope = prefixes->scope(*shell, prepared.args, 0, &program);
                    if (scope == PrefixScope::MissingBuiltin) {
                        // A missing builtin skips assignments and redirections.
                        prepared.traced = true;
                        pending_assignment_exit_status.reset();
                        return 0;
                    }
                    if (scope == PrefixScope::Empty || scope == PrefixScope::Assignment) {
                        if (redirections_first ||
                            (scoped_prefix && scope == PrefixScope::Assignment)) {
                            prepared.args.clear();
                            deferred_node = TreeNode{&stage, source, stage_line, stage_count, 0};
                        } else {
                            prepared.traced = true;
                        }
                    } else if (!scoped_prefix) {
                        if (program != 0 && traces()) {
                            if (!prepared.command_trace) {
                                prepared.command_trace = std::make_shared<Command::ZshTrace>();
                            }
                            prepared.command_trace->program = program;
                        }
                    } else if (scope == PrefixScope::Command) {
                        prefix_mode = Prefix::Mode::External;
                    } else if (prepared.args.empty() ||
                               builtin_retains_assignments(prepared.args)) {
                        prefix_mode = Prefix::Mode::Persistent;
                    } else {
                        prefix_mode = Prefix::Mode::Temporary;
                    }
                    redirections_first = false;
                }
            }
            if (words_first) {
                connect(prepared);
            }
            struct SavedNamedFdBinding {
                std::string name;
                bool had_value = false;
                std::string old_value;
            };
            auto saved_named_fds = std::make_shared<std::vector<SavedNamedFdBinding>>();
            std::vector<int> allocated_named_fds;
            auto restore_named_fds = [this, saved_named_fds] {
                for (auto it = saved_named_fds->rbegin(); it != saved_named_fds->rend(); ++it) {
                    if (it->had_value) {
                        (void)variable_manager.assign_variable(it->name, it->old_value, false);
                    } else {
                        (void)variable_manager.unset_variable(it->name);
                    }
                }
            };
            auto allocate_named_fd = [&]() -> int {
                for (int candidate = 10; candidate < 1024; ++candidate) {
                    const bool used_here =
                        std::find(allocated_named_fds.begin(), allocated_named_fds.end(),
                                  candidate) != allocated_named_fds.end() ||
                        prepared.redirects_fd(candidate);
                    if (!used_here && fcntl(candidate, F_GETFD) == -1 && errno == EBADF) {
                        allocated_named_fds.push_back(candidate);
                        return candidate;
                    }
                }
                throw InterpreterError("unable to allocate file descriptor");
            };
            bool pin_documents = false;
            for (const auto& redirect : stage.redirections) {
                auto type = tree_redirection_type(redirect);
                std::string value;
                const size_t redirection_index = prepared.redirection_order.size();
                std::vector<std::string> targets;
                if (redirect.here_document) {
                    value = here_document_body(source, *redirect.here_document);
                } else if (process_substitution(redirect.target)) {
                    value = source.substr(redirect.target.span.begin,
                                          redirect.target.span.end - redirect.target.span.begin);
                    auto substitution =
                        prepare_process_substitution(redirect.target.parts.front(), source);
                    substitution.destination = ProcessSubstitutionDestination::Redirection;
                    substitution.index = redirection_index;
                    prepared.process_substitutions.push_back(std::move(substitution));
                } else if (config::active_profile().redirections &&
                           shell->get_shell_option(ShellOption::Multios) &&
                           type != CommandRedirectionType::HereString &&
                           type != CommandRedirectionType::Duplicate) {
                    expand_word_fields(redirect.target, source, targets, nullptr, Pathnames::All);
                    // With no fields, Zsh attempts to open the empty name.
                    if (!targets.empty()) {
                        value = std::move(targets.front());
                    }
                } else {
                    value = expand_redirection_target(redirect.target, source, redirect.op);
                }
                if (redirect.here_document && !redirect.here_document->quoted) {
                    if (config::dialect_policy().execution.incremental_redirections) {
                        // The subshell applies its own redirections after the fork.
                        pin_documents = !prepared.subshell_job;
                        prepared.add_redirection(type, {}, redirect.fd);
                        prepared.redirection_order.back().expand_document =
                            [this, source, body = std::move(value)]() mutable {
                                expand_here_document(body, source);
                                return std::move(body);
                            };
                        continue;
                    }
                    expand_here_document(value, source);
                    if (parameter_expansion_failed()) {
                        restore_named_fds();
                        return 1;
                    }
                }
                int fd = redirect.fd;
                int target = -1;
                if (!redirect.fd_variable.empty()) {
                    if (type == CommandRedirectionType::Duplicate && value == "-") {
                        const auto existing =
                            variable_manager.get_variable_if_set(redirect.fd_variable);
                        int close_fd = -1;
                        if (!existing || existing->empty() ||
                            !numeric_utils::parse_int_strict(*existing, close_fd) || close_fd < 0) {
                            throw InterpreterError("invalid file descriptor: " +
                                                   redirect.fd_variable);
                        }
                        prepared.add_redirection(CommandRedirectionType::Close, "", close_fd, -1);
                        continue;
                    }
                    const auto name =
                        redirect.fd_variable.substr(0, redirect.fd_variable.find('['));
                    if (!variable_manager.writable(name, "redirection")) {
                        throw InterpreterError(
                            redirect.fd_variable + ": cannot assign file descriptor",
                            InterpreterError::Kind::Command);
                    }
                    const int allocated_fd = allocate_named_fd();
                    const auto prior = variable_manager.get_variable_if_set(redirect.fd_variable);
                    saved_named_fds->push_back(
                        {redirect.fd_variable, prior.has_value(), prior.value_or("")});
                    if (!variable_manager.assign_variable(redirect.fd_variable,
                                                          std::to_string(allocated_fd), false)) {
                        throw InterpreterError(
                            redirect.fd_variable + ": cannot assign file descriptor",
                            InterpreterError::Kind::Command);
                    }
                    fd = allocated_fd;
                    if (type == CommandRedirectionType::Input) {
                        type = CommandRedirectionType::FdInput;
                    } else if (type == CommandRedirectionType::Output ||
                               type == CommandRedirectionType::StderrOutput) {
                        type = CommandRedirectionType::FdOutput;
                    }
                }
                if (type == CommandRedirectionType::Duplicate) {
                    if (fd < 0) {
                        fd = redirect.op == ">&" ? STDOUT_FILENO : STDIN_FILENO;
                    }
                    if (config::active_profile().grammar.single_digit_descriptors &&
                        value.size() != 1) {
                        throw InterpreterError("invalid file descriptor: " + value);
                    }
                    const bool move = value.size() > 1 && value.back() == '-';
                    const auto number =
                        std::string_view(value).substr(0, value.size() - (move ? 1 : 0));
                    const bool digits = !number.empty() && number.find_first_not_of("0123456789") ==
                                                               std::string_view::npos;

                    if (value == "-") {
                        type = CommandRedirectionType::Close;
                    } else if (digits && numeric_utils::parse_int_strict(number, target)) {
                        if (move) {
                            if (target != fd) {
                                prepared.add_redirection(type, "", fd, target);
                            }
                            prepared.add_redirection(CommandRedirectionType::Close, "", target);
                            continue;
                        }
                    } else if (!digits && redirect.op == ">&" && fd == STDOUT_FILENO &&
                               redirect.fd_variable.empty() && !config::is_posix_mode()) {
                        type = CommandRedirectionType::BothOutput;
                    } else if (config::is_posix_mode()) {
                        throw InterpreterError("invalid file descriptor: " + value);
                    } else {
                        throw InterpreterError(value + ": ambiguous redirect",
                                               InterpreterError::Kind::Command);
                    }
                } else if (type == CommandRedirectionType::ReadWrite && fd < 0) {
                    fd = STDIN_FILENO;
                }
                prepared.add_redirection(type, std::move(value), fd, target);
                if (type == CommandRedirectionType::Duplicate && redirect.op == "<&") {
                    prepared.redirection_order.back().input_duplicate = true;
                }
                for (size_t index = 1; index < targets.size(); ++index) {
                    prepared.add_redirection(type, std::move(targets[index]), fd, target);
                }
                if (redirect.op.rfind("&>", 0) == 0 && type != CommandRedirectionType::BothOutput) {
                    prepared.add_redirection(CommandRedirectionType::Duplicate, "", STDERR_FILENO,
                                             fd < 0 ? STDOUT_FILENO : fd);
                }
            }
            if (!prepared.redirection_order.empty() &&
                !cjsh_filesystem::PrivateFd::preserve(prepared)) {
                throw InterpreterError("cannot preserve a private file descriptor");
            }
            prepared.named_fds = allocated_named_fds;
            if (!saved_named_fds->empty()) {
                prepared.rollback_named_fds = restore_named_fds;
            }
            if (i < pipeline.operators.size() && pipeline.operators[i] == "|&") {
                prepared.add_redirection(CommandRedirectionType::Duplicate, "", STDERR_FILENO,
                                         STDOUT_FILENO);
            }
            if (prefix_mode) {
                // Keep the command inside the redirection scope. An output substitution
                // cannot finish while the command still holds the write end of its pipe.
                prepared.original_text =
                    source.substr(stage.span.begin, stage.span.end - stage.span.begin);
                prepared.tree_action = [this, &stage, source, mode = *prefix_mode, prefixes,
                                        scoped_declaration](Command& redirected) {
                    Command command;
                    command.args = std::move(redirected.args);
                    command.login_name = redirected.login_name;
                    command.command_trace = std::move(redirected.command_trace);
                    command.source_line = redirected.source_line;
                    command.job_text = redirected.job_text;
                    // The child sees typed values in later assignments. Only scalars enter
                    // its environment. A shell builtin can keep positional assignments.
                    const bool external = mode == Prefix::Mode::External;
                    std::optional<flags::ScopedPositionalParameters> positionals;
                    if (external) {
                        positionals.emplace(flags::get_positional_parameters());
                    }
                    Prefix bindings(variable_manager, mode);
                    const auto status = try_tree_assignments(stage, source, true, 0, &bindings);
                    if (!status || *status != 0) {
                        return status.value_or(1);
                    }
                    if (external ||
                        (!command.args.empty() && resolves_to_function(command.args.front()))) {
                        bindings.export_parameters();
                    }
                    if (scoped_declaration) {
                        command.args.clear();
                        expand_arguments(stage, source, command, ArgumentPhase::Words);
                    }
                    if (command.command_trace) {
                        command.command_trace->prefix = std::move(bindings.trace);
                        if (!external && !command.args.empty()) {
                            command.command_trace->prefix += prompt::render_trace_prompt();
                        }
                        (void)prefixes->scope(*shell, command.args, 0,
                                              &command.command_trace->program);
                    }
                    command.empty_command_status =
                        std::exchange(pending_assignment_exit_status, std::nullopt)
                            .value_or(redirected.empty_command_status);
                    if (command.tree_action) {
                        return command.tree_action(command);
                    }
                    return dispatch_arguments(std::move(command));
                };
            } else if (redirections_first || pin_documents) {
                bool invoked = false;
                bool readonly_name = false;
                const int status = shell->executor->pin_command_redirections(
                    prepared,
                    [&] {
                        if (!redirections_first) {
                            return 0;
                        }
                        expand_arguments(stage, source, prepared, ArgumentPhase::Assignments);
                        // Report a readonly name while the redirections of the command apply.
                        std::vector<std::pair<std::string, std::string>> assignments;
                        const size_t first_word = prepared.collect_env_assignments(assignments);
                        readonly_name = !cjsh_env::remove_readonly_assignments(
                            assignments, first_word < prepared.args.size());
                        return readonly_name
                                   ? cjsh_env::readonly_assignment_exit(prepared.args, first_word)
                                   : 0;
                    },
                    kept_descriptors.fds, invoked);
                if (!invoked || readonly_name) {
                    // A redirection or an assignment failed. The stage starts no command and
                    // gives the status, so the pipeline applies its negation to it.
                    deferred_node.reset();
                    prepared.redirection_order.clear();
                    prepared.tree_action = [status](Command&) { return status; };
                } else if (status != 0) {
                    pending_assignment_exit_status.reset();
                    return status;
                }
            }
            prepared.empty_command_status =
                std::exchange(pending_assignment_exit_status, std::nullopt).value_or(0);
            if (deferred_node) {
                deferred_node->empty_command_status = prepared.empty_command_status;
                prepared.tree_action = [this, node = *deferred_node, reuse_child](Command&) {
                    if (node.command->kind == syntax::CommandKind::Simple &&
                        !node.command->words.empty()) {
                        syntax::Command assignments;
                        assignments.span = node.command->span;
                        assignments.assignments = node.command->assignments;
                        auto bare = node;
                        bare.command = &assignments;
                        return run_tree_node(bare);
                    }
                    if (reuse_child && node.command->kind != syntax::CommandKind::Simple) {
                        tail_context_ = TailContext::Subshell;
                    }
                    return run_tree_node(node);
                };
                if (stage.kind == syntax::CommandKind::Simple && !allocated_named_fds.empty()) {
                    // Without a command word, the descriptors of {name}>file do not stay open.
                    prepared.tree_action = [action = std::move(prepared.tree_action),
                                            allocated_named_fds,
                                            restore_named_fds](Command& command) {
                        const int status = action(command);
                        restore_named_fds();
                        for (const int descriptor : allocated_named_fds) {
                            cjsh_filesystem::safe_close(descriptor);
                        }
                        return status;
                    };
                }
            } else if (search && search->prepare_command && !prepared.tree_action &&
                       !prepared.args.empty()) {
                search->prepare_command(prepared);
            }
            if (!prepared.traced && !prepared.tree_action &&
                (!prepared.command_trace || prepared.redirection_order.empty()) &&
                prepared.process_substitutions.empty() &&
                (stage_count != 1 || pipeline.negated || !terminator.empty() ||
                 !prepared.redirection_order.empty())) {
                // Direct dispatch traces its own command. Zsh waits for redirections.
                // Process substitutions need the final path before they can trace.
                shell->trace_command(prepared);
            }
        } catch (const std::runtime_error& error) {
            if (prepared.rollback_named_fds) {
                prepared.rollback_named_fds();
            }
            pending_assignment_exit_status.reset();
            return handle_runtime_exception(error);
        }
        return 0;
    };
    const bool nounset = shell && shell->get_shell_option(ShellOption::Nounset);
    auto plain_param_is_side_effect_free = [&](const syntax::WordPart& part, bool quoted,
                                               bool allow_unset) -> bool {
        std::string_view param_name;
        if (!extract_plain_param_name(part, source, param_name) || param_name == "_" ||
            is_dynamic_parameter(param_name)) {
            return false;
        }
        const std::string name_str(param_name);
        const auto lookup = variable_manager.find_plain_scalar_ptr(name_str);
        if (!lookup.resolved) {
            return false;
        }
        if (lookup.value == nullptr) {
            return allow_unset && !nounset;
        }
        return quoted || lookup.value->find_first_of("*?[\\({") == std::string::npos;
    };
    auto word_is_side_effect_free_literal = [&](const syntax::Word& word,
                                                bool allow_unset_param) -> bool {
        if (word.parts.empty()) {
            return false;
        }
        for (size_t part_idx = 0; part_idx < word.parts.size(); ++part_idx) {
            const auto& part = word.parts[part_idx];
            switch (part.kind) {
                case syntax::WordPartKind::Literal: {
                    const std::string_view text = std::string_view(source).substr(
                        part.span.begin, part.span.end - part.span.begin);
                    if (part_idx == 0 && !text.empty() && text.front() == '~') {
                        return false;
                    }
                    if (syntax::may_have_extended_pattern(text) ||
                        text.find_first_of("*?[{}") != std::string_view::npos) {
                        return false;
                    }
                    break;
                }
                case syntax::WordPartKind::Escape:
                case syntax::WordPartKind::SingleQuoted:
                    break;
                case syntax::WordPartKind::Parameter:
                    if (!plain_param_is_side_effect_free(part, false, allow_unset_param)) {
                        return false;
                    }
                    break;
                case syntax::WordPartKind::DoubleQuoted: {
                    for (const auto& sub : part.parts()) {
                        if (sub.kind == syntax::WordPartKind::Literal ||
                            sub.kind == syntax::WordPartKind::Escape) {
                            continue;
                        }
                        if (sub.kind == syntax::WordPartKind::Parameter &&
                            plain_param_is_side_effect_free(sub, true, allow_unset_param)) {
                            continue;
                        }
                        return false;
                    }
                    break;
                }
                default:
                    return false;
            }
        }
        return true;
    };
    auto redirection_can_prepare_in_parent = [&](const syntax::Redirection& redirect) -> bool {
        if (redirect.here_document || !redirect.fd_variable.empty() || redirect.op == "<<<") {
            return false;
        }
        if (redirect.op == ">&" || redirect.op == "<&") {
            if (redirect.target.parts.size() != 1 ||
                redirect.target.parts[0].kind != syntax::WordPartKind::Literal ||
                !redirect.target.parts[0].generated_text().empty()) {
                return false;
            }
            const std::string_view target = std::string_view(source).substr(
                redirect.target.span.begin, redirect.target.span.end - redirect.target.span.begin);
            if (target == "-") {
                return true;
            }
            const bool move = target.size() > 1 && target.back() == '-';
            const std::string_view digits = move ? target.substr(0, target.size() - 1) : target;
            int parsed = -1;
            return !digits.empty() &&
                   digits.find_first_not_of("0123456789") == std::string_view::npos &&
                   numeric_utils::parse_int_strict(digits, parsed) && parsed >= 0;
        }
        return word_is_side_effect_free_literal(redirect.target, false);
    };
    auto stage_can_prepare_in_parent = [&](const syntax::Command& stage) -> bool {
        if (stage.kind != syntax::CommandKind::Simple || !stage.assignments.empty() ||
            stage.words.empty() || (shell && shell->get_shell_option(ShellOption::Xtrace))) {
            return false;
        }
        for (size_t word_idx = 0; word_idx < stage.words.size(); ++word_idx) {
            if (!word_is_side_effect_free_literal(stage.words[word_idx], word_idx > 0)) {
                return false;
            }
        }
        return std::all_of(stage.redirections.begin(), stage.redirections.end(),
                           redirection_can_prepare_in_parent);
    };
    size_t stage_counted = pipeline.span.begin;
    size_t stage_line = pipeline_line;
    for (size_t i = 0; i < stage_count; ++i) {
        const auto& stage = pipeline.commands[i];
        stage_line += count_lines(source, stage_counted, stage.span.begin);
        stage_counted = stage.span.begin;
        Command& stage_cmd = stage_count == 1 ? single_stage : pipeline_stages[i];
        stage_cmd.source_line =
            i == 0 && stage.span.begin == pipeline.span.begin
                ? ActiveLineScope::current_line()
                : ActiveLineScope::command_line(stage_line + 1, source, stage.span.begin, &stage);
        if (background || shell->is_job_control_enabled()) {
            if (const auto* jobs = config::active_profile().jobs; jobs && jobs->command) {
                stage_cmd.job_text = jobs->command(stage, source);
            } else if (stage.kind == syntax::CommandKind::Simple || config::uses_job_slots()) {
                stage_cmd.job_text = config::dialect_policy().execution.print_job_syntax
                                         ? syntax::print_command(stage, source)
                                         : syntax::print_command_line(stage, source);
            }
            if (config::uses_job_slots() && i < pipeline.operators.size() &&
                pipeline.operators[i] == "|&") {
                *stage_cmd.job_text += " 2>&1";
            }
        }
        // Expansions of a background command must not change the parent shell.
        if ((stage_count > 1 || background) && !stage_can_prepare_in_parent(stage)) {
            stage_cmd.original_text =
                source.substr(stage.span.begin, stage.span.end - stage.span.begin);
            stage_cmd.prepare_in_child = [&, i, stage_line](Command& prepared,
                                                            Command::ConnectPipes connect) {
                return prepare_stage(prepared, i, stage_line, connect);
            };
        } else {
            const int status = prepare_stage(stage_cmd, i, stage_line, [](Command&) {});
            if (status != 0) {
                return status;
            }
        }
    }
    std::optional<std::string> last_argument;
    if (stage_count == 1 && terminator.empty() &&
        pipeline.commands.front().kind == syntax::CommandKind::Simple) {
        const size_t first = single_stage.assignment_word_count;
        if (single_stage.args.size() > first) {
            last_argument = single_stage.args.back();
        } else {
            last_argument.emplace();
        }
    }

    if (tail == TailContext::Subshell && stage_count == 1 && !pipeline.negated && !pipeline.timed &&
        terminator.empty() && !single_stage.tree_action &&
        single_stage.process_substitutions.empty() &&
        !trap_manager_has_active_traps_for_current_pid()) {
        single_stage.tail_exec = true;
    }
    const bool direct = stage_count == 1 && !single_stage.login_name && !pipeline.negated &&
                        terminator.empty() && !single_stage.tree_action &&
                        single_stage.redirection_order.empty() &&
                        single_stage.process_substitutions.empty();
    stages[0].negate_pipeline = pipeline.negated && !control_flow.return_deferred() &&
                                !(background && config::uses_job_slots());
    auto& last_stage = stages[stage_count - 1];
    last_stage.background = background;
    last_stage.disowned = terminator == "&|";
    last_stage.auto_background_on_stop = terminator == "&^" || terminator == "&^!";
    last_stage.auto_background_on_stop_silent = terminator == "&^!";
    if (stage_count == 1 && !direct) {
        pipeline_stages.push_back(std::move(single_stage));
    }
    const int status =
        direct ? dispatch_arguments(std::move(single_stage)) : run_pipeline(pipeline_stages);

    if (direct) {
        shell->executor->set_last_single_pipeline_status(status);
    }
    if (last_argument) {
        cjsh_env::set_underscore_variable(*last_argument);
    }
    return status;
}

int ShellScriptInterpreter::execute_source(const std::string& source, size_t first_line,
                                           bool aliases_expanded, bool skip_validation,
                                           bool sourced_file, bool input_text) {
    const auto expand_aliases = [&](const std::string& text, std::string& expanded) {
        std::string error;
        expanded = parser->expand_aliases(text, true, &error);
        if (!error.empty()) {
            print_error({ErrorType::SYNTAX_ERROR, "", error, {}});
            return false;
        }
        return true;
    };
    // Zsh reads the input of -c and eval as one unit.
    if (!aliases_expanded && config::dialect_policy().execution.parse_eval_as_unit &&
        !sourced_file && (config::execute_command || eval_execution_depth)) {
        aliases_expanded = true;
        if (parser->has_aliases() && shell->get_shell_option(ShellOption::ExpandAliases)) {
            std::string expanded;
            if (!expand_aliases(source, expanded)) {
                return 1;
            }
            if (expanded != source) {
                return execute_source(expanded, first_line, true, skip_validation, sourced_file,
                                      input_text);
            }
        }
    }
    ValidationScope validation_scope(skip_validation_mode, skip_validation);
    std::optional<BashCommandScope> command_scope;
    if (sourced_file) {
        (void)command_scope.emplace(*this);
    }
    if (const auto* params = config::active_profile().parameters;
        !tracks_command_text_ && params && params->command) {
        tracks_command_text_ = source.find(params->command) != std::string::npos;
    }
    struct InputScope {
        ShellScriptInterpreter& self;
        bool file;
        int previous_depth;
        pid_t previous_pid;
        bool previous_file;
        size_t previous_line;
        bool previous_eof;
        ~InputScope() {
            self.active_input_depth_ = previous_depth;
            if (previous_depth == 0) {
                self.interrupt_status_.reset();
            }
            self.input_pid_ = previous_pid;
            self.input_from_file_ = previous_file;
            self.input_line_ = previous_line;
            self.input_eof_ = previous_eof;
            if (file) {
                --self.sourced_file_depth;
            }
        }
    } input_scope{*this,
                  sourced_file,
                  std::exchange(active_input_depth_, block_depth() + 1),
                  input_pid_,
                  input_from_file_,
                  std::exchange(input_line_, 0),
                  std::exchange(input_eof_, false)};
    if (sourced_file) {
        ++sourced_file_depth;
    }
    if (sourced_file || eval_execution_depth) {
        input_pid_ = getpid();
        input_from_file_ = sourced_file;
    }
    const auto input_rules = [input_text, sourced_file] {
        auto rules = syntax::current_grammar_rules();
        if (input_text && !sourced_file && config::dialect_policy().execution.evaluation_stack &&
            config::commands_from_stdin && shell->get_interactive_mode()) {
            rules.comments = shell->get_shell_option(ShellOption::InteractiveComments);
        }
        return rules;
    };
    syntax::GrammarRules rules = input_rules();
    size_t base = 0;  // the offset in source of the text that the parser reads
    std::optional<syntax::Parser> tree;
    tree.emplace(std::string_view(source), syntax::with_runtime_extensions(rules));
    size_t begin = 0;
    size_t line = first_line;  // the number of source lines before begin
    int status = 0;
    // set -v writes each input line when the shell reads the line, before the commands of
    // the line run. A line that the shell read before the option came on is not written.
    size_t echoed = 0;  // the offset after the last line that the shell read
    const auto echo_input = [&](size_t end_offset) {
        const size_t to = std::min(end_offset, source.size());
        if (to <= echoed) {
            return;
        }
        const size_t from = std::exchange(echoed, to);
        const bool verbatim = config::dialect_policy().execution.verbose_input_verbatim;
        if (!input_text || !shell->get_shell_option(ShellOption::Verbose) ||
            (!sourced_file && config::execute_command && verbatim)) {
            return;
        }
        std::cerr << std::string_view(source).substr(from, to - from);
        if (!verbatim && source[to - 1] != '\n') {
            std::cerr << '\n';
        }
    };
    // The shell read the line of OFFSET to its end. A syntax error is in that line.
    const auto echo_line = [&](size_t offset) {
        const size_t newline = offset < source.size() ? source.find('\n', offset) : source.npos;
        echo_input(newline == source.npos ? source.size() : newline + 1);
    };
    // A quote that stays open makes the parser read to the end of the source.
    const auto echo_error = [&](size_t offset) {
        echo_line(std::max(offset, base + tree->offset()));
    };
    for (;;) {
        std::optional<syntax::List> command;
        size_t end = 0;
        try {
            command = tree->next_complete_command();
            end = base + tree->offset();
        } catch (const syntax::FatalSyntaxError& error) {
            echo_error(base + error.offset());
            if (!print_dialect_syntax_error(error, source, base, first_line)) {
                print_error(
                    {ErrorType::SYNTAX_ERROR,
                     "",
                     script_syntax_message(error, source, base, first_line, get_error_source()),
                     {}});
            }
            return config::syntax_error_status(sourced_file);
        } catch (const syntax::SyntaxError& error) {
            const size_t failed = base + error.offset();
            echo_error(failed);
            const size_t opener = error.opener_offset() == static_cast<size_t>(-1)
                                      ? source.size()
                                      : std::min(base + error.opener_offset(), source.size());
            std::string_view header =
                std::string_view(source).substr(opener, std::min(failed, source.size()) - opener);
            const bool starts_if =
                header.size() >= 2 && header.substr(0, 2) == "if" &&
                (header.size() == 2 || std::isspace(static_cast<unsigned char>(header[2])));
            if (starts_if) {
                header.remove_prefix(2);
            }
            const bool missing_if_condition =
                error.expected() == "'then'" && starts_if &&
                std::all_of(header.begin(), header.end(),
                            [](char ch) { return std::isspace(static_cast<unsigned char>(ch)); });
            // An alias can supply a keyword or a parenthesis. The lines up to the error
            // run again with their aliases expanded, as in the legacy executor.
            if (!aliases_expanded && parser->has_aliases() &&
                (config::is_posix_mode() || shell->get_shell_option(ShellOption::ExpandAliases))) {
                size_t stop = std::min(source.find('\n', failed), source.size());
                std::string text = source.substr(begin, stop - begin);
                std::string expanded;
                if (!expand_aliases(text, expanded)) {
                    return 1;
                }
                // An alias can leave the command open, as alias s=';;' does in a case
                // command. The next lines then continue it.
                while (expanded != text && stop < source.size() &&
                       !syntax::CompletenessCheck().complete(
                           expanded, syntax::with_runtime_extensions(rules))) {
                    stop = std::min(source.find('\n', stop + 1), source.size());
                    text = source.substr(begin, stop - begin);
                    if (!expand_aliases(text, expanded)) {
                        return 1;
                    }
                }
                bool use_expansion = expanded != text;
                // When aliases belong to the complete command, diagnose the expanded input too.
                if (use_expansion && config::dialect_policy().expansion.aliases !=
                                         config::AliasExpansion::CompleteCommand) {
                    try {
                        syntax::Parser probe(expanded, syntax::with_runtime_extensions(rules));
                        while (probe.next_complete_command()) {
                        }
                    } catch (const syntax::SyntaxError&) {
                        use_expansion = false;
                    }
                }
                if (use_expansion) {
                    echo_line(stop);
                    status = execute_source(expanded, line, true, skip_validation);
                    if (control_flow.pending() || cjsh_env::exit_requested() ||
                        input_stop_depth == block_depth() + 1 ||
                        shell_script_interpreter::detail::is_terminating_signal_exit_code(status) ||
                        parameter_expansion_failed() || stop == source.size()) {
                        return status;
                    }
                    line += count_lines(text, 0, text.size());
                    begin = stop;
                    base = begin;
                    tree.emplace(std::string_view(source).substr(base),
                                 syntax::with_runtime_extensions(rules));
                    continue;
                }
            }
            // No part of the complete command that has the error runs, as in Bash.
            const bool reported = print_dialect_syntax_error(error, source, base, first_line);
            if (!reported && config::is_posix_mode() && !get_error_source().empty() &&
                missing_if_condition && error.opener_offset() != static_cast<size_t>(-1)) {
                const auto opener_prefix = std::string_view(source).substr(0, opener);
                const size_t opener_line = first_line + 1 +
                                           static_cast<size_t>(std::count(
                                               opener_prefix.begin(), opener_prefix.end(), '\n'));
                const std::string location = " (line " + std::to_string(opener_line) + ", source " +
                                             get_error_source() + ")";
                print_error(
                    {ErrorType::SYNTAX_ERROR,
                     "",
                     "[SYN004] 'if' statement missing condition and 'then' keyword" + location,
                     {}});
            } else if (!reported) {
                print_error(
                    {ErrorType::SYNTAX_ERROR,
                     "",
                     script_syntax_message(error, source, base, first_line, get_error_source()),
                     {}});
            }
            const bool eval_or_dot = eval_execution_depth != 0 || sourced_file_depth != 0;
            const int syntax_status = config::syntax_error_status(sourced_file);
            if (eval_or_dot && config::is_posix_mode()) {
                // The error belongs to eval or dot. The command prefix removes the exit.
                const int result = posix_eval_syntax_error(2);
                return cjsh_env::exit_requested() ? stop_input(result) : result;
            }
            const bool missing_redirection_target =
                error.expected().rfind("a word after '", 0) == 0;
            if (missing_redirection_target && eval_or_dot) {
                return syntax_status;
            }
            // A trap action with a syntax error does not end a shell outside POSIX mode.
            if (block_depth() == 0 && (config::is_posix_mode() || !trap_manager_action_running())) {
                return stop_input(cjsh_env::script_error_exit(syntax_status));
            }
            if (config::is_posix_mode()) {
                return stop_input(cjsh_env::posix_error_exit(2));
            }
            return syntax_status;
        }
        if (!command) {
            echo_input(source.size());
            return status;
        }
        const std::string_view view = std::string_view(source).substr(base);
        const size_t text_line = line;
        line += count_lines(source, begin, end);
        input_stop_depth = 0;
        auto text = std::string_view(source).substr(begin, end - begin);
        // An alias that a command defines first applies to the next complete command.
        std::string expanded;
        const bool preexpand_aliases =
            config::is_posix_mode() ||
            (config::dialect_policy().expansion.aliases != config::AliasExpansion::Pipeline &&
             shell->get_shell_option(ShellOption::ExpandAliases));
        const bool expand = !aliases_expanded && preexpand_aliases && parser->has_aliases();
        if (expand) {
            if (!expand_aliases(std::string(text), expanded)) {
                return 1;
            }
            // An alias can leave the command open, as alias a= does before "| a". The
            // next complete command then continues it.
            syntax::CompletenessCheck check;
            while (expanded != text &&
                   !check.complete(expanded, syntax::with_runtime_extensions(rules))) {
                std::optional<syntax::List> next;
                try {
                    next = tree->next_complete_command();
                } catch (const syntax::SyntaxError&) {
                    break;
                }
                if (!next) {
                    break;
                }
                const size_t next_end = base + tree->offset();
                line += count_lines(source, end, next_end);
                end = next_end;
                text = std::string_view(source).substr(begin, end - begin);
                if (!expand_aliases(std::string(text), expanded)) {
                    return 1;
                }
                check.reset();
            }
        }
        echo_input(end);
        input_line_ = line + 1;
        input_eof_ = end == source.size() && !source.empty() && source.back() != '\n';
        if (expand && expanded != text) {
            status = execute_source(expanded, text_line, true);
        } else {
            const auto previous_source =
                std::exchange(expanded_alias_source, aliases_expanded ? view.data() : nullptr);

            list_abort_ = false;
            if (config::dialect_policy().execution.tail_exec_groups && config::execute_command &&
                shell->dialect_state.evaluations().empty() &&
                only_trailing_comments(std::string_view(source).substr(end))) {
                tail_context_ = TailContext::ZshCommand;
            }
            status = execute_tree_list(*command, view, begin - base, text_line, true);
            if (interrupt_status_ && (line_stopped() || cjsh_env::exit_requested())) {
                status = set_last_status(*interrupt_status_);
            }
            expanded_alias_source = previous_source;
            if (interrupt_status_ && zsh_try_error_) {
                return status;  // the enclosing always construct handles the interrupt
            }
            list_abort_ = false;
        }
        begin = end;
        if (control_flow.pending() || cjsh_env::exit_requested() ||
            input_stop_depth == block_depth() + 1 ||
            shell_script_interpreter::detail::is_terminating_signal_exit_code(status) ||
            parameter_expansion_failed()) {
            return status;
        }
        if (input_text && (sourced_file || (!config::execute_command && !eval_execution_depth)) &&
            JobManager::monitored_notices()) {
            JobManager::instance().cleanup_finished_jobs(true);
        }
        // cjshopt dialect and shopt can change the grammar for the next command.
        const syntax::GrammarRules current = input_rules();
        if (!syntax::same_grammar(current, rules)) {
            rules = current;
            base = begin;
            tree.emplace(std::string_view(source).substr(base),
                         syntax::with_runtime_extensions(rules));
        }
    }
}

// Run the ERR trap after a command that returned status. True when errexit ends the shell.
bool ShellScriptInterpreter::failure_stops_shell(int status) {
    if (status == 0) {
        return false;
    }
    // Bash skips the trap after an expansion error. After an arithmetic error it also
    // ignores errexit and continues at the next line.
    const bool line_dropped = list_abort_;
    if (!line_dropped || !config::dialect_policy().execution.assignment_failure_aborts_list) {
        // Zsh runs ERR once for a failure that propagates through function calls.
        if (!zsh_err_handled_ && !shell->errexit_suppressed()) {
            zsh_err_handled_ = trap_manager_execute_err_trap(status) &&
                               config::dialect_policy().execution.scoped_traps;
            if (trap_manager_consume_interrupt()) {
                return false;
            }
        }
        list_abort_ = line_dropped;
    } else if (arithmetic_abort_) {
        return false;
    }
    return shell->should_abort_on_nonzero_exit(status);
}

ShellScriptInterpreter::BashCommandScope::BashCommandScope(ShellScriptInterpreter& interpreter)
    : interpreter_(interpreter), saved_(interpreter.variable_manager.command_text()) {
}

ShellScriptInterpreter::BashCommandScope::~BashCommandScope() {
    interpreter_.variable_manager.set_command_text(std::move(saved_));
}

int ShellScriptInterpreter::execute_eval(const std::string& source) {
    if (cjsh_env::stack_nearly_exhausted()) {
        throw InterpreterError("eval: maximum nesting depth exceeded",
                               InterpreterError::Kind::Nesting);
    }
    ++eval_execution_depth;
    const DialectEvaluation evaluation("eval", "(eval)");
    struct EvalScope {
        size_t& depth;
        ~EvalScope() {
            --depth;
        }
    } scope{eval_execution_depth};
    const BashCommandScope command_scope(*this);
    // Bash counts the lines from the line of eval. Zsh starts at 1.
    const size_t line =
        config::dialect_policy().execution.eval_caller_line ? ActiveLineScope::current_line() : 0;
    // With set -v, Bash also writes the text that eval reads. Zsh does not.
    return execute_source(source, line > 0 ? line - 1 : 0, false, false, false,
                          config::dialect_policy().builtin.verbose_eval);
}

bool ShellScriptInterpreter::run_debug_trap() {
    if (!trap_manager_has_active_debug_trap()) {
        return true;
    }
    const int status = trap_manager_execute_debug_trap();
    return !trap_manager_consume_interrupt() &&
           (status == 0 || !shell->get_shell_option(ShellOption::Extdebug));
}

// Set BASH_COMMAND and run the DEBUG trap for each command that the pipeline itself starts. A
// loop and a case command do this in execute_compound. Return false to skip the pipeline.
bool ShellScriptInterpreter::announce_pipeline(const syntax::Pipeline& pipeline,
                                               std::string_view source, std::string_view terminator,
                                               size_t pipeline_line) {
    const bool tracks = tracks_command_text_ && !trap_manager_action_running();
    if (!tracks && !trap_manager_has_active_debug_trap()) {
        return true;
    }
    if (config::dialect_policy().execution.scoped_traps) {
        return run_debug_trap();
    }
    const bool alone = pipeline.commands.size() == 1 && terminator.empty();
    bool proceed = true;
    for (const auto& command : pipeline.commands) {
        const bool simple = command.kind == syntax::CommandKind::Simple;
        const bool condition = command.kind == syntax::CommandKind::Test ||
                               command.kind == syntax::CommandKind::Arithmetic;
        // Bash sets the text of a subshell only for the ERR trap.
        if (tracks && (simple || condition ||
                       (command.kind == syntax::CommandKind::Subshell && alone &&
                        trap_manager_has_active_err_trap()))) {
            variable_manager.set_command_text(syntax::print_command(command, source));
        }
        if (simple || (condition && alone)) {
            const size_t line =
                pipeline_line + count_lines(source, pipeline.span.begin, command.span.begin);
            ActiveLineScope scope(line + 1, source, command.span.begin);
            proceed = run_debug_trap() && proceed;
        }
    }
    return proceed;
}

int ShellScriptInterpreter::run_tree_node(const TreeNode& node) {
    ActiveLineScope line_scope(node.line + 1, node.source, node.command->span.begin, node.command);
    if (node.command->kind == syntax::CommandKind::Simple && node.command->words.empty()) {
        if (!node.command->assignments.empty()) {
            if (node.pipeline_size > 1) {
                cjsh_env::set_underscore_variable("");
            }
            if (const auto status = try_tree_assignments(*node.command, node.source, true,
                                                         node.empty_command_status)) {
                return *status;
            }
            Command prepared;
            expand_arguments(*node.command, node.source, prepared);
            prepared.empty_command_status =
                std::exchange(pending_assignment_exit_status, std::nullopt)
                    .value_or(node.empty_command_status);
            return set_last_status(dispatch_arguments(std::move(prepared)));
        }
        return set_last_status(node.empty_command_status);
    }
    compound_header_failed_ = false;
    int status = execute_compound(*node.command, node.source, node.line);
    tree_status_exempt =
        body_checks_status(node.command->kind) && !std::exchange(compound_header_failed_, false);
    // Errexit in the body stops the input of the block that runs this command.
    if (input_stop_depth == block_depth() + 1) {
        status = stop_input(status);
    }
    return status;
}
