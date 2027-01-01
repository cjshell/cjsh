/*
  dash_control.cpp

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

#include "dash_builtins.h"

#include <cstddef>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

#include "builtin.h"
#include "builtin_option_parser.h"
#include "error_out.h"
#include "eval_command.h"
#include "exec_command.h"
#include "exit_command.h"
#include "interpreter.h"
#include "loop_control_commands.h"
#include "pipeline_status_utils.h"
#include "shell.h"
#include "shell_env.h"
#include "source_command.h"
#include "trap_command.h"

namespace {

int illegal_number(const std::vector<std::string>& args) {
    print_error({ErrorType::INVALID_ARGUMENT, args.front(), "Illegal number: " + args[1], {}});
    return posix_special_builtin_error(2);
}

}  // namespace

int dash_exit(Built_ins&, const std::vector<std::string>& args) {
    if (args.size() == 1) {
        return exit_command(args);
    }
    int status = 0;
    return dash_nonnegative_number(args[1], status) ? exit_with_status(status)
                                                    : illegal_number(args);
}

int dash_return(Built_ins& state, const std::vector<std::string>& args) {
    auto& interpreter = *state.owner_shell()->get_interpreter();
    if (args.size() == 1 && (interpreter.in_function_call() || interpreter.in_source_scope())) {
        return return_command(args);
    }
    int status = trap_manager_active_exit_status().value_or(pipeline_status_utils::last_status());
    if (args.size() > 1 && !dash_nonnegative_number(args[1], status)) {
        return illegal_number(args);
    }
    if (interpreter.in_function_call() || interpreter.in_source_scope()) {
        return return_with_status(status);
    }
    // A return ends the EXIT action without replacing the shell's exit status.
    // With -sc, the next input loop reads one command before it observes the return.
    if (trap_manager_in_exit_trap() || (config::execute_command && config::commands_from_stdin)) {
        interpreter.control_flow_state().request_return(status);
        return status;
    }
    return exit_with_status(status);
}

int dash_loop(Built_ins&, const std::vector<std::string>& args) {
    int count = 1;
    if (args.size() > 1 && (!dash_nonnegative_number(args[1], count) || count == 0)) {
        return illegal_number(args);
    }
    const std::vector<std::string> command{args.front(), std::to_string(count)};
    return args.front() == "break" ? break_command(command) : continue_command(command);
}

int dash_literal(Built_ins& state, const std::vector<std::string>& args) {
    // Protect even a literal "--" from the shared option parsers.
    const auto invoke = [&](const std::vector<std::string>& words) {
        if (words.front() == "eval") {
            return eval_command(words, state.owner_shell());
        }
        const int status = exec_command(words);
        if (status != 0 && config::interactive_mode) {
            cjsh_env::set_exit_code(status);
            cjsh_env::request_exit();
        }
        return status;
    };
    if (args.size() < 2 || args[1].empty() || args[1].front() != '-') {
        return invoke(args);
    }
    std::vector<std::string> words{args.front(), "--"};
    words.insert(words.end(), args.begin() + 1, args.end());
    return invoke(words);
}

int dash_source(Built_ins& state, const std::vector<std::string>& args) {
    size_t first = 1;
    if (!builtin_parse_short_options(args, first, ".", [](char) { return false; })) {
        return posix_special_builtin_error(2);
    }
    if (first == args.size()) {
        return 0;
    }
    const auto& name = args[first];
    std::error_code error;
    if (name.find('/') != std::string::npos && std::filesystem::is_directory(name, error)) {
        return 0;
    }
    // A sourced file uses the caller's arguments and checks errexit in its own commands.
    Shell::ErrexitScope errors(state.owner_shell(), Shell::ErrexitScope::Mode::Independent);
    return source_command({".", "--", name});
}
