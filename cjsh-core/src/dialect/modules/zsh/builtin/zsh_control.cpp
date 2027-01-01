/*
  zsh_control.cpp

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

#include <unistd.h>

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

#include "builtin.h"
#include "builtin_help.h"
#include "control_flow.h"
#include "dialect/modules/zsh/zsh_dialect.h"
#include "error_out.h"
#include "flags.h"
#include "interpreter.h"
#include "interpreter_error.h"
#include "shell.h"
#include "shell_env.h"
#include "shell_option.h"
#include "source_command.h"
#include "trap_command.h"

namespace {

std::filesystem::path find_operand(const std::string& command, const std::string& filename) {
    std::error_code error;
    const bool explicit_path = filename.find('/') != std::string::npos;
    // Only source searches the current directory first. Dot reads PATH for a plain name.
    if (access(filename.c_str(), R_OK) == 0 &&
        (explicit_path ||
         (command == "source" && !std::filesystem::is_directory(filename, error)))) {
        return filename;
    }
    if (filename.empty() || (explicit_path && (filename.rfind("../", 0) == 0 ||
                                               !shell->get_shell_option(ShellOption::PathDirs)))) {
        return {};
    }
    const std::string path = cjsh_env::get_shell_variable_value("PATH");
    if (path.empty()) {
        const auto& variables = shell->get_interpreter()->get_variable_manager();
        if (!cjsh_env::shell_variable_is_set("PATH") ||
            (variables.is_indexed_array("path") && variables.get_array_entries("path").empty())) {
            return {};
        }
    }
    return find_source_file(path, filename).value_or(std::filesystem::path{});
}

}  // namespace

int config::zsh_source(const std::vector<std::string>& args) {
    const std::string& command = args.front();
    const size_t first = args.size() > 1 && args[1] == "--" ? 2 : 1;
    if (args.size() <= first) {
        print_error({ErrorType::INVALID_ARGUMENT, command, "missing file operand", {}});
        return 1;
    }
    if (!shell) {
        print_error({ErrorType::FATAL_ERROR, command, "shell not initialized properly", {}});
        return 1;
    }
    const std::string& filename = args[first];
    const auto target = find_operand(command, filename);
    if (target.empty()) {
        print_error({ErrorType::FILE_NOT_FOUND, command, "cannot read file: " + filename, {}});
        return shell->get_shell_option(ShellOption::PosixBuiltins) ? cjsh_env::script_error_exit(1)
                                                                   : 127;
    }
    std::error_code error;
    if (std::filesystem::is_directory(target, error)) {
        return 0;
    }

    const flags::ScopedParameterZero parameter_zero(
        filename, shell->get_shell_option(ShellOption::FunctionArgZero));
    std::optional<flags::ScopedPositionalParameters> parameters;
    if (args.size() > first + 1) {
        parameters.emplace(std::vector<std::string>(
            args.begin() + static_cast<std::ptrdiff_t>(first) + 1, args.end()));
    }
    const int status = shell->execute_script_file(target);
    parameters.reset();
    if (trap_manager_has_active_return_trap()) {
        trap_manager_execute_return_trap(status, true);
    }
    return status;
}

int zsh_loop_command(Built_ins& builtins, const std::vector<std::string>& args) {
    const std::string& command = args.front();
    const bool leave = command == "break";
    if (builtin_handle_help(
            args, leave ? std::vector<std::string>{"Usage: break [N]",
                                                   "Exit N levels of enclosing loops (default 1)."}
                        : std::vector<std::string>{"Usage: continue [N]",
                                                   "Skip to the next iteration of the current loop "
                                                   "or Nth enclosing loop."})) {
        return 0;
    }
    auto* owner = builtins.owner_shell();
    if (!owner || !owner->get_interpreter()) {
        print_error({ErrorType::FATAL_ERROR, command, "shell not initialized properly", {}});
        return 1;
    }
    auto& interpreter = *owner->get_interpreter();
    const size_t first = args.size() > 1 && args[1] == "--" ? 2 : 1;
    if (args.size() > first + 1) {
        print_error({ErrorType::INVALID_ARGUMENT, command, "too many arguments", {}});
        return 1;
    }
    long long level = 1;
    if (args.size() > first) {
        level = interpreter.evaluate_arithmetic_expression(args[first]);
        if (level < 1) {
            throw InterpreterError(args[first] + ": loop count out of range",
                                   InterpreterError::Kind::InputAbort);
        }
    }
    const int loops = interpreter.enclosing_loop_count();
    if (loops == 0) {
        throw InterpreterError(command + ": not in a loop", InterpreterError::Kind::InputAbort);
    }
    interpreter.control_flow_state().request_loop(
        leave ? ControlFlowKind::Break : ControlFlowKind::Continue,
        static_cast<int>(std::min<long long>(level, loops)));
    return 0;
}
