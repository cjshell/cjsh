/*
  dash_getopts.cpp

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

#include "dash_builtins.h"

#include <cstddef>
#include <iostream>
#include <string>
#include <vector>

#include "builtin.h"
#include "error_out.h"
#include "flags.h"
#include "getopts_command.h"
#include "interpreter_error.h"
#include "parser_utils.h"
#include "readonly_command.h"
#include "shell_env.h"

namespace {

bool set_result(Shell* shell, const std::vector<std::string>& args, const GetoptsResult& result,
                size_t index) {
    std::string value = "?";
    if (result.kind != GetoptsKind::End) {
        const bool silent = !args[1].empty() && args[1].front() == ':';
        const bool missing = result.kind == GetoptsKind::Missing;
        const bool error = missing || result.kind == GetoptsKind::Unknown;
        if (!error) {
            value = result.option;
        } else if (silent) {
            if (missing) {
                value = ":";
            }
        } else if (missing) {
            std::cerr << "No arg for -" << result.option << " option\n";
        } else {
            std::cerr << "Illegal option -" << result.option << '\n';
        }
        if (!readonly_manager_can_assign("OPTARG", "getopts")) {
            return false;
        }
        if (error && !silent) {
            (void)cjsh_env::unset_shell_or_local_variable_value(shell, "OPTARG");
        } else {
            const auto& argument = error ? result.option : result.argument;
            if (!cjsh_env::set_shell_or_local_variable_value(shell, "OPTARG", argument)) {
                return false;
            }
        }
    }

    // Dash writes each variable before it checks the next destination.
    if (!readonly_manager_can_assign("OPTIND", "getopts") ||
        !cjsh_env::set_shell_or_local_variable_value(shell, "OPTIND", std::to_string(index))) {
        return false;
    }
    const auto name = args[2].substr(0, args[2].find('='));
    if (!is_valid_identifier(name)) {
        print_error({ErrorType::INVALID_ARGUMENT, "getopts", name + ": bad variable name", {}});
        return false;
    }
    if (!readonly_manager_can_assign(name, "getopts")) {
        return false;
    }
    try {
        return cjsh_env::set_shell_or_local_variable_value(shell, name, value);
    } catch (const InterpreterError& error) {
        print_error({ErrorType::INVALID_ARGUMENT, "getopts", error.what(), {}});
        return false;
    }
}

}  // namespace

int dash_getopts(Built_ins& state, const std::vector<std::string>& args) {
    if (args.size() < 3) {
        print_error(
            {ErrorType::INVALID_ARGUMENT, "getopts", "Usage: getopts optstring var [arg...]", {}});
        return 2;
    }
    GetoptsRules rules;
    rules.advance = GetoptsRules::Advance::GroupStart;
    rules.colon_option = true;
    auto cursor = flags::positional_getopts();
    const auto result = scan_getopts(args, cursor, rules);
    // Assignments to OPTIND reset the cursor, even when getopts writes it.
    if (!set_result(state.owner_shell(), args, result, cursor.index)) {
        flags::positional_getopts() = {};
        return 2;
    }
    flags::positional_getopts() = cursor;
    return result.kind == GetoptsKind::End ? 1 : 0;
}
