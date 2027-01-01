/*
  dash_declarations.cpp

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
#include <iostream>
#include <set>
#include <string>
#include <vector>

#include "builtin.h"
#include "builtin_option_parser.h"
#include "error_out.h"
#include "export_command.h"
#include "flags.h"
#include "interpreter.h"
#include "interpreter_error.h"
#include "parser_utils.h"
#include "readonly_command.h"
#include "shell.h"
#include "shell_env.h"
#include "shell_option.h"
#include "variable_manager.h"

namespace {

void print_names(VariableManager& variables, const std::string& command) {
    const bool exporting = command == "export";
    const auto names = exporting ? cjsh_env::exported_variable_names() : readonly_manager_list();
    std::set<std::string> visible(names.begin(), names.end());
    if (exporting) {
        for (const auto& local : variables.get_variable_names()) {
            if (!variables.is_local_variable(local)) {
                continue;
            }
            if (variables.is_exported(local)) {
                visible.insert(local);
            } else {
                visible.erase(local);
            }
        }
    }
    for (const auto& name : visible) {
        if (!is_valid_identifier(name)) {
            continue;
        }
        std::cout << command << ' ' << name;
        if (const auto value = variables.get_variable_if_set(name)) {
            std::cout << '=' << dash_quote(*value);
        }
        std::cout << '\n';
    }
}

int invalid_name(const std::string& command, const std::string& name) {
    print_error({ErrorType::INVALID_ARGUMENT, command, name + ": bad variable name", {}});
    return 2;
}

}  // namespace

std::string dash_quote(const std::string& value) {
    std::string result = "'";
    char quote = '\'';
    for (char ch : value) {
        const char next = ch == '\'' ? '"' : '\'';
        if (next != quote) {
            result += quote;
            quote = next;
            result += quote;
        }
        result += ch;
    }
    return result + quote;
}

int dash_declare(Built_ins& state, const std::vector<std::string>& args) {
    const auto& command = args[0];
    size_t first = 1;
    bool print = false;
    if (!builtin_parse_short_options(args, first, command, [&](char option) {
            print = option == 'p';
            return print;
        })) {
        return 2;
    }
    auto* owner = state.owner_shell();
    auto& variables = owner->get_interpreter()->get_variable_manager();
    if (print || first == args.size()) {
        print_names(variables, command);
        return 0;
    }
    // A bad operand stops the declaration. Earlier operands remain visible.
    for (size_t i = first; i < args.size(); ++i) {
        const auto equal = args[i].find('=');
        const auto name = args[i].substr(0, equal);
        if (!is_valid_identifier(name)) {
            return invalid_name(command, name);
        }
        if (equal != std::string::npos && !readonly_manager_can_assign(name, command)) {
            return 2;
        }
        try {
            if (equal != std::string::npos && name == "OPTIND") {
                flags::positional_getopts() = {config::parse_dash_optind(args[i].substr(equal + 1)),
                                               1};
            }
            if (command == "export") {
                if (variables.is_local_variable(name)) {
                    variables.mark_local_as_exported(name);
                }
                if (export_command({command, "--", args[i]}, owner) != 0) {
                    return 2;
                }
            } else {
                if (equal == std::string::npos && owner->get_shell_option(ShellOption::Allexport) &&
                    !variables.is_local_variable(name) && !variables.variable_is_set(name) &&
                    !readonly_manager_is_declared(name)) {
                    cjsh_env::mark_exported(name);
                }
                if (readonly_command({command, "--", args[i]}) != 0) {
                    return 2;
                }
            }
        } catch (const InterpreterError& error) {
            print_error({ErrorType::INVALID_ARGUMENT, command, error.what(), {}});
            return 2;
        }
    }
    return 0;
}

int dash_unset(Built_ins& state, const std::vector<std::string>& args) {
    size_t first = 1;
    bool function = false;
    if (!builtin_parse_short_options(args, first, "unset", [&](char option) {
            function = option == 'f';
            return function || option == 'v';
        })) {
        return 2;
    }
    for (size_t i = first; i < args.size(); ++i) {
        const auto name = function ? args[i] : args[i].substr(0, args[i].find('='));
        if (!function) {
            if (!is_valid_identifier(name)) {
                return invalid_name("unset", name);
            }
            if (name == "OPTIND" && !readonly_manager_is_declared(name)) {
                print_error({ErrorType::INVALID_ARGUMENT, "unset", "Illegal number: ", {}});
                return 2;
            }
        }
        auto* owner = state.owner_shell();
        if (unset_command({"unset", function ? "-f" : "-v", "--", name}, owner)) {
            return 2;
        }
        if (!function && owner->get_shell_option(ShellOption::Allexport)) {
            auto& variables = owner->get_interpreter()->get_variable_manager();
            if (variables.is_local_variable(name)) {
                variables.mark_local_as_exported(name);
            } else {
                cjsh_env::mark_exported(name);
            }
        }
    }
    return 0;
}
