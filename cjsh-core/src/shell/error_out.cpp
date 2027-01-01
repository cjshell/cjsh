/*
  error_out.cpp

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

#include <fcntl.h>
#include <unistd.h>
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "cjsh_filesystem.h"
#include "error_out.h"
#include "interpreter.h"
#include "prompt.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"
#include "syntax_parser.h"

namespace {

constexpr const char* kResetColor = "\x1b[0m";
constexpr const char* kErrorLogEnvVar = "CJSH_ERROR_LOG";

std::string expand_log_path(const char* raw_path) {
    if (!raw_path || raw_path[0] == '\0') {
        return {};
    }

    std::string path(raw_path);
    if (path[0] != '~') {
        return path;
    }

    if (path.size() > 1 && path[1] != '/') {
        return path;
    }

    std::string home = cjsh_env::get_shell_variable_value("HOME");
    if (home.empty()) {
        return path;
    }

    return home + path.substr(1);
}

bool append_error_header(std::ostream& out, const ErrorInfo& error,
                         const ErrorInfo* system_error = nullptr) {
    const size_t line = ActiveLineScope::current_line();
    ShellScriptInterpreter* interpreter = line > 0 && error.type != ErrorType::SYNTAX_ERROR && shell
                                              ? shell->get_interpreter()
                                              : nullptr;
    const std::string source = error.type != ErrorType::SYNTAX_ERROR && line > 0 && interpreter
                                   ? interpreter->get_error_source()
                                   : std::string{};
    if (const auto format = config::active_profile().diagnostics.header;
        format && format(out, system_error ? *system_error : error, source, line)) {
        return true;
    }
    const bool add_line = error.type != ErrorType::SYNTAX_ERROR && line > 0 &&
                          (!config::interactive_mode || !source.empty());
    const bool use_source = add_line && !source.empty();
    std::string header = use_source ? source : cjsh_env::get_shell_variable_value("0");
    if (!use_source) {
        if (header.empty()) {
            header = "cjsh";
        } else {
            header = std::filesystem::path(header).filename().string();
            if (header.empty()) {
                header = "cjsh";
            }
        }
        if (config::login_mode && (header.empty() || header.front() != '-')) {
            (void)header.insert(header.begin(), '-');
        }
    }
    out << prompt::caret_notation(header, false) << ": ";
    if (add_line) {
        out << "line " << line << ": ";
    }

    if (!error.command_used.empty()) {
        out << prompt::caret_notation(error.command_used, false);
        if (error.type != ErrorType::UNKNOWN_ERROR) {
            out << ": ";
        }
    }

    switch (error.type) {
        case ErrorType::COMMAND_NOT_FOUND:
            out << "command not found";
            break;
        case ErrorType::SYNTAX_ERROR:
            out << "syntax error";
            break;
        case ErrorType::PERMISSION_DENIED:
            out << "permission denied";
            break;
        case ErrorType::FILE_NOT_FOUND:
            out << "file not found";
            break;
        case ErrorType::INVALID_ARGUMENT:
            out << "invalid argument";
            break;
        case ErrorType::RUNTIME_ERROR:
            out << "runtime error";
            break;
        case ErrorType::FATAL_ERROR:
            out << "fatal error";
            break;
        case ErrorType::UNKNOWN_ERROR:
        default:
            break;
    }

    if (!error.message.empty()) {
        if (error.type != ErrorType::UNKNOWN_ERROR || !error.command_used.empty()) {
            out << ": ";
        }
        out << prompt::caret_notation(error.message, true);
    }
    return false;
}

const char* diagnostic_separator(const ErrorInfo& error) {
    return error.type == ErrorType::COMMAND_NOT_FOUND && config::error_suggestions_enabled &&
                   !error.suggestions.empty()
               ? ". "
               : "\n";
}

void append_fatal_error_context(std::ostream& out, const ErrorInfo& error) {
    if (ErrorType::FATAL_ERROR != error.type) {
        return;
    }

    out << "(fatal error, cjsh will exit)\n";
}

void append_error_suggestions(std::ostream& out, const ErrorInfo& error) {
    if (!config::error_suggestions_enabled || error.suggestions.empty()) {
        return;
    }

    std::vector<std::string> commands;
    bool has_command_suggestions = false;

    for (const auto& suggestion : error.suggestions) {
        if (suggestion.find("Did you mean '") != std::string::npos) {
            size_t start = suggestion.find('\'') + 1;
            size_t end = suggestion.find('\'', start);
            if (start != std::string::npos && end != std::string::npos && end > start) {
                commands.push_back(suggestion.substr(start, end - start));
                has_command_suggestions = true;
            }
        }
    }

    if (has_command_suggestions && !commands.empty()) {
        out << "Did you mean: ";
        for (size_t i = 0; i < commands.size(); ++i) {
            out << prompt::caret_notation(commands[i], false);
            if (i < commands.size() - 1) {
                out << ", ";
            }
        }
        out << "?" << '\n';

        for (const auto& suggestion : error.suggestions) {
            if (suggestion.find("Did you mean '") == std::string::npos) {
                out << prompt::caret_notation(suggestion, true) << '\n';
            }
        }
    } else {
        for (const auto& suggestion : error.suggestions) {
            out << prompt::caret_notation(suggestion, true) << '\n';
        }
    }
}

std::string build_error_log_message(const ErrorInfo& error) {
    std::ostringstream out;
    append_error_header(out, error);
    out << diagnostic_separator(error);
    append_fatal_error_context(out, error);
    append_error_suggestions(out, error);
    return out.str();
}

void append_error_log(const ErrorInfo& error) {
    // the log path comes from the environment, so never write it with elevated
    // privileges or when secure mode asks the shell to ignore such paths.
    if (config::secure_mode || getuid() != geteuid() || getgid() != getegid()) {
        return;
    }
    std::string log_env = cjsh_env::get_shell_variable_value(kErrorLogEnvVar);
    std::string log_path = expand_log_path(log_env.c_str());
    if (log_path.empty()) {
        return;
    }

    const std::filesystem::path path(log_path);
    const auto parent = path.has_parent_path() ? path.parent_path() : std::filesystem::path(".");
    const auto directory =
        cjsh_filesystem::open_storage_directory(parent, cjsh_filesystem::DirectoryMode::Create);
    const auto file = cjsh_filesystem::open_storage_file(directory.get(), path.filename(),
                                                         O_WRONLY | O_APPEND | O_CREAT, true);
    if (file.get() >= 0) {
        (void)cjsh_filesystem::write_all(file.get(), build_error_log_message(error));
    }
}

const char* severity_to_color(ErrorSeverity severity) {
    switch (severity) {
        case ErrorSeverity::INFO:
            return "\x1b[4m\x1b[58;5;51m";
        case ErrorSeverity::WARNING:
            return "\x1b[4m\x1b[58;5;214m";
        case ErrorSeverity::ERROR:
            return "\x1b[4m\x1b[58;5;160m";
        case ErrorSeverity::CRITICAL:
            return "\x1b[4m\x1b[58;5;196m";
        default:
            return "\x1b[4m\x1b[58;5;160m";
    }
}

bool should_colorize_output() {
    if (!config::colors_enabled) {
        return false;
    }

    if (!shell || !shell->get_interactive_mode()) {
        return false;
    }

    return isatty(STDERR_FILENO) != 0;
}

}  // namespace

// Active line tracking runs only on the main execution thread.
const ActiveLineScope* ActiveLineScope::active_location_ = nullptr;

ActiveLineScope::ActiveLineScope(size_t line, std::string_view source, size_t offset,
                                 const syntax::Command* command)
    : ActiveLineScope(command_line(line, source, offset, command), source, offset, line) {
}

size_t ActiveLineScope::command_line(size_t line, std::string_view source, size_t offset,
                                     const syntax::Command* command) {
    const auto& diagnostics = config::active_profile().diagnostics;
    if (diagnostics.command_offset && command) {
        const size_t end = diagnostics.command_offset(*command, source);
        if (end > offset && end <= source.size()) {
            const auto prefix = source.substr(offset, end - offset);
            const auto physical =
                static_cast<size_t>(std::count(prefix.begin(), prefix.end(), '\n'));
            line += diagnostics.lines(prefix, physical);
        }
    }
    return line;
}

size_t ActiveLineScope::line_at(std::string_view source, size_t offset) {
    for (auto scope = active_location_; scope; scope = scope->previous_) {
        if (scope->source_.data() == source.data() && scope->offset_ <= offset) {
            const auto prefix = source.substr(scope->offset_, offset - scope->offset_);
            const auto physical =
                static_cast<size_t>(std::count(prefix.begin(), prefix.end(), '\n'));
            return scope->source_line_ +
                   config::active_profile().diagnostics.lines(prefix, physical);
        }
    }
    return current_line();
}

ErrorInfo::ErrorInfo() : type(ErrorType::UNKNOWN_ERROR), severity(ErrorSeverity::ERROR) {
}

ErrorInfo::ErrorInfo(ErrorType t, ErrorSeverity s, const std::string& cmd, const std::string& msg,
                     const std::vector<std::string>& sugg)
    : type(t), severity(s), command_used(cmd), message(msg), suggestions(sugg) {
}

ErrorInfo::ErrorInfo(ErrorType t, const std::string& cmd, const std::string& msg,
                     const std::vector<std::string>& sugg)
    : type(t),
      severity(get_default_severity(t)),
      command_used(cmd),
      message(msg),
      suggestions(sugg) {
}

ErrorSeverity ErrorInfo::get_default_severity(ErrorType type) {
    switch (type) {
        case ErrorType::SYNTAX_ERROR:
            return ErrorSeverity::CRITICAL;
        case ErrorType::COMMAND_NOT_FOUND:
            return ErrorSeverity::ERROR;
        case ErrorType::PERMISSION_DENIED:
            return ErrorSeverity::ERROR;
        case ErrorType::FILE_NOT_FOUND:
            return ErrorSeverity::ERROR;
        case ErrorType::INVALID_ARGUMENT:
            return ErrorSeverity::INFO;
        case ErrorType::RUNTIME_ERROR:
            return ErrorSeverity::ERROR;
        case ErrorType::FATAL_ERROR:
            return ErrorSeverity::CRITICAL;
        case ErrorType::UNKNOWN_ERROR:
        default:
            return ErrorSeverity::ERROR;
    }
}

std::string script_syntax_message(const syntax::SyntaxError& error, std::string_view source,
                                  size_t base, size_t first_line, const std::string& path) {
    const size_t offset = base + error.offset();
    const auto prefix = source.substr(0, std::min(offset, source.size()));
    const size_t error_line =
        first_line + 1 + static_cast<size_t>(std::count(prefix.begin(), prefix.end(), '\n'));
    std::string message = "line " + std::to_string(error_line) + ": " + error.what();
    if (error.expected() == "'in'" && error.opener_offset() != static_cast<size_t>(-1)) {
        const size_t opener = std::min(base + error.opener_offset(), source.size());
        if (source.substr(opener, 4) == "case") {
            message += "; missing 'in' keyword";
        }
    }
    if (error.expected() == "'do'" && error.opener_offset() != static_cast<size_t>(-1)) {
        const size_t opener = std::min(base + error.opener_offset(), source.size());
        if (source.substr(opener, 3) == "for") {
            message += "; expected 'in' before the loop list";
        }
    }
    if (!path.empty()) {
        size_t opener_line = error_line;
        if (error.opener_offset() != static_cast<size_t>(-1)) {
            const size_t opener = std::min(base + error.opener_offset(), source.size());
            const auto opener_prefix = source.substr(0, opener);
            opener_line =
                first_line + 1 +
                static_cast<size_t>(std::count(opener_prefix.begin(), opener_prefix.end(), '\n'));
        }
        message += " (line " + std::to_string(opener_line) + ", source " + path + ")";
    }
    return message;
}

bool print_dialect_syntax_error(const syntax::SyntaxError& error, std::string_view source,
                                size_t base, size_t first_line) {
    const auto format = config::active_profile().diagnostics.syntax;
    if (!format) {
        return false;
    }
    if (const auto* inner = error.substitution();
        inner && config::dialect_policy().expansion.backquote_line_reset) {
        return print_dialect_syntax_error(inner->cause, inner->source);
    }
    const auto prefix = source.substr(0, base + error.offset());
    size_t line =
        first_line + 1 + static_cast<size_t>(std::count(prefix.begin(), prefix.end(), '\n'));
    const auto message = format(error, source, prefix.size(), line);
    const ActiveLineScope location(line);
    print_error({ErrorType::SYNTAX_ERROR, "", message, {}});
    return true;
}

void print_error(const ErrorInfo& error) {
    append_error_log(error);
    const bool colorize_output = should_colorize_output();
    const char* color_prefix = colorize_output ? severity_to_color(error.severity) : "";
    const char* color_reset = colorize_output ? kResetColor : "";

    if (colorize_output) {
        std::cerr << color_prefix;
    }

    append_error_header(std::cerr, error);
    std::cerr << diagnostic_separator(error);
    append_error_suggestions(std::cerr, error);

    if (colorize_output) {
        std::cerr << color_reset;
    }

    if (ErrorType::FATAL_ERROR == error.type) {
        _exit(EXIT_FAILURE);
    }
}

void print_error_errno(const ErrorInfo& error) {
    int saved_errno = errno;
    if (saved_errno == 0) {
        print_error(error);
        return;
    }

    ErrorInfo logged_error = error;
    std::string errno_message = std::strerror(saved_errno);
    if (!logged_error.message.empty()) {
        logged_error.message += ": ";
    }
    logged_error.message += errno_message;
    append_error_log(logged_error);

    const bool colorize_output = should_colorize_output();
    const char* color_prefix = colorize_output ? severity_to_color(error.severity) : "";
    const char* color_reset = colorize_output ? kResetColor : "";

    if (colorize_output) {
        std::cerr << color_prefix;
    }

    std::ostringstream prefix;
    // A dialect formatter needs the system message before it selects the final wording.
    if (append_error_header(prefix, error, &logged_error)) {
        std::cerr << prefix.str() << '\n';
    } else {
        errno = saved_errno;
        std::perror(prefix.str().c_str());
    }
    append_error_suggestions(std::cerr, error);

    if (colorize_output) {
        std::cerr << color_reset;
    }

    if (ErrorType::FATAL_ERROR == error.type) {
        _exit(EXIT_FAILURE);
    }
}
