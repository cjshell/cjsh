/*
  command_command.cpp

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

#include "command_command.h"

#include "builtin_help.h"
#include "builtin_option_parser.h"

#include <cstddef>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "builtin.h"
#include "dialect_prefixes.h"
#include "error_out.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"
#include "type_which_command.h"

int command_command(const std::vector<std::string>& args, Shell* shell,
                    CommandDescriber* describe) {
    if (builtin_handle_help(args, {"Usage: command [-pVv] COMMAND [ARG ...]",
                                   "Execute COMMAND with arguments, bypassing shell functions.", "",
                                   "Options:", "  -p    Use a default PATH value",
                                   "  -v    Print a description of COMMAND (similar to type)",
                                   "  -V    Print a more verbose description of COMMAND"})) {
        return 0;
    }

    size_t start_index = 1;
    std::set<char> flags;
    if (const auto* prefixes = config::active_profile().prefixes) {
        start_index = prefixes->command_options(args, start_index, flags);
    } else if (!builtin_parse_short_options(args, start_index, "command", [&](char option) {
                   if (option != 'p' && option != 'v' && option != 'V') {
                       return false;
                   }
                   flags.insert(option);
                   return true;
               })) {
        return 2;
    }
    if (flags.count('v') || flags.count('V')) {
        return (describe ? describe : describe_commands)(args, shell, start_index, flags);
    }
    if (start_index >= args.size()) {
        return 0;
    }

    if (shell == nullptr) {
        print_error({ErrorType::FATAL_ERROR, "command", "shell not initialized properly", {}});
        return 2;
    }

    std::vector<std::string> exec_args(args.begin() + static_cast<long>(start_index), args.end());

    RegularBuiltinScope regular_scope(args[start_index]);
    cjsh_env::PreparedCommand prepared;
    prepared.args = std::move(exec_args);
    prepared.default_path = flags.count('p') != 0;
    if (config::dialect_policy().builtin.optional_posix_builtins &&
        !shell->get_shell_option(ShellOption::PosixBuiltins)) {
        prepared.is_builtin = false;
    }
    // The trace has the line of `command` itself, as in Bash.
    prepared.traced = true;
    return shell->execute_prepared_command(std::move(prepared));
}
