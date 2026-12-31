/*
  cd_command.cpp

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

#include "cd_command.h"

#include <unistd.h>
#include <cstddef>
#include <optional>

#include <cstdlib>
#include <exception>
#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "builtin.h"
#include "builtin_help.h"
#include "cjsh_filesystem.h"
#include "directory_stack_commands.h"
#include "error_out.h"
#include "interpreter.h"
#include "interpreter_error.h"
#include "parser_utils.h"
#include "pipeline_status_utils.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"
#include "suggestion_utils.h"

namespace {

// The shell expands an unquoted tilde before cd runs. A ~ that reaches cd was quoted or came
// from an expansion, so it names a directory, as in each reference shell. The same applies
// to -/ outside the native dialect, where it starts a path below the previous directory.
bool operand_names_directory(const std::string& operand) {
    if (operand == "~" || operand.rfind("~/", 0) == 0) {
        return true;
    }
    return operand.rfind("-/", 0) == 0 &&
           (config::is_posix_mode() || config::dialect_policy().builtin.reject_dash_paths);
}

}  // namespace

std::filesystem::path find_cdpath_target(const std::string& directory,
                                         const std::string& current_directory, bool append_slash) {
    const auto first_component = std::string_view(directory).substr(0, directory.find('/'));
    if (directory.rfind('/', 0) == 0 || first_component == "." || first_component == "..") {
        return {};
    }

    const std::string cdpath = cjsh_env::get_shell_variable_value("CDPATH");
    if (cdpath.empty()) {
        return {};
    }

    for (size_t start = 0;;) {
        const size_t end = cdpath.find(':', start);
        std::string entry = cdpath.substr(start, end - start);
        // A literal slash after the root creates a distinct logical path that starts with //.
        const auto base = std::filesystem::path(current_directory);
        const bool literal = append_slash && !entry.empty();
        if (literal) {
            entry += '/';
            entry += directory;
        }
        const auto candidate = literal ? base / entry : base / entry / directory;
        std::error_code error;
        if (std::filesystem::is_directory(candidate, error)) {
            return entry.empty() ? std::filesystem::path{} : candidate;
        }
        if (end == std::string::npos) {
            return {};
        }
        start = end + 1;
    }
}

int cd_command(const std::vector<std::string>& args, std::string& current_directory,
               std::string& previous_directory, Shell* shell) {
    if (builtin_handle_help(args, {"Usage: cd [-L|-P] [-e] [DIR]", "Change the current directory.",
                                   "Use '-' to switch to the previous directory.",
                                   "-L keeps logical paths (default).",
                                   "-P resolves symbolic links to physical paths.",
                                   "With -P, -e returns 1 if the new physical path is unknown."})) {
        return 0;
    }

    bool logical_mode = shell == nullptr || !shell->get_shell_option(ShellOption::Physical);
    bool quiet = false;
    const bool zsh = config::dialect_policy().builtin.directory_stack_options;
    bool check_physical_path = false;
    size_t operand_index = 1;

    while (operand_index < args.size()) {
        const std::string& token = args[operand_index];

        if (token == "--") {
            ++operand_index;
            break;
        }

        if (token == "-") {
            break;
        }

        if (token == "-L" || token == "--logical") {
            logical_mode = true;
            ++operand_index;
            continue;
        }

        if (token == "-P" || token == "--physical") {
            logical_mode = false;
            ++operand_index;
            continue;
        }

        if (token.size() > 1 && token[0] == '-' && token[1] != '-') {
            bool valid = true;
            for (size_t i = 1; i < token.size(); ++i) {
                if (token[i] == 'L') {
                    logical_mode = true;
                } else if (token[i] == 'P') {
                    logical_mode = false;
                } else if (zsh && token[i] == 'q') {
                    quiet = true;
                } else if (!zsh && token[i] == 'e') {
                    check_physical_path = true;
                } else {
                    valid = false;
                    break;
                }
            }

            if (valid) {
                ++operand_index;
                continue;
            }
        }

        if (!zsh && !token.empty() && token[0] == '-') {
            print_error({ErrorType::UNKNOWN_ERROR,
                         ErrorSeverity::INFO,
                         "cd",
                         "invalid option: " + token,
                         {}});
            return 2;
        }

        break;
    }

    if (zsh && args.size() == operand_index + 2) {
        const auto& old = args[operand_index];
        const auto pos = current_directory.find(old);
        if (pos == std::string::npos) {
            print_error({ErrorType::INVALID_ARGUMENT, args[0], "string not in PWD: " + old, {}});
            return 1;
        }
        auto target = current_directory;
        target.replace(pos, old.size(), args.back());
        return change_directory(target, current_directory, previous_directory, shell, logical_mode,
                                nullptr, quiet);
    }
    if (args.size() > operand_index + 1) {
        ErrorInfo error = {ErrorType::INVALID_ARGUMENT,
                           "cd",
                           "too many arguments",
                           {"Usage: cd [-L|-P] [-e] [directory]"}};
        print_error(error);
        return zsh ? 1 : 2;
    }

    const bool require_physical_path = check_physical_path && !logical_mode;
    const int error_status = require_physical_path ? 2 : 1;
    const std::string operand = args.size() > operand_index ? args[operand_index] : "";
    if (zsh && shell != nullptr) {
        if (const auto number = directory_stack_number(operand)) {
            auto& stack = shell->get_directory_stack();
            if (*number > stack.size()) {
                print_error(
                    {ErrorType::INVALID_ARGUMENT, "cd", "directory stack index out of range", {}});
                return 1;
            }
            const size_t index = operand.front() == '+' ? stack.size() - *number : *number;
            if (index == stack.size()) {
                if (!stack.empty()) {
                    stack.pop_back();
                }
                return change_directory(current_directory, current_directory, previous_directory,
                                        shell, logical_mode, nullptr, quiet);
            }
            const int status = change_directory(stack[index], current_directory, previous_directory,
                                                shell, logical_mode, nullptr, quiet);
            if (status == 0) {
                stack.erase(stack.begin() + static_cast<std::ptrdiff_t>(index));
            }
            return status;
        }
    }
    if (args.size() > operand_index && operand.empty()) {
        print_error({ErrorType::INVALID_ARGUMENT, "cd", "empty directory operand", {}});
        return error_status;
    }
    const bool from_home = args.size() == operand_index && cjsh_env::shell_variable_is_set("HOME");
    const auto directory = from_home ? cjsh_env::get_shell_variable_value("HOME") : operand;
    std::filesystem::path cdpath_target;
    const bool previous = !from_home && (directory == "-" || directory.rfind("-/", 0) == 0) &&
                          !operand_names_directory(directory);
    if (!directory.empty() && !previous) {
        cdpath_target = find_cdpath_target(directory, logical_mode ? current_directory : ".");
    }
    std::string target = cdpath_target.empty() ? directory : cdpath_target.string();
    if (from_home && cdpath_target.empty()) {
        // HOME can contain a relative path named "-" or "~".
        target = (std::filesystem::path(".") / directory).string();
    } else if (cdpath_target.empty() && operand_names_directory(operand)) {
        target = "./" + operand;
    }
    if (operand == "-") {
        target = cjsh_env::get_shell_variable_value("OLDPWD");
        if (target.empty()) {
            print_error({ErrorType::RUNTIME_ERROR, "cd", "OLDPWD is empty or unset", {}});
            return error_status;
        }
        if (!std::filesystem::path(target).is_absolute()) {
            target = "./" + target;
        }
    }

    bool from_variable = false;
    if (operand != "-" && shell->get_shell_option(ShellOption::CdableVars) &&
        is_valid_identifier(operand)) {
        std::error_code error;
        const auto path = std::filesystem::path(current_directory) / target;
        const std::string value = cjsh_env::get_shell_variable_value(operand);
        if (!std::filesystem::exists(path, error) && cjsh_env::shell_variable_is_set(operand)) {
            if (value.empty()) {
                std::cout << '\n';
                return 0;
            }
            target = value;
            from_variable = true;
        }
    }

    std::error_code physical_path_error;
    if (change_directory(target, current_directory, previous_directory, shell, logical_mode,
                         &physical_path_error, quiet) != 0) {
        return error_status;
    }
    if (require_physical_path && physical_path_error) {
        print_error(
            {ErrorType::RUNTIME_ERROR,
             "cd",
             "cannot determine the physical working directory: " + physical_path_error.message(),
             {}});
        return 1;
    }
    if (from_variable && !zsh) {
        std::cout << target << '\n';
    } else if ((!zsh || (shell && shell->get_interactive_mode())) && !physical_path_error &&
               (operand == "-" || !cdpath_target.empty())) {
        std::cout << current_directory << '\n';
    }
    return 0;
}

std::string normalize_logical_directory(const std::filesystem::path& path) {
    std::string normalized = path.lexically_normal().string();
    while (normalized.size() > 1 && normalized.back() == '/') {
        normalized.pop_back();
    }
    // POSIX keeps exactly two leading slashes, because a system can give them a meaning.
    const std::string& raw = path.native();
    if (raw.rfind("//", 0) == 0 && raw.rfind("///", 0) != 0 && normalized.rfind("//", 0) != 0 &&
        normalized.rfind('/', 0) == 0) {
        normalized.insert(normalized.begin(), '/');
    }
    return normalized;
}

std::optional<int> run_directory_hooks(Shell* shell, bool changed) {
    if (shell && (config::dialect_policy().builtin.directory_stack_options ||
                  (!config::is_session_posix_mode() && changed))) {
        shell->execute_hooks(HookType::Chpwd);
        const auto* interpreter = shell->get_interpreter();
        if (cjsh_env::exit_requested() || (interpreter && interpreter->line_stopped())) {
            return pipeline_status_utils::last_status();
        }
    }
    return std::nullopt;
}

bool enter_directory(const std::filesystem::path& path, bool logical_mode,
                     std::string& next_directory, std::error_code& physical_path_error) {
    if (chdir(path.c_str()) != 0) {
        return false;
    }
    cjsh_filesystem::recheck_path_hash_after_cd();
    physical_path_error.clear();
    next_directory =
        logical_mode ? path.string() : std::filesystem::current_path(physical_path_error).string();
    return true;
}

namespace {

bool logical_components_exist(const std::filesystem::path& path) {
    if (path.native().find("..") == std::string::npos) {
        return true;
    }
    std::filesystem::path prefix = path.root_path();
    for (const auto& component : path.relative_path()) {
        if (component == ".") {
            continue;
        }
        if (component == "..") {
            std::error_code error;
            if (!std::filesystem::is_directory(prefix, error) || error) {
                return false;
            }
            if (prefix.has_relative_path()) {
                prefix = prefix.parent_path();
            }
            continue;
        }
        prefix /= component;
    }
    return true;
}

}  // namespace

int change_directory(const std::string& dir, std::string& current_directory,
                     std::string& previous_directory, Shell* shell, bool logical_mode,
                     std::error_code* physical_path_error, bool quiet) {
    std::string target_dir = dir;
    std::string requested_dir = dir;

    if (target_dir.empty() || target_dir == "~") {
        if (!cjsh_env::shell_variable_is_set("HOME")) {
            ErrorInfo error = {
                ErrorType::RUNTIME_ERROR, "cd", "HOME environment variable is not set", {}};
            print_error(error);
            return 1;
        }
        target_dir = "~";
        requested_dir = "~";
    }

    if ((target_dir == "-") && previous_directory.empty()) {
        ErrorInfo error = {ErrorType::RUNTIME_ERROR, "cd", "No previous directory", {}};
        print_error(error);
        return 1;
    }

    if (target_dir.rfind("-/", 0) == 0 && previous_directory.empty()) {
        ErrorInfo error = {ErrorType::RUNTIME_ERROR, "cd", "No previous directory", {}};
        print_error(error);
        return 1;
    }

    std::filesystem::path dir_path;

    try {
        dir_path = cjsh_filesystem::expand_shell_path_token(
            target_dir, logical_mode ? current_directory : "", previous_directory);
        if (dir_path.empty()) {
            ErrorInfo error = {
                ErrorType::FILE_NOT_FOUND, "cd", requested_dir + ": no such file or directory", {}};
            print_error(error);
            return 1;
        }

        if (logical_mode && !logical_components_exist(dir_path)) {
            std::vector<std::string> suggestions;
            if (shell && shell->get_interactive_mode() && config::smart_cd_enabled() &&
                config::error_suggestions_enabled && !config::minimal_mode &&
                !config::secure_mode) {
                suggestions =
                    suggestion_utils::generate_cd_suggestions(requested_dir, current_directory);
            }
            print_error({ErrorType::FILE_NOT_FOUND, "cd",
                         requested_dir + ": no such file or directory", suggestions});
            return 1;
        }

        if (logical_mode) {
            dir_path = normalize_logical_directory(dir_path);
        }

        // like bash, report the system error for a path that cd cannot inspect.
        std::error_code status_error;
        const std::filesystem::file_status status = std::filesystem::status(dir_path, status_error);
        if (status_error && status_error != std::errc::no_such_file_or_directory) {
            print_error({ErrorType::UNKNOWN_ERROR,
                         "cd",
                         requested_dir + ": " + status_error.message(),
                         {}});
            return 1;
        }

        if (!std::filesystem::exists(status)) {
            std::vector<std::string> suggestions;
            if (shell && shell->get_interactive_mode() && config::smart_cd_enabled() &&
                config::error_suggestions_enabled && !config::minimal_mode &&
                !config::secure_mode) {
                suggestions =
                    suggestion_utils::generate_cd_suggestions(requested_dir, current_directory);
            }
            print_error({ErrorType::FILE_NOT_FOUND, "cd",
                         requested_dir + ": no such file or directory", suggestions});
            return 1;
        }

        if (!std::filesystem::is_directory(status)) {
            ErrorInfo error = {
                ErrorType::INVALID_ARGUMENT, "cd", requested_dir + ": not a directory", {}};
            print_error(error);
            return 1;
        }

        std::string old_directory = current_directory;

        std::string next_directory;
        std::error_code error;
        if (!enter_directory(dir_path, logical_mode, next_directory, error)) {
            print_error_errno({ErrorType::UNKNOWN_ERROR, "cd", requested_dir, {}});
            return 1;
        }
        if (shell && shell->get_builtins()) {
            shell->get_builtins()->physical_directory_cache().clear();
        }
        if (!logical_mode && physical_path_error != nullptr) {
            *physical_path_error = error;
        }
        if (error) {
            next_directory =
                normalize_logical_directory(std::filesystem::path(old_directory) / dir_path);
        }

        current_directory = next_directory;

        // like bash, a readonly PWD or OLDPWD fails the command after the change.
        const bool pwd_set = cjsh_env::set_shell_variable_value("PWD", current_directory);
        const bool oldpwd_set = cjsh_env::set_shell_variable_value("OLDPWD", old_directory);

        previous_directory = old_directory;

        if (!quiet) {
            if (auto status = run_directory_hooks(shell, old_directory != current_directory)) {
                return *status;
            }
        }

        return (pwd_set && oldpwd_set) ? 0 : 1;
    } catch (const InterpreterError&) {
        throw;
    } catch (const std::filesystem::filesystem_error& e) {
        ErrorInfo error = {ErrorType::RUNTIME_ERROR, "cd", std::string(e.what()), {}};
        print_error(error);
        return 1;
    } catch (const std::exception& e) {
        ErrorInfo error = {
            ErrorType::RUNTIME_ERROR, "cd", "unexpected error: " + std::string(e.what()), {}};
        print_error(error);
        return 1;
    }
}
