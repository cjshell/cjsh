/*
  command_command.cpp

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

#include "command_command.h"

#include "builtin_help.h"
#include "builtin_option_parser.h"

#include <cstddef>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "builtin.h"
#include "error_out.h"
#include "interpreter.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"
#include "type_which_command.h"

namespace {
// Zsh treats the first option as the program name if it cannot parse the option list.
size_t zsh_command_options(const std::vector<std::string>& args, size_t first,
                           std::set<char>& flags) {
    size_t i = first;
    for (; i < args.size(); ++i) {
        const auto& option = args[i];
        if (option.size() < 2 || option.front() != '-' || option == "--") {
            break;
        }
        if (option.find_first_not_of("pvV", 1) != std::string::npos) {
            flags.clear();
            return first;
        }
        flags.insert(option.begin() + 1, option.end());
    }
    // Only a lookup accepts several option words.
    if (i > first + 1 && !flags.count('v') && !flags.count('V')) {
        flags.clear();
        return first;
    }
    return i < args.size() && args[i] == "--" ? i + 1 : i;
}
}  // namespace

ZshPrefixScope zsh_prefix_scope(Shell& owner, const std::vector<std::string>& args, size_t first,
                                size_t* program) {
    const auto* interpreter = owner.get_interpreter();
    if (first >= args.size() || (interpreter && interpreter->resolves_to_function(args[first]))) {
        return ZshPrefixScope::Shell;
    }
    const auto* builtins = owner.get_builtins();
    bool require_builtin = false;
    while (first < args.size()) {
        if (program) {
            *program = first;
        }
        const auto& name = args[first++];
        if (!builtins || !builtins->is_builtin_or_runtime_command(name)) {
            return require_builtin ? ZshPrefixScope::MissingBuiltin : ZshPrefixScope::Command;
        }
        if (name == "builtin") {
            if (first == args.size()) {
                return ZshPrefixScope::Assignment;
            }
            require_builtin = true;
            continue;
        }
        require_builtin = false;
        if (name != "command") {
            return ZshPrefixScope::Shell;
        }
        std::set<char> flags;
        first = zsh_command_options(args, first, flags);
        if (flags.count('v') || flags.count('V')) {
            return ZshPrefixScope::Shell;
        }
        if (first == args.size()) {
            return ZshPrefixScope::Empty;
        }
        if (!owner.get_shell_option(ShellOption::PosixBuiltins)) {
            if (program) {
                *program = first;
            }
            return ZshPrefixScope::Command;
        }
    }
    return ZshPrefixScope::Shell;
}

int command_command(const std::vector<std::string>& args, Shell* shell) {
    if (builtin_handle_help(args, {"Usage: command [-pVv] COMMAND [ARG ...]",
                                   "Execute COMMAND with arguments, bypassing shell functions.", "",
                                   "Options:", "  -p    Use a default PATH value",
                                   "  -v    Print a description of COMMAND (similar to type)",
                                   "  -V    Print a more verbose description of COMMAND"})) {
        return 0;
    }

    size_t start_index = 1;
    std::set<char> flags;
    if (config::is_zsh_mode()) {
        start_index = zsh_command_options(args, start_index, flags);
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
        return describe_commands(args, shell, start_index, flags);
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
    if (config::is_zsh_mode() && !shell->get_shell_option(ShellOption::PosixBuiltins)) {
        prepared.is_builtin = false;
    }
    // The trace has the line of `command` itself, as in Bash.
    prepared.traced = true;
    return shell->execute_prepared_command(std::move(prepared));
}
