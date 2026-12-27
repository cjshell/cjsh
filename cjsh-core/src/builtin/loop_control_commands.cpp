/*
  loop_control_commands.cpp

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

#include "loop_control_commands.h"

#include "builtin.h"
#include "builtin_help.h"

#include <algorithm>
#include <climits>
#include <cstddef>
#include <string>
#include <vector>
#include "control_flow.h"
#include "error_out.h"
#include "exit_command.h"
#include "interpreter.h"
#include "interpreter_error.h"
#include "numeric_utils.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"
#include "trap_command.h"

namespace {

int set_loop_control_level(const std::vector<std::string>& args, const std::string& command,
                           ControlFlowKind kind) {
    auto* interpreter = shell ? shell->get_interpreter() : nullptr;
    // leave every enclosing loop, so a bad count cannot repeat the loop forever.
    auto leave_loops = [&] {
        if (interpreter && interpreter->enclosing_loop_count() > 0) {
            interpreter->control_flow_state().request_loop(ControlFlowKind::Break,
                                                           interpreter->enclosing_loop_count(), 1);
        }
    };
    const bool outside_loop = !interpreter || interpreter->enclosing_loop_count() == 0;
    const bool ksh = config::is_ksh_mode();
    const bool zsh = config::is_zsh_mode();
    if (zsh && !interpreter) {
        print_error({ErrorType::FATAL_ERROR, command, "shell not initialized properly", {}});
        return 1;
    }
    if (outside_loop && !config::is_posix_mode() && !ksh && !zsh) {
        print_error({ErrorType::INVALID_ARGUMENT,
                     command,
                     "only meaningful in a `for', `while', `until', or `select' loop",
                     {}});
        return 0;
    }
    const size_t first = !config::is_posix_mode() && args.size() > 1 && args[1] == "--" ? 2 : 1;
    const bool posix = config::is_posix_mode();
    const bool regular = (posix || ksh) && !special_builtin_error_is_fatal();
    const auto reject = [&](const std::string& message, int status) {
        if (zsh) {
            throw InterpreterError(message, InterpreterError::Kind::InputAbort);
        }
        print_error({ErrorType::INVALID_ARGUMENT, command, message, {}});
        if (regular) {
            return status;
        }
        leave_loops();
        return !posix && !ksh && status == 1 ? status : cjsh_env::script_error_exit(status);
    };
    int level = 1;
    if (args.size() > first) {
        if (args.size() > first + 1 && zsh) {
            print_error({ErrorType::INVALID_ARGUMENT, command, "too many arguments", {}});
            return 1;
        }
        const std::string& operand = args[first];
        long value = 0;
        if (ksh && first == 1 && operand.size() > 1 && operand[0] == '-') {
            return reject("invalid option: " + operand, 2);
        }
        if (zsh) {
            value = static_cast<long>(
                std::min<long long>(interpreter->evaluate_arithmetic_expression(operand), INT_MAX));
        } else if (!numeric_utils::parse_long_strict(operand, value)) {
            const bool status_one = ksh || config::shell_dialect() == config::ShellDialect::Posix;
            return reject(operand + ": numeric argument required", status_one ? 1 : 2);
        }
        if (value < 1) {
            return reject(operand + ": loop count out of range", posix ? 2 : 1);
        }
        level = static_cast<int>(std::min<long>(value, INT_MAX));
        if (args.size() > first + 1 && !posix && !ksh) {
            print_error({ErrorType::INVALID_ARGUMENT, command, "too many arguments", {}});
            interpreter->drop_line();
            return 1;
        }
    }

    if (outside_loop) {
        return zsh ? reject(command + ": not in a loop", 1) : 0;
    }
    interpreter->control_flow_state().request_loop(
        kind, std::min(level, interpreter->enclosing_loop_count()));
    return 0;
}

}  // namespace

int break_command(const std::vector<std::string>& args) {
    if (builtin_handle_help(
            args, {"Usage: break [N]", "Exit N levels of enclosing loops (default 1)."})) {
        return 0;
    }
    return set_loop_control_level(args, "break", ControlFlowKind::Break);
}

int continue_command(const std::vector<std::string>& args) {
    if (builtin_handle_help(
            args, {"Usage: continue [N]",
                   "Skip to the next iteration of the current loop or Nth enclosing loop."})) {
        return 0;
    }
    return set_loop_control_level(args, "continue", ControlFlowKind::Continue);
}

int return_command(const std::vector<std::string>& args) {
    if (builtin_handle_help(
            args, {"Usage: return [--] [N]",
                   "Exit a function with status N (default uses last command status)."})) {
        return 0;
    }
    auto& interpreter = *shell->get_interpreter();
    int exit_code = numeric_utils::parse_exit_status_or(cjsh_env::get_shell_variable_value("?"), 0);
    if (auto trap_status = trap_manager_active_return_status(interpreter.function_scope_depth(),
                                                             interpreter.source_scope_depth())) {
        exit_code = *trap_status;
    }
    const bool can_return = interpreter.in_function_call() || interpreter.in_source_scope();
    if (!can_return && config::uses_bash_variables()) {
        print_error({ErrorType::UNKNOWN_ERROR,
                     "return",
                     "can only `return' from a function or sourced script",
                     {}});
        return 2;
    }
    const std::size_t first =
        (!config::is_dash_mode() && args.size() > 1 && args[1] == "--") ? 2 : 1;
    if (args.size() > first) {
        const auto& value = args[first];
        if (config::is_zsh_mode() && args.size() > first + 1) {
            print_error({ErrorType::INVALID_ARGUMENT, "return", "too many arguments", {}});
            return 1;
        }
        const auto parsed_status = parse_status_operand(value, first == 2);
        if (!parsed_status) {
            print_error({ErrorType::INVALID_ARGUMENT, "return", "invalid exit code: " + value, {}});
            if (config::is_ksh_mode()) {
                return special_builtin_error_is_fatal() ? cjsh_env::script_error_exit(2) : 2;
            }
            if (!config::is_posix_mode()) {
                interpreter.control_flow_state().request_return(2);
            }
            return posix_special_builtin_error(2);
        }
        if (args.size() > first + 1 && config::uses_bash_variables()) {
            print_error({ErrorType::INVALID_ARGUMENT, "return", "too many arguments", {}});
            interpreter.drop_line();
            return 1;
        }
        exit_code = *parsed_status;
    }

    if (!can_return) {
        if (config::is_ksh_mode()) {
            exit_code &= 0xff;
        }
        if (!config::interactive_mode) {
            cjsh_env::set_exit_code(exit_code);
            cjsh_env::request_exit();
        }
        return exit_code;
    }
    interpreter.control_flow_state().request_return(exit_code);
    if (config::is_zsh_mode() && exit_code != 0) {
        (void)interpreter.failure_stops_shell(exit_code);
    }
    return exit_code;
}
