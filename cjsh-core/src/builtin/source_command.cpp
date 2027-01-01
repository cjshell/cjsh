/*
  source_command.cpp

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

#include "source_command.h"

#include "builtin_help.h"

#include <cstddef>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <unistd.h>
#include "builtin.h"
#include "builtin_option_parser.h"
#include "error_out.h"
#include "flags.h"
#include "interpreter.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"
#include "trap_command.h"

namespace {

bool is_readable_file(const std::filesystem::path& path) {
    std::error_code error;
    return access(path.c_str(), R_OK) == 0 && !std::filesystem::is_directory(path, error);
}

int execute_source_impl(const std::vector<std::string>& args, const std::string& command_name,
                        bool allow_p_option) {
    if (const auto run = config::active_profile().source) {
        return run(args);
    }
    size_t file_index = 1;
    std::vector<BuiltinParsedShortOption> options;
    if (!builtin_parse_short_options_ex(
            args, file_index, command_name,
            [allow_p_option](char option) { return option == 'p' && allow_p_option; },
            [](char option) { return option == 'p'; }, options)) {
        return posix_special_builtin_error(2);
    }
    if (args.size() <= file_index) {
        print_error({ErrorType::INVALID_ARGUMENT, command_name, "missing file operand", {}});
        return posix_special_builtin_error(2);
    }

    if (!shell) {
        print_error({ErrorType::FATAL_ERROR, command_name, "shell not initialized properly", {}});
        return 1;
    }

    const std::string& filename = args[file_index];
    std::filesystem::path target_path(filename);
    if (!filename.empty() && filename.find('/') == std::string::npos) {
        if (config::is_posix_mode() || !options.empty()) {
            target_path.clear();
        }
        if (auto found =
                find_source_file(options.empty() ? cjsh_env::get_shell_variable_value("PATH")
                                                 : options.back().value.value_or(""),
                                 filename)) {
            target_path = std::move(*found);
        }
    }
    if ((config::is_posix_mode() || !options.empty()) &&
        (target_path.empty() || access(target_path.c_str(), R_OK) != 0)) {
        print_error({ErrorType::FILE_NOT_FOUND, command_name, "cannot read file: " + filename, {}});
        return posix_special_builtin_error(config::dialect_policy().errors.source_error_status);
    }
    std::error_code status_ec;
    if (std::filesystem::is_directory(target_path, status_ec)) {
        print_error({ErrorType::RUNTIME_ERROR, command_name, "is a directory: " + filename, {}});
        // A POSIX shell continues after this error, as in Bash. A file that the
        // shell cannot read ends it.
        return 1;
    }

    int status = 0;
    if (args.size() == file_index + 1) {
        status = shell->execute_script_file(target_path);
    } else {
        flags::ScopedPositionalParameters positional_params(
            std::vector<std::string>(args.begin() + file_index + 1, args.end()));
        status = shell->execute_script_file(target_path);
        // As in Bash, "set" in the file changes the parameters of the shell, but not of a function.
        if (!shell->get_interpreter()->in_function_scope()) {
            positional_params.keep_assignment();
        }
    }
    if (trap_manager_has_active_return_trap()) {
        trap_manager_execute_return_trap(status, true);
    }
    return status;
}

}  // namespace

std::optional<std::filesystem::path> find_source_file(const std::string& path,
                                                      const std::string& filename) {
    const auto* rules = config::active_profile().search;
    for (size_t start = 0; start <= path.size();) {
        const auto end = path.find(':', start);
        std::optional<std::string_view> entry = std::string_view(path).substr(start, end - start);
        if (rules && rules->directory) {
            entry = rules->directory(*entry, config::SearchKind::Source);
        }
        if (entry) {
            std::filesystem::path candidate = *entry;
            // An absolute operand also gets the prefix.
            if (!candidate.empty()) {
                candidate += '/';
            }
            candidate += filename;
            if (is_readable_file(candidate)) {
                return candidate;
            }
        }
        if (end == std::string::npos) {
            break;
        }
        start = end + 1;
    }
    return std::nullopt;
}

int source_file_in_dialect(config::ShellDialect dialect, const std::vector<std::string>& args,
                           size_t start_index, const std::string& command_name) {
    if (!shell || !shell->get_interpreter()) {
        print_error({ErrorType::FATAL_ERROR, command_name, "shell not initialized properly", {}});
        return 1;
    }
    std::vector<std::string> forwarded;
    forwarded.reserve(args.size() > start_index ? (args.size() - start_index + 1) : 1);
    forwarded.push_back(command_name);
    if (start_index < args.size()) {
        forwarded.insert(forwarded.end(), args.begin() + static_cast<std::ptrdiff_t>(start_index),
                         args.end());
    }
    config::ScopedDialect dialect_scope(dialect, true, true);
    const int status =
        execute_source_impl(forwarded, command_name, !config::uses_posix_grammar(dialect));
    if (status != 0 || cjsh_env::exit_requested()) {
        dialect_scope.discard_captured_options();
    }
    if (!cjsh_env::exit_requested()) {
        shell->get_interpreter()->clear_input_stop();
    }
    return status;
}

int source_command(const std::vector<std::string>& args) {
    const bool invoked_as_source = !args.empty() && args[0] == "source";
    const std::string command_name = invoked_as_source ? "source" : ".";
    if (config::is_posix_mode() && invoked_as_source) {
        print_error({ErrorType::INVALID_ARGUMENT,
                     "source",
                     "'source' is disabled in POSIX mode. Use '.' instead.",
                     {}});
        return 1;
    }
    if (!config::active_profile().source &&
        builtin_handle_help(
            args, {"Usage: " + command_name + " [--dialect NAME] [-p PATH] [--] FILE [ARG ...]",
                   "Execute commands from FILE in the current shell environment.",
                   "  --dialect NAME  evaluate FILE in a scoped dialect (native cjsh mode only)",
                   "  -p PATH         find FILE in the directories of PATH, not of $PATH"})) {
        return 0;
    }

    if (config::dialect_policy().builtin.scoped_eval_and_source && args.size() > 1) {
        std::optional<std::string> dialect_arg;
        size_t next_index = 1;
        if (args[1] == "--dialect") {
            if (args.size() < 3) {
                print_error({ErrorType::INVALID_ARGUMENT,
                             command_name,
                             "--dialect requires a dialect name",
                             {}});
                return 2;
            }
            dialect_arg = args[2];
            next_index = 3;
        } else if (args[1].rfind("--dialect=", 0) == 0) {
            dialect_arg = args[1].substr(10);
            next_index = 2;
        }
        if (dialect_arg.has_value()) {
            const auto parsed = config::parse_shell_dialect(*dialect_arg);
            if (!parsed.has_value()) {
                print_error({ErrorType::INVALID_ARGUMENT,
                             command_name,
                             "invalid dialect: " + *dialect_arg,
                             {"Valid dialects: " + config::dialect_names()}});
                return 2;
            }
            return source_file_in_dialect(*parsed, args, next_index, command_name);
        }
    }

    return execute_source_impl(args, command_name, !config::is_posix_mode());
}
