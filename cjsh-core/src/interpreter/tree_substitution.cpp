/*
  tree_substitution.cpp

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
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "arithmetic_evaluator.h"
#include "builtin.h"
#include "cjsh_filesystem.h"
#include "control_flow.h"
#include "dialect_builtins.h"
#include "dialect_syntax.h"
#include "error_out.h"
#include "exec.h"
#include "function_ref.h"
#include "interpreter.h"
#include "interpreter_error.h"
#include "numeric_utils.h"
#include "parser.h"
#include "parser_utils.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"
#include "signal_handler.h"
#include "string_utils.h"
#include "syntax_tree.h"
#include "tree_executor_internal.h"
#include "variable_manager.h"

using namespace cjsh::tree_detail;

namespace {

bool is_valid_echo_flag(std::string_view arg) {
    if (arg.size() < 2 || arg[0] != '-') {
        return false;
    }
    for (size_t i = 1; i < arg.size(); ++i) {
        if (arg[i] != 'n' && arg[i] != 'e' && arg[i] != 'E') {
            return false;
        }
    }
    return true;
}

bool printf_format_width_bounded(std::string_view format) {
    if (format.find('*') != std::string_view::npos) {
        return false;
    }
    size_t current = 0;
    for (const char ch : format) {
        if (ch >= '0' && ch <= '9') {
            current = current * 10 + static_cast<size_t>(ch - '0');
            if (current > 64) {
                return false;
            }
        } else {
            current = 0;
        }
    }
    return true;
}

const syntax::Pipeline* single_command_pipeline(const syntax::List& body) {
    if (body.items.size() != 1) {
        return nullptr;
    }
    const auto& item = body.items.front();
    if (item.background || item.and_or.pipelines.size() != 1) {
        return nullptr;
    }
    const auto& pipeline = item.and_or.pipelines.front();
    if (pipeline.negated || pipeline.timed || pipeline.commands.size() != 1 ||
        pipeline.auto_background != syntax::AutoBackground::None) {
        return nullptr;
    }
    return &pipeline;
}

bool inline_safe_literal(std::string_view text) {
    return !text.empty() && std::all_of(text.begin(), text.end(), [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) != 0 ||
               std::string_view("_./:,@%+=-").find(c) != std::string_view::npos;
    });
}

bool inline_safe_quoted_text(std::string_view text) {
    return text.find_first_of("\\$`!\"") == std::string_view::npos;
}

}  // namespace

namespace cjsh::tree_detail {

std::string arithmetic_text(std::string_view source, size_t begin, size_t end) {
    if (begin >= end) {
        return {};
    }
    const auto text = source.substr(begin, end - begin);
    if (text.find('\\') == std::string_view::npos) {
        return std::string(text);
    }
    std::string result;
    for (size_t i = begin; i < end; ++i) {
        if (source[i] == '\\' && i + 1 < end) {
            if (config::active_profile().grammar.literal_arithmetic_quotes &&
                std::string_view("$`\"\\").find(source[i + 1]) != std::string_view::npos) {
                result += source[i + 1];
            } else if (source[i + 1] != '\n') {
                result.append(source.substr(i, 2));
            }
            ++i;
        } else {
            result += source[i];
        }
    }
    return result;
}

std::string substitution_output(std::string value) {
    const auto policy = config::dialect_policy().expansion.substitution_nul;
    if (policy != config::SubstitutionNul::Retain) {
        const auto nul = std::remove(value.begin(), value.end(), '\0');
        if (nul != value.end()) {
            value.erase(nul, value.end());
            if (policy == config::SubstitutionNul::Warn) {
                print_error({ErrorType::UNKNOWN_ERROR,
                             ErrorSeverity::WARNING,
                             "warning",
                             "command substitution: ignored null byte in input",
                             {}});
            }
        }
    }
    return string_utils::trim_trailing_newlines_copy(std::move(value));
}

}  // namespace cjsh::tree_detail

// Return the source text of the body of a substitution.
std::string_view ShellScriptInterpreter::substitution_text(const syntax::WordPart& part,
                                                           std::string_view source) {
    const auto& substitution = std::get<syntax::WordPart::Substitution>(part.payload);
    if (part.kind == syntax::WordPartKind::Backquote) {
        return substitution.text;
    }
    // The body ends before the character that closes the substitution.
    const size_t begin = part.span.begin + substitution.body_offset;
    return part.span.end > begin + 1 ? source.substr(begin, part.span.end - 1 - begin)
                                     : std::string_view();
}

// A second read can change the body if an alias applies or a newline separates commands.
ShellScriptInterpreter::SubstitutionRead ShellScriptInterpreter::substitution_read(
    const syntax::List& body, std::string_view text) {
    if (config::dialect_policy().expansion.aliases !=
            config::AliasExpansion::SeparateSubstitutions ||
        !shell->get_shell_option(ShellOption::ExpandAliases)) {
        return SubstitutionRead::Tree;
    }
    if (parser->has_aliases()) {
        std::string error;
        const auto expanded = parser->expand_aliases(std::string(text), true, &error);
        if (!error.empty()) {
            throw InterpreterError(error, InterpreterError::Kind::InputAbort);
        }
        if (expanded != text) {
            return SubstitutionRead::AliasText;
        }
    }
    // One command takes the aliases of the time before it runs, on one line or on more.
    if (body.items.size() < 2) {
        return SubstitutionRead::Tree;
    }
    const size_t first = text.find_first_not_of(" \t\n");
    const size_t last = text.find_last_not_of(" \t\n");
    const bool lines = first != std::string_view::npos &&
                       text.substr(first, last - first + 1).find('\n') != std::string_view::npos;
    return lines ? SubstitutionRead::Text : SubstitutionRead::Tree;
}

// Run the body of a substitution. LINE counts the source lines before the body.
int ShellScriptInterpreter::run_substitution_body(SubstitutionRead read, const syntax::List& body,
                                                  std::string_view source, size_t begin,
                                                  size_t line, std::string_view text) {
    if (read == SubstitutionRead::Tree) {
        return execute_tree_list(body, source, begin, line, true);
    }
    // An alias value can hold a substitution that runs the same alias. Bash then starts
    // processes without end. This limit ends the chain.
    constexpr size_t kMaxAliasDepth = 128;
    const bool counted = read == SubstitutionRead::AliasText;
    if (counted && (alias_text_depth_ >= kMaxAliasDepth || cjsh_env::stack_nearly_exhausted())) {
        print_error({ErrorType::RUNTIME_ERROR, "alias", "maximum nesting depth exceeded", {}});
        return 1;
    }
    struct Restore {
        size_t& depth;
        size_t previous_depth;
        ~Restore() {
            depth = previous_depth;
        }
    } restore{alias_text_depth_, alias_text_depth_};
    alias_text_depth_ += counted ? 1 : 0;
    tail_context_ = TailContext::None;
    return execute_source(std::string(text), line, false, true);
}

int ShellScriptInterpreter::run_substitution_body(const syntax::List& body, std::string_view source,
                                                  size_t begin, size_t line,
                                                  std::string_view text) {
    return run_substitution_body(substitution_read(body, text), body, source, begin, line, text);
}

bool ShellScriptInterpreter::try_input_redirection_substitution(const syntax::List& body,
                                                                std::string_view source,
                                                                std::string& output, int& status) {
    if (config::is_posix_mode() || shell->get_shell_option(ShellOption::Noexec)) {
        return false;
    }
    const auto* pipeline = single_command_pipeline(body);
    if (!pipeline) {
        return false;
    }
    const auto& command = pipeline->commands.front();
    if (command.kind != syntax::CommandKind::Simple || !command.words.empty() ||
        !command.assignments.empty() || command.redirections.size() != 1) {
        return false;
    }
    const auto& redir = command.redirections.front();
    if (redir.op != "<" || redir.fd > 0 || redir.here_document || !redir.fd_variable.empty()) {
        return false;
    }

    if (process_substitution(redir.target)) {
        const auto& proc_part = redir.target.parts.front();
        const auto* proc_sub = std::get_if<syntax::WordPart::Substitution>(&proc_part.payload);
        if (!proc_sub || !proc_sub->body) {
            return false;
        }
        const size_t active_line = ActiveLineScope::line_at(source, proc_part.span.begin);
        auto captured = exec_utils::execute_with_stdout_capture(
            [&] {
                shell->set_shell_option(ShellOption::Verbose, false);
                tail_context_ = TailContext::Subshell;
                const int rc = run_substitution_body(*proc_sub->body, source, proc_part.span.begin,
                                                     active_line ? active_line - 1 : 0,
                                                     substitution_text(proc_part, source));
                tail_context_ = TailContext::None;
                std::cout.flush();
                std::cerr.flush();
                std::clog.flush();
                (void)std::fflush(nullptr);
                return read_exit_code_or(rc);
            },
            false);
        output = std::move(captured.output);
        status = 0;
        return true;
    }

    std::string path;
    try {
        path = expand_redirection_target(redir.target, source, redir.op);
    } catch (const std::runtime_error& error) {
        status = handle_runtime_exception(error);
        return true;
    }
    if (parameter_expansion_failed()) {
        status = 1;
        return true;
    }

    output.clear();
    const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    status = 0;
    if (fd < 0 || !cjsh_filesystem::read_to_end(fd, output)) {
        if (SignalHandler::input_must_stop()) {
            status = SignalHandler::interrupt_pending() ? 128 + SIGINT : 1;
        } else {
            print_error_errno(
                {fd < 0 ? ErrorType::FILE_NOT_FOUND : ErrorType::RUNTIME_ERROR, "", path, {}});
            status = 1;
        }
    }
    cjsh_filesystem::safe_close(fd);
    return true;
}

// Run echo or printf in the shell when a fork cannot change the result. This path accepts only
// literal words, quoted "$name", and simple unquoted $name without IFS or glob bytes, with at
// most 200 bytes of arguments. All other bodies use the forked path. Widen this path only with a
// test that compares it to the forked path.
bool ShellScriptInterpreter::try_inline_substitution(const syntax::List& body,
                                                     std::string_view source, std::string& output,
                                                     int& status) {
    if (shell->get_shell_option(ShellOption::Xtrace) ||
        shell->get_shell_option(ShellOption::Noexec)) {
        return false;
    }
    const auto* pipeline = single_command_pipeline(body);
    if (!pipeline) {
        return false;
    }
    const auto& command = pipeline->commands.front();
    if (command.kind != syntax::CommandKind::Simple || !command.assignments.empty() ||
        !command.redirections.empty() || command.words.empty() || command.words.size() > 8) {
        return false;
    }

    const auto expand_simple_param = [&](std::string_view raw, std::string& value) -> bool {
        std::string_view name = raw;
        if (name.size() > 3 && name[1] == '{' && name.back() == '}') {
            name = name.substr(2, name.size() - 3);
        } else if (name.size() > 1) {
            name.remove_prefix(1);
        }
        if (!is_valid_identifier(name) || name == "_" || is_dynamic_parameter(name)) {
            return false;
        }
        const std::string var_name(name);
        const auto lookup = variable_manager.find_plain_scalar_ptr(var_name);
        if (lookup.resolved) {
            if (lookup.value == nullptr) {
                return false;
            }
            value = *lookup.value;
            return true;
        }
        if (!variable_manager.variable_is_set(var_name)) {
            return false;
        }
        value = expand_parameter_expression(var_name);
        return true;
    };

    std::string ifs_storage;
    std::optional<std::string_view> ifs;
    std::vector<std::string> args;
    args.reserve(command.words.size());
    size_t total = 0;
    for (const auto& word : command.words) {
        std::string text;
        for (const auto& part : word.parts) {
            const std::string_view raw =
                source.substr(part.span.begin, part.span.end - part.span.begin);
            if (part.kind == syntax::WordPartKind::Literal) {
                if (!inline_safe_literal(raw)) {
                    return false;
                }
                text += raw;
            } else if (part.kind == syntax::WordPartKind::Parameter && part.parts().empty()) {
                std::string value;
                if (!expand_simple_param(raw, value) || value.empty()) {
                    return false;
                }
                if (!ifs) {
                    ifs = cjsh_env::get_ifs_delimiters_view(ifs_storage);
                }
                if (!ifs->empty() && value.find_first_of(*ifs) != std::string::npos) {
                    return false;
                }
                if (value.find_first_of("*?[\\({") != std::string::npos) {
                    return false;
                }
                text += value;
            } else if (part.kind == syntax::WordPartKind::SingleQuoted) {
                if (raw.size() < 2 || raw.front() != '\'' || raw.back() != '\'') {
                    return false;
                }
                text += raw.substr(1, raw.size() - 2);
            } else if (part.kind == syntax::WordPartKind::DoubleQuoted) {
                if (raw.size() < 2 || raw.front() != '"' || raw.back() != '"') {
                    return false;
                }
                size_t pos = part.span.begin + 1;
                const size_t end = part.span.end - 1;
                for (const auto& child : part.parts()) {
                    if (child.kind != syntax::WordPartKind::Parameter || !child.parts().empty() ||
                        child.span.begin < pos || child.span.end > end) {
                        return false;
                    }
                    const std::string_view gap = source.substr(pos, child.span.begin - pos);
                    if (!inline_safe_quoted_text(gap)) {
                        return false;
                    }
                    text += gap;
                    std::string value;
                    if (!expand_simple_param(
                            source.substr(child.span.begin, child.span.end - child.span.begin),
                            value)) {
                        return false;
                    }
                    text += value;
                    pos = child.span.end;
                }
                const std::string_view tail = source.substr(pos, end - pos);
                if (!inline_safe_quoted_text(tail)) {
                    return false;
                }
                text += tail;
            } else {
                return false;
            }
        }
        total += text.size();
        args.push_back(std::move(text));
    }
    if (total > 200) {
        return false;
    }
    const std::string& name = args.front();
    if ((name != "echo" && name != "printf") || !builtin_has_flag(name, kFlagFastStandalone) ||
        has_function(name) || shell->get_aliases().count(name) != 0 ||
        (shell->get_builtins() != nullptr && shell->get_builtins()->is_builtin_disabled(name))) {
        return false;
    }
    if (name == "echo") {
        static const std::string kPosixlyCorrect = "POSIXLY_CORRECT";
        if (!config::dialect_policy().builtin.echo_escapes &&
            !cjsh_env::shell_variable_is_set(kPosixlyCorrect) &&
            (args.size() != 2 || (args[1] != "--help" && args[1] != "-h"))) {
            bool append_newline = true;
            bool interpret_escapes = false;
            size_t arg_idx = 1;
            while (arg_idx < args.size() && is_valid_echo_flag(args[arg_idx])) {
                for (size_t i = 1; i < args[arg_idx].size(); ++i) {
                    const char flag = args[arg_idx][i];
                    if (flag == 'n') {
                        append_newline = false;
                    } else if (flag == 'e') {
                        interpret_escapes = true;
                    } else if (flag == 'E') {
                        interpret_escapes = false;
                    }
                }
                ++arg_idx;
            }
            if (!interpret_escapes) {
                output.clear();
                output.reserve(total + args.size() + 1);
                for (size_t i = arg_idx; i < args.size(); ++i) {
                    if (i > arg_idx) {
                        output.push_back(' ');
                    }
                    output += args[i];
                }
                if (append_newline) {
                    output.push_back('\n');
                }
                status = 0;
                return true;
            }
        }
    }
    if (name == "printf") {
        // -v assigns a variable, and an unbounded width in the format can grow the output.
        for (size_t i = 1; i < args.size(); ++i) {
            if (args[i] == "-v") {
                return false;
            }
        }
        if (args.size() > 1 && !printf_format_width_bounded(args[1])) {
            return false;
        }
    }
    auto captured = exec_utils::run_builtin_with_stdout_capture(args);
    if (!captured) {
        return false;
    }
    output = std::move(captured->output);
    status = captured->exit_code;
    return true;
}

bool ShellScriptInterpreter::try_spawn_substitution(const syntax::List& body,
                                                    std::string_view source, std::string& output,
                                                    int& status) {
    if (shell->get_shell_option(ShellOption::Xtrace) ||
        shell->get_shell_option(ShellOption::Noexec)) {
        return false;
    }
    // Command preparation can load a function in the child. Spawning an executable
    // directly would bypass that step or apply its effects to the parent.
    if (const auto* search = config::active_profile().search; search && search->prepare_command) {
        return false;
    }
    const auto* pipeline = single_command_pipeline(body);
    if (!pipeline) {
        return false;
    }
    const auto& command = pipeline->commands.front();
    if (command.kind != syntax::CommandKind::Simple || !command.assignments.empty() ||
        command.words.empty()) {
        return false;
    }
    const auto* validation = config::active_profile().grammar.validation;
    if (validation && !skip_validation_mode &&
        (validation->list(body, source) || validation->pipeline(*pipeline, source, true))) {
        return false;
    }

    // Without job control and without a terminal, a forked worker stays in the group of the
    // shell and relays signals to a group that holds the command and its descendants. A spawned
    // command cannot be in both groups, so only the forked path is correct there.
    if (!shell->monitor_groups_substitutions() && !SignalHandler::has_controlling_terminal()) {
        return false;
    }

    const bool nounset = shell->get_shell_option(ShellOption::Nounset);
    const auto expand_simple_param = [&](const syntax::WordPart& part, bool quoted,
                                         std::string& value) -> bool {
        std::string_view name;
        if (!extract_plain_param_name(part, source, name) || name == "_" ||
            is_dynamic_parameter(name)) {
            return false;
        }
        const std::string var_name(name);
        const auto lookup = variable_manager.find_plain_scalar_ptr(var_name);
        if (!lookup.resolved) {
            return false;
        }
        if (lookup.value == nullptr) {
            if (nounset || !quoted) {
                return false;
            }
            value.clear();
            return true;
        }
        value = *lookup.value;
        return true;
    };

    std::string ifs_storage;
    std::optional<std::string_view> ifs;
    const auto expand_pure_word = [&](const syntax::Word& word, bool split_and_glob,
                                      std::string& out) -> bool {
        if (word.parts.empty()) {
            return false;
        }
        out.clear();
        for (size_t part_idx = 0; part_idx < word.parts.size(); ++part_idx) {
            const auto& part = word.parts[part_idx];
            if (!part.generated_text().empty()) {
                return false;
            }
            const std::string_view raw =
                source.substr(part.span.begin, part.span.end - part.span.begin);
            switch (part.kind) {
                case syntax::WordPartKind::Literal:
                    if (part_idx == 0 && !raw.empty() && raw.front() == '~') {
                        return false;
                    }
                    if (split_and_glob && (syntax::may_have_extended_pattern(raw) ||
                                           raw.find_first_of("*?[{}") != std::string_view::npos)) {
                        return false;
                    }
                    out.append(raw);
                    break;
                case syntax::WordPartKind::Escape:
                    out.append(escape_value(raw));
                    break;
                case syntax::WordPartKind::SingleQuoted:
                    if (raw.size() < 2 || raw.front() != '\'' || raw.back() != '\'') {
                        return false;
                    }
                    out.append(raw.substr(1, raw.size() - 2));
                    break;
                case syntax::WordPartKind::Parameter: {
                    if (!part.parts().empty()) {
                        return false;
                    }
                    std::string value;
                    if (!expand_simple_param(part, !split_and_glob, value)) {
                        return false;
                    }
                    if (split_and_glob) {
                        if (value.empty()) {
                            return false;
                        }
                        if (!ifs) {
                            ifs = cjsh_env::get_ifs_delimiters_view(ifs_storage);
                        }
                        if (!ifs->empty() && value.find_first_of(*ifs) != std::string::npos) {
                            return false;
                        }
                        if (value.find_first_of("*?[\\({") != std::string::npos) {
                            return false;
                        }
                    }
                    out.append(value);
                    break;
                }
                case syntax::WordPartKind::DoubleQuoted: {
                    if (raw.size() < 2 || raw.front() != '"' || raw.back() != '"') {
                        return false;
                    }
                    size_t pos = part.span.begin + 1;
                    const size_t end = part.span.end - 1;
                    for (const auto& child : part.parts()) {
                        if (child.kind != syntax::WordPartKind::Parameter ||
                            !child.parts().empty() || child.span.begin < pos ||
                            child.span.end > end) {
                            return false;
                        }
                        const std::string_view gap = source.substr(pos, child.span.begin - pos);
                        if (!inline_safe_quoted_text(gap)) {
                            return false;
                        }
                        out.append(gap);
                        std::string value;
                        if (!expand_simple_param(child, true, value)) {
                            return false;
                        }
                        out.append(value);
                        pos = child.span.end;
                    }
                    const std::string_view tail = source.substr(pos, end - pos);
                    if (!inline_safe_quoted_text(tail)) {
                        return false;
                    }
                    out.append(tail);
                    break;
                }
                default:
                    return false;
            }
        }
        return true;
    };

    std::vector<std::string> args;
    args.reserve(command.words.size());
    for (const auto& word : command.words) {
        std::string expanded;
        if (!expand_pure_word(word, true, expanded)) {
            return false;
        }
        args.push_back(std::move(expanded));
    }
    if (args.empty() || args.front().empty()) {
        return false;
    }

    const std::string& name = args.front();
    if (shell->get_aliases().count(name) != 0 || has_function(name)) {
        return false;
    }
    Built_ins* builtins = shell->get_builtins();
    if (builtins != nullptr && builtins->is_builtin_or_runtime_command(name) != 0) {
        return false;
    }

    Command prepared_redirs;
    for (const auto& redirect : command.redirections) {
        if (redirect.here_document || !redirect.fd_variable.empty() || redirect.op == "<<<") {
            return false;
        }
        std::string value;
        if (!expand_pure_word(redirect.target, !config::is_posix_mode(), value)) {
            return false;
        }
        CommandRedirectionType type = CommandRedirectionType::Output;
        try {
            type = tree_redirection_type(redirect);
        } catch (...) {
            return false;
        }
        int fd = redirect.fd;
        int target = -1;
        if (type == CommandRedirectionType::Duplicate) {
            if (config::active_profile().grammar.single_digit_descriptors && value.size() != 1) {
                return false;
            }
            if (fd < 0) {
                fd = redirect.op == ">&" ? STDOUT_FILENO : STDIN_FILENO;
            }
            const bool move = value.size() > 1 && value.back() == '-';
            const auto number = std::string_view(value).substr(0, value.size() - (move ? 1 : 0));
            const bool digits =
                !number.empty() && number.find_first_not_of("0123456789") == std::string_view::npos;
            if (value == "-") {
                type = CommandRedirectionType::Close;
            } else if (digits && numeric_utils::parse_int_strict(number, target)) {
                if (move) {
                    if (target != fd) {
                        prepared_redirs.add_redirection(type, "", fd, target);
                    }
                    prepared_redirs.add_redirection(CommandRedirectionType::Close, "", target);
                    continue;
                }
            } else if (!digits && redirect.op == ">&" && fd == STDOUT_FILENO &&
                       !config::is_posix_mode()) {
                type = CommandRedirectionType::BothOutput;
            } else {
                return false;
            }
        } else if (type == CommandRedirectionType::ReadWrite && fd < 0) {
            fd = STDIN_FILENO;
        }
        prepared_redirs.add_redirection(type, std::move(value), fd, target);
        if (redirect.op.rfind("&>", 0) == 0 && type != CommandRedirectionType::BothOutput) {
            prepared_redirs.add_redirection(CommandRedirectionType::Duplicate, "", STDERR_FILENO,
                                            fd < 0 ? STDOUT_FILENO : fd);
        }
    }

    const std::string exec_path = cjsh_filesystem::resolve_executable_readonly(name);
    if (exec_path.empty()) {
        return false;
    }

    if (!prepared_redirs.redirection_order.empty() &&
        !cjsh_filesystem::PrivateFd::preserve(prepared_redirs)) {
        return false;
    }
    auto captured = exec_utils::spawn_external_with_stdout_capture(
        args, exec_path, prepared_redirs.redirection_order);
    if (!captured) {
        return false;
    }
    output = std::move(captured->output);
    status = captured->exit_code;
    return true;
}

// Expand the text of an arithmetic expression as double-quoted text. Single quotes stay
// in a subscript, because they quote an associative key. Elsewhere the native dialect
// removes them, and the other dialects report them as invalid operands.
bool ShellScriptInterpreter::expand_arithmetic_text(const std::vector<syntax::WordPart>& parts,
                                                    std::string_view source, size_t begin,
                                                    size_t end, std::string& out) {
    const bool native = config::dialect_policy().expansion.preserve_substitution_quotes;
    const auto keep_quotes = [&] {
        return !native ||
               std::count(out.begin(), out.end(), '[') > std::count(out.begin(), out.end(), ']');
    };
    for (const auto& part : parts) {
        const bool locale_quote = part.kind == syntax::WordPartKind::DoubleQuoted &&
                                  part.span.begin > begin && source[part.span.begin - 1] == '$';
        out += arithmetic_text(source, begin, part.span.begin - locale_quote);
        if (part.kind == syntax::WordPartKind::SingleQuoted) {
            const size_t mark = keep_quotes() ? 0 : 1;
            out +=
                source.substr(part.span.begin + mark, part.span.end - part.span.begin - 2 * mark);
        } else if (part.kind == syntax::WordPartKind::DollarSingleQuoted) {
            const std::string_view mark = keep_quotes() ? "'" : "";
            out += mark;
            if (!expand_value_part(part, source, false, out)) {
                return false;
            }
            out += mark;
        } else if (!expand_value_part(part, source, true, out)) {
            return false;
        }
        begin = part.span.end;
    }
    out += arithmetic_text(source, begin, end);
    return true;
}

bool ShellScriptInterpreter::evaluate_arithmetic_part(const syntax::WordPart& part,
                                                      std::string_view source, long long& out,
                                                      bool trace, std::string* decimal) {
    // The grammar permits a line continuation between either pair of parentheses.
    size_t pos = 0;
    size_t end = 0;
    if (source[part.span.end - 1] == ']') {
        pos = source.find('[', part.span.begin) + 1;
        end = part.span.end - 1;
    } else if (part.span.begin + 4 <= part.span.end && source[part.span.end - 1] == ')' &&
               source[part.span.end - 2] == ')') {
        if (source[part.span.begin] == '$' && source[part.span.begin + 1] == '(' &&
            source[part.span.begin + 2] == '(') {
            pos = part.span.begin + 3;
            end = part.span.end - 2;
        } else if (source[part.span.begin] == '(' && source[part.span.begin + 1] == '(') {
            pos = part.span.begin + 2;
            end = part.span.end - 2;
        }
    }
    if (pos == 0) {
        pos = source.find('(', source.find('(', part.span.begin) + 1) + 1;
        end = source.rfind(')', part.span.end - 2);
    }
    const size_t begin = pos;
    std::string expression_storage;
    std::string_view expression;
    const auto& children = part.parts();
    if (children.empty()) {
        const auto raw = source.substr(pos, end - pos);
        if (raw.find('\\') == std::string_view::npos) {
            expression = raw;
        } else {
            expression_storage = arithmetic_text(source, pos, end);
            expression = expression_storage;
        }
    } else {
        if (!expand_arithmetic_text(children, source, pos, end, expression_storage)) {
            return false;
        }
        expression = expression_storage;
    }
    if (trace) {
        trace_arithmetic_command(expression);
    }
    const auto describe = [&](const std::runtime_error& error) {
        if (const auto format = config::active_profile().diagnostics.arithmetic) {
            return format(error.what(), expression);
        }
        return std::string(error.what()) + " while evaluating $((" +
               arithmetic_text(source, begin, end) + "))";
    };
    try {
        std::optional<double> real;
        out = evaluate_arithmetic_expression(expression, &real);
        if (decimal && real) {
            *decimal = format_decimal(*real, false);
        }
    } catch (const ArithmeticError& error) {
        throw ArithmeticError(describe(error));
    } catch (const SubscriptError& error) {
        throw SubscriptError(describe(error));
    } catch (const InterpreterError& error) {
        if (error.kind == InterpreterError::Kind::SignalExit) {
            throw;
        }
        throw InterpreterError(describe(error), error.kind);
    } catch (const std::runtime_error& error) {
        throw InterpreterError(describe(error));
    }
    return true;
}

// Run ${ command; } or ${| command; } in this shell. As in bash, the body has the
// scope of a function: return ends it, and local and declare stay inside it.
int ShellScriptInterpreter::execute_nofork_substitution(
    const syntax::WordPart::Substitution& substitution, cjsh::FunctionRef<int()> run_list,
    std::string& value) {
    constexpr int kFirstPrivateDescriptor = 10;
    const auto run_body = [&] {
        variable_manager.push_scope();
        struct Scope {
            ShellScriptInterpreter& self;
            bool errexit;
            ~Scope() {
                self.variable_manager.pop_scope();
                shell->set_shell_option(ShellOption::Errexit, errexit);
            }
        } scope{*this, shell->get_shell_option(ShellOption::Errexit)};
        if (config::dialect_policy().execution.substitution_errexit ==
                config::SubstitutionErrexit::ClearUnlessRequested &&
            !shell->get_shell_option(ShellOption::InheritErrexit)) {
            shell->set_shell_option(ShellOption::Errexit, false);
        }
        if (substitution.reply_capture) {
            variable_manager.declare_local_unset("REPLY");
        }
        int status = run_list();
        if (const auto returned = control_flow.consume_return()) {
            status = *returned;
        }
        if (substitution.reply_capture && variable_manager.is_current_local_variable("REPLY")) {
            value = variable_manager.get_variable_value("REPLY");
        }
        return status;
    };
    if (substitution.reply_capture) {
        return run_body();
    }

    char path[] = "/tmp/cjsh_nofork_XXXXXX";
    const int file = mkstemp(path);
    if (file < 0) {
        throw InterpreterError("failed to create temporary file for command substitution");
    }
    (void)unlink(path);
    std::cout.flush();
    (void)std::fflush(stdout);
    // The commands run in this shell, so keep these descriptors away from the ones they use.
    const int capture = cjsh_filesystem::dup_cloexec(file, kFirstPrivateDescriptor);
    const int saved_stdout = file == STDOUT_FILENO ? -1
                                                   : cjsh_filesystem::dup_cloexec(
                                                         STDOUT_FILENO, kFirstPrivateDescriptor);
    cjsh_filesystem::safe_close(file);
    if (capture < 0) {
        cjsh_filesystem::safe_close(saved_stdout);
        throw InterpreterError("failed to redirect stdout for command substitution");
    }
    struct Capture {
        int file;
        int saved_stdout;
        void restore_stdout() const {
            std::cout.flush();
            (void)std::fflush(stdout);
            if (saved_stdout >= 0) {
                (void)dup2(saved_stdout, STDOUT_FILENO);
            } else {
                (void)close(STDOUT_FILENO);
            }
            cjsh_filesystem::safe_close(saved_stdout);
        }
        ~Capture() {
            if (file >= 0) {
                restore_stdout();
                cjsh_filesystem::safe_close(file);
            }
        }
    } guard{capture, saved_stdout};
    if (dup2(capture, STDOUT_FILENO) < 0) {
        throw InterpreterError("failed to redirect stdout for command substitution");
    }
    const int status = run_body();
    guard.file = -1;
    guard.restore_stdout();

    (void)lseek(capture, 0, SEEK_SET);
    char buffer[4096];
    for (;;) {
        const ssize_t count = read(capture, buffer, sizeof(buffer));
        if (count > 0) {
            value.append(buffer, static_cast<size_t>(count));
        } else if (count == 0 || errno != EINTR) {
            break;
        }
    }
    cjsh_filesystem::safe_close(capture);
    value = substitution_output(std::move(value));
    return status;
}

ProcessSubstitution ShellScriptInterpreter::prepare_process_substitution(
    const syntax::WordPart& part, std::string_view source) {
    ProcessSubstitution result;
    result.spelling = source.substr(part.span.begin, part.span.end - part.span.begin);
    const size_t line = ActiveLineScope::line_at(source, part.span.begin);
    const auto& substitution = std::get<syntax::WordPart::Substitution>(part.payload);
    result.execute = [this, body = substitution.body, source, begin = part.span.begin, line,
                      text = substitution_text(part, source)] {
        // The body is one trace level below the command that reads or writes it.
        ++substitution_depth;
        const int status = run_substitution_body(*body, source, begin, line ? line - 1 : 0, text);
        --substitution_depth;
        return status;
    };
    return result;
}
