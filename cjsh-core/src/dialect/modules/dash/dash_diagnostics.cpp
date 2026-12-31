/*
  dash_diagnostics.cpp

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

#include "dash_dialect.h"

#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <iterator>
#include <optional>
#include <ostream>
#include <string>
#include <string_view>

#include "builtin.h"
#include "builtin/dash_builtins.h"
#include "error_out.h"
#include "exec.h"
#include "flags.h"
#include "grammar_rules.h"
#include "interpreter.h"
#include "interpreter_error.h"
#include "parser_utils.h"
#include "prompt.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"
#include "syntax_parser.h"
#include "syntax_tree.h"
#include "tree_executor_internal.h"

namespace {

bool starts(std::string_view text, std::string_view prefix) {
    return text.substr(0, prefix.size()) == prefix;
}

bool ends(std::string_view text, std::string_view suffix) {
    return text.size() >= suffix.size() && text.substr(text.size() - suffix.size()) == suffix;
}

// Dash reads one more character to decide whether these operators continue.
size_t operator_end(std::string_view source, size_t end, std::string_view op) {
    if (op == "<" || op == ">" || op == "<<" || op == "|" || op == "&" || op == ";") {
        while (end < source.size() && source.substr(end, 2) == "\\\n") {
            end += 2;
        }
    }
    return end;
}

}  // namespace

// A newline that Dash reads as a parameter operator does not advance its line counter.
size_t config::dash_ignored_newlines(std::string_view text) {
    if (text.find('$') == text.npos) {
        return 0;
    }
    const auto joined = cjsh::tree_detail::joined_parameter_source(text);
    if (joined) {
        text = joined->text;
    }
    if (text.find("${") == text.npos || text.find('\n') == text.npos) {
        return 0;
    }
    size_t skipped = 0;
    const auto scan = syntax::Parser::scan(text, syntax::current_grammar_rules(), false);
    size_t nested_end = 0;
    for (const auto& region : scan.regions) {
        if (region.kind == syntax::RegionKind::Backquote) {
            nested_end = std::max(nested_end, region.span.end);
        }
        if (region.kind != syntax::RegionKind::Parameter || region.span.begin < nested_end) {
            continue;
        }
        const auto part = text.substr(region.span.begin, region.span.end - region.span.begin);
        const auto newline = part.find('\n');
        if (newline == part.npos || !starts(part, "${")) {
            continue;
        }
        auto name = part.substr(2, newline - 2);
        if (ends(name, ":")) {
            name.remove_suffix(1);
        }
        if (newline == 2 || (posix_parameter_name_end(name) == name.size() &&
                             (name.size() == 1 || !starts(name, "#")))) {
            ++skipped;
        }
    }
    return skipped;
}

namespace {

// The path cache skips directories and files that lack execute permission.
int search_error(const std::string& name, std::optional<std::string_view> search_path) {
    if (!search_path) {
        if (const char* path = std::getenv("PATH")) {
            search_path = path;
        }
    }
    if (!search_path) {
        return ENOENT;
    }
    auto rest = *search_path;
    int error = ENOENT;
    for (;;) {
        const auto colon = rest.find(':');
        const auto entry =
            config::dash_search.directory(rest.substr(0, colon), config::SearchKind::Executable);
        if (!entry) {
            if (colon == std::string_view::npos) {
                return error;
            }
            rest.remove_prefix(colon + 1);
            continue;
        }
        const auto file = entry->empty() ? name : std::string(*entry) + "/" + name;
        struct stat info{};
        if (stat(file.c_str(), &info) == 0) {
            if (!S_ISDIR(info.st_mode) && access(file.c_str(), X_OK) == 0) {
                // The program exists but the kernel could not open its interpreter.
                return ENOENT;
            }
            error = EACCES;
        } else if (errno != ENOENT && errno != ENOTDIR) {
            error = errno;
        }
        if (colon == std::string_view::npos) {
            return error;
        }
        rest.remove_prefix(colon + 1);
    }
}

std::string describe_error(const ErrorInfo& error) {
    std::string_view message = error.message;
    const auto& command = error.command_used;
    if (command == "kill" && (starts(message, "signal job: ") || starts(message, "kill: "))) {
        return std::string(message.substr(message.find(": ") + 2));
    }
    if (command == "wait" && ends(message, ": expected a process ID or job specification")) {
        return "Illegal number: " + std::string(message.substr(0, message.rfind(':')));
    }
    if (command == "wait" || command == "fg" || command == "bg" || command == "jobs" ||
        command == "kill") {
        if (message == "no current job" || ends(message, ": current job not set")) {
            return "No current job";
        }
        if (ends(message, ": no previous job")) {
            return "No previous job";
        }
        if (ends(message, ": no such job")) {
            return "No such job: " + std::string(message.substr(0, message.rfind(':')));
        }
        if (ends(message, ": multiple jobs match command")) {
            return std::string(message.substr(0, message.rfind(':'))) + ": ambiguous";
        }
    }
    if (command == "startup") {
        if (starts(message, "invalid shell option: ")) {
            message.remove_prefix(std::string_view("invalid shell option: ").size());
            return "Illegal option -o " + std::string(message);
        }
        if (message == "-o requires an option") {
            return "Illegal option -o ";
        }
        if (message == "option requires an argument: -c") {
            return "-c requires an argument";
        }
    }
    if (starts(message, "invalid file descriptor: ")) {
        return "Syntax error: Bad fd number";
    }
    if (starts(message, "write error: ")) {
        return command + ": I/O error";
    }
    if (error.type == ErrorType::COMMAND_NOT_FOUND) {
        return "not found";
    }
    if (error.type == ErrorType::FILE_NOT_FOUND && starts(message, "cannot read file: ")) {
        const auto filename = message.substr(std::string_view("cannot read file: ").size());
        if (command == "." && filename.find('/') == std::string_view::npos) {
            return std::string(filename) + ": not found";
        }
        return config::dash_redirection_message(filename, false, ENOENT);
    }
    if (command == "set" && starts(message, "option '") && ends(message, "' not supported")) {
        message.remove_prefix(std::string_view("option '").size());
        message.remove_suffix(std::string_view("' not supported").size());
        const auto option = message;
        if (starts(option, "-") || starts(option, "+")) {
            return "Illegal option -" + std::string(option.substr(1));
        }
        return "Illegal option -o " + std::string(option);
    }
    if (starts(message, "invalid option: -")) {
        return "Illegal option " +
               std::string(message.substr(std::string_view("invalid option: ").size(), 2));
    }
    if (command == "read" && message == "option requires an argument: -p") {
        return "No arg for -p option";
    }
    if (starts(message, "invalid identifier: ") || starts(message, "invalid name: ")) {
        return std::string(message.substr(message.find(": ") + 2)) + ": bad variable name";
    }
    if (ends(message, ": invalid identifier")) {
        return std::string(message.substr(0, message.rfind(':'))) + ": bad variable name";
    }
    if (command == "test" || command == "[") {
        if (ends(message, ": integer expression expected")) {
            return "Illegal number: " + std::string(message.substr(0, message.rfind(':')));
        }
        if (message == "missing ')'") {
            return "closing paren expected";
        }
        if (message == "missing closing ']'") {
            return "missing ]";
        }
    }
    if (command == "trap" && ends(message, ": invalid signal specification")) {
        return std::string(message.substr(0, message.find(':'))) + ": bad trap";
    }
    if (error.type == ErrorType::RUNTIME_ERROR && starts(message, "parameter expansion error: ")) {
        message.remove_prefix(std::string_view("parameter expansion error: ").size());
        if (ends(message, " is disabled in POSIX mode") || ends(message, "bad substitution")) {
            return "Bad substitution";
        }
        message = message.substr(0, message.rfind(" in ${"));
        if (ends(message, ": parameter null or not set")) {
            return std::string(message.substr(0, message.find(':'))) +
                   ": parameter not set or null";
        }
    }
    if (ends(message, ": readonly variable")) {
        return std::string(message.substr(0, message.find(':'))) + ": is read only";
    }
    if (ends(message, ": bad file descriptor")) {
        return std::string(message.substr(0, message.find(':'))) + ": Bad file descriptor";
    }
    return std::string(message);
}

std::string expected_token(std::string_view expected) {
    if (expected == "a word after 'case'") {
        return " (expecting word)";
    }
    if (expected == "';;' or 'esac'") {
        expected = "';;'";
    }
    if (expected.size() < 2 || expected.front() != '\'' || expected.back() != '\'') {
        return {};
    }
    return " (expecting \"" + std::string(expected.substr(1, expected.size() - 2)) + "\")";
}

}  // namespace

size_t config::dash_command_offset(const syntax::Command& command, std::string_view source) {
    // Dash records the line after it reads the first token, including an assignment.
    if (command.kind == syntax::CommandKind::Simple) {
        const auto& words = command.assignments.empty() ? command.words : command.assignments;
        if (!words.empty() && words.front().span.begin == command.span.begin) {
            return words.front().span.end;
        }
        if (!command.redirections.empty()) {
            const auto& redirect = command.redirections.front();
            return operator_end(source, redirect.operator_end, redirect.op);
        }
    }
    return command.span.begin;
}

int config::dash_command_failure(const std::string& name, int number, bool replace,
                                 std::optional<std::string_view> search_path) {
    const bool search = name.find('/') == std::string::npos;
    if (number == ENOENT && search) {
        number = search_error(name, search_path);
    }
    const char* cause = number == ENOENT || number == ENOTDIR ? "not found" : std::strerror(number);
    print_error({ErrorType::RUNTIME_ERROR, replace ? "exec" : "", name + ": " + cause, {}});
    if (!replace && search && number == EACCES) {
        return 127;
    }
    return exec_utils::exec_failure_exit_code(number);
}

bool config::append_dash_message(std::ostream& out, const ErrorInfo& error, std::string_view,
                                 size_t line) {
    const auto& command = error.command_used;
    const std::string message = describe_error(error);
    if (command == "startup" && !flags::startup_args().empty()) {
        out << prompt::caret_notation(flags::startup_args().front(), false)
            << ": 0: " << prompt::caret_notation(message, true);
        if (starts(message, "invalid dialect: ") && !config::error_suggestions_enabled &&
            !error.suggestions.empty()) {
            out << '\n' << error.suggestions.front();
        }
        return true;
    }
    if (starts(error.message, "invalid file descriptor: ") && shell && shell->get_interpreter()) {
        const auto& frames = shell->dialect_state.evaluations();
        const bool nested = !frames.empty() && frames.back().context == "cmdsubst" &&
                            (config::execute_command || frames.size() > 1);
        line = nested ? 1 : shell->get_interpreter()->input_line();
    }
    if ((command == "monitor" || command == "ENV") && line == 0) {
        const auto name = cjsh_env::get_shell_variable_value("0");
        out << prompt::caret_notation(name, false) << ": 0: " << message;
        return true;
    }
    const bool label = !command.empty() && command != "assignment" && command != "startup";
    if (!(command == "trap" && ends(message, ": bad trap"))) {
        const auto name = cjsh_env::get_shell_variable_value("0");
        out << prompt::caret_notation(name.empty() ? shell_dialect_name() : name, false) << ": "
            << std::max(line, size_t{1}) << ": ";
        if ((!label || error.type == ErrorType::COMMAND_NOT_FOUND) && shell) {
            const auto& frames = shell->dialect_state.evaluations();
            for (auto frame = frames.rbegin(); frame != frames.rend(); ++frame) {
                if (frame->context == "file") {
                    // Function search retains the caller's diagnostic context.
                    const auto caller = std::next(frame);
                    const auto& context =
                        caller != frames.rend() && caller->context == "lookup" ? *caller : *frame;
                    if (context.name.empty()) {
                        continue;
                    }
                    out << prompt::caret_notation(context.name, false) << ": ";
                    break;
                }
                if (frame->context == "eval") {
                    out << "eval: ";
                    break;
                }
            }
        }
    }
    if (label) {
        out << prompt::caret_notation(command, false) << ": ";
    }
    if (error.type == ErrorType::SYNTAX_ERROR && command.empty()) {
        out << "Syntax error: ";
    }
    // Retain carriage returns in arithmetic expressions on redirected stderr.
    std::string_view rest = message;
    if (starts(rest, "arithmetic expression: ") && rest.find('\r') != rest.npos &&
        isatty(STDERR_FILENO) == 0) {
        for (auto end = rest.find('\r'); end != rest.npos; end = rest.find('\r')) {
            out << prompt::caret_notation(rest.substr(0, end), true) << '\r';
            rest.remove_prefix(end + 1);
        }
    }
    out << prompt::caret_notation(rest, true);
    if (command == "kill" &&
        (starts(error.message, "signal job: ") || starts(error.message, "kill: "))) {
        out << '\n';
    }
    return true;
}

std::string config::dash_syntax_message(const syntax::SyntaxError& error, std::string_view source,
                                        size_t offset, size_t& line) {
    const std::string_view message = error.what();
    const auto& expected = error.expected();
    const auto tail = source.substr(offset);
    const bool at_end =
        starts(message, "unterminated ") || message == "'case' statement missing 'esac'";
    // Dash reports the line where it finished reading the unexpected token.
    const auto end = operator_end(source, offset + error.token_size(), error.token().symbol);
    const auto rest = at_end ? tail : tail.substr(0, end - offset);
    line += static_cast<size_t>(std::count(rest.begin(), rest.end(), '\n'));
    const auto consumed = source.substr(0, offset + rest.size());
    line = dash_dialect.diagnostics.lines(consumed, line);
    if (starts(message, "unterminated ")) {
        if (starts(message, "unterminated single quote") ||
            starts(message, "unterminated double quote")) {
            return "Unterminated quoted string";
        }
        if (message == "unterminated backquote") {
            return "EOF in backquote substitution";
        }
        if (starts(message, "unterminated parameter expansion")) {
            return "Missing '}'";
        }
        if (starts(message, "unterminated arithmetic expansion")) {
            return "Missing '))'";
        }
    }
    if (expected == "a loop variable") {
        return "Bad for loop variable";
    }
    if (starts(message, "invalid loop variable") || starts(message, "the for (( )) loop")) {
        return "Bad for loop variable";
    }
    if (ends(message, "statement missing 'do' keyword")) {
        return std::string(tail.empty() ? "end of file" : "word") +
               " unexpected (expecting \"do\")";
    }
    if (ends(message, "statement missing closing 'done'") ||
        ends(message, "statement missing 'done'")) {
        return "end of file unexpected (expecting \"done\")";
    }
    if (message == "'case' statement missing 'esac'") {
        return "end of file unexpected (expecting \")\")";
    }
    if (starts(message, "invalid function name")) {
        return "Bad function name";
    }
    if (starts(message, "array assignment") || starts(message, "process substitution")) {
        return "\"(\" unexpected";
    }
    if (starts(message, "unexpected newline")) {
        return "newline unexpected" + expected_token(expected);
    }
    if (starts(message, "unexpected end of file")) {
        return "end of file unexpected" + expected_token(expected);
    }
    if (error.token().redirection) {
        return "redirection unexpected" + expected_token(expected);
    }
    if (starts(message, "if missing condition")) {
        return "\"then\" unexpected";
    }
    if (starts(message, "unexpected token '") ||
        message.find(" without matching '") != std::string_view::npos) {
        const auto& symbol = error.token().symbol;
        if (symbol.empty()) {
            return "word unexpected" + expected_token(expected);
        }
        return "\"" + symbol + "\" unexpected" + expected_token(expected);
    }
    return std::string(message);
}

std::string config::dash_arithmetic_message(std::string_view error, std::string_view expression) {
    if (starts(error, "Invalid integer: ")) {
        return "Illegal number: " +
               std::string(error.substr(std::string_view("Invalid integer: ").size()));
    }
    if (ends(error, "readonly variable")) {
        return std::string(error);
    }
    std::string reason;
    if (starts(error, "Division by zero")) {
        reason = "division by zero";
    } else if (starts(error, "syntax error: operand expected")) {
        reason = "expecting primary";
    } else if (starts(error, "syntax error in expression")) {
        reason = "expecting EOF";
    } else if (starts(error, "missing ")) {
        reason = "expecting ')'";
    } else if (error.find("expected for conditional") != std::string_view::npos) {
        reason = "expecting ':'";
    } else {
        reason = error;
    }
    return "arithmetic expression: " + reason + ": \"" + std::string(expression) + "\"";
}

std::string config::dash_redirection_message(std::string_view path, bool create, int number) {
    const auto* reason = (number == ENOENT || number == ENOTDIR)
                             ? (create ? "Directory nonexistent" : "No such file")
                             : std::strerror(number);
    return std::string(create ? "cannot create " : "cannot open ") + std::string(path) + ": " +
           reason;
}

int config::validate_dash_environment() {
    if (const char* value = std::getenv("OPTIND")) {
        try {
            (void)parse_dash_optind(value);
        } catch (const InterpreterError& error) {
            std::cerr << "sh: 0: " << prompt::caret_notation(error.what(), true) << '\n';
            return 2;
        }
    }
    return 0;
}

int config::dash_script_open(std::string_view path, int number, int descriptor, bool sourced) {
    if (number == EISDIR) {
        return 0;
    }
    const auto message = descriptor < 0 ? dash_redirection_message(path, false, number)
                                        : std::to_string(descriptor) + ": " + std::strerror(number);
    print_error({ErrorType::FILE_NOT_FOUND, sourced ? "." : "startup", message, {}});
    return sourced ? posix_special_builtin_error(2) : 2;
}
