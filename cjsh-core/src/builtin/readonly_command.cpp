/*
  readonly_command.cpp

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

#include "readonly_command.h"

#include "builtin_help.h"
#include "builtin_option_parser.h"
#include "declare_command.h"

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>
#include "error_out.h"
#include "interpreter.h"
#include "parameter_utils.h"
#include "parser_utils.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"

namespace {
struct ReadonlyState {
    std::unordered_set<std::string> readonly_vars;
};

struct ReadonlyFunctionState {
    std::unordered_set<std::string> readonly_functions;
};

bool is_builtin_readonly_var(const std::string& name) {
    if (name.size() == 1) {
        const unsigned char c = static_cast<unsigned char>(name[0]);
        return (c >= '0' && c <= '9' && !config::dialect_policy().variables.typeset_attributes) ||
               parameter_utils::is_special_parameter_char(name[0]);
    }
    if (config::is_posix_mode()) {
        return false;
    }
    return (name == "PIPESTATUS" && config::dialect_policy().variables.readonly_pipestatus) ||
           name == "CJSH_VERSION" ||
           (config::is_readonly_dialect_variable(name) &&
            !(shell && shell->get_interpreter() &&
              shell->get_interpreter()->get_variable_manager().hides_special_parameter(name)));
}

ReadonlyState& readonly_state() {
    static ReadonlyState state;
    return state;
}

ReadonlyFunctionState& readonly_function_state() {
    static ReadonlyFunctionState state;
    return state;
}
}  // namespace

void readonly_manager_set(const std::string& name) {
    (void)readonly_state().readonly_vars.insert(name);
}

bool readonly_manager_is_declared(const std::string& name) {
    const auto& vars = readonly_state().readonly_vars;
    return !vars.empty() && vars.find(name) != vars.end();
}

void readonly_manager_clear(const std::string& name) {
    auto& vars = readonly_state().readonly_vars;
    if (!vars.empty()) {
        (void)vars.erase(name);
    }
}

bool readonly_manager_is(const std::string& name) {
    if (is_builtin_readonly_var(name)) {
        return true;
    }
    const auto& vars = readonly_state().readonly_vars;
    return !vars.empty() && vars.find(name) != vars.end();
}

bool readonly_manager_can_assign(const std::string& name, const std::string& command_name) {
    if (!readonly_manager_is(name)) {
        return true;
    }

    print_error({ErrorType::INVALID_ARGUMENT, command_name, name + ": readonly variable", {}});
    return false;
}

void readonly_function_manager_set(const std::string& name) {
    (void)readonly_function_state().readonly_functions.insert(name);
}

bool readonly_function_manager_is(const std::string& name) {
    const auto& funcs = readonly_function_state().readonly_functions;
    return !funcs.empty() && funcs.find(name) != funcs.end();
}

std::vector<std::string> readonly_manager_list() {
    const auto& vars = readonly_state().readonly_vars;
    std::vector<std::string> result(vars.begin(), vars.end());
    std::sort(result.begin(), result.end());
    return result;
}

namespace {
std::vector<std::string> readonly_function_manager_list() {
    const auto& funcs = readonly_function_state().readonly_functions;
    std::vector<std::string> result(funcs.begin(), funcs.end());
    std::sort(result.begin(), result.end());
    return result;
}

void print_readonly_variables(bool quote_values) {
    auto readonly_vars = readonly_manager_list();

    for (const std::string& var : readonly_vars) {
        if (!cjsh_env::shell_variable_is_set(var)) {
            std::cout << "readonly " << var << '\n';
            continue;
        }

        if (quote_values) {
            std::cout << "readonly " << var << '='
                      << cjsh_env::quote_shell_value(cjsh_env::get_shell_variable_value(var))
                      << '\n';
        } else {
            std::cout << "readonly " << var << "=" << cjsh_env::get_shell_variable_value(var)
                      << '\n';
        }
    }
}
}  // namespace

int readonly_command(const std::vector<std::string>& args) {
    if (builtin_handle_help(args, {"Usage: readonly [-pf] NAME[=VALUE] ...",
                                   "Mark shell variables as readonly and optionally assign values.",
                                   "-p prints readonly variables.",
                                   "-f operates on shell functions instead of variables."})) {
        return 0;
    }
    if (config::dialect_policy().variables.typeset_attributes) {
        return declare_command(args, shell.get());
    }
    const auto list_as_declare = [](const char* options) {
        return declare_command({"declare", options}, shell.get());
    };
    if (args.size() == 1) {
        if (config::dialect_policy().builtin.print_export_declarations) {
            return list_as_declare("-r");
        }
        print_readonly_variables(false);
        return 0;
    }

    bool print_mode = false;
    bool function_mode = false;
    bool indexed_array_mode = false;
    bool associative_array_mode = false;
    std::size_t start_index = 1;

    const bool options_ok =
        builtin_parse_short_options(args, start_index, "readonly", [&](char option) {
            switch (option) {
                case 'p':
                    print_mode = true;
                    return true;
                case 'f':
                    function_mode = true;
                    return true;
                case 'a':
                    if (config::is_posix_mode()) {
                        return false;
                    }
                    indexed_array_mode = true;
                    associative_array_mode = false;
                    return true;
                case 'A':
                    if (config::is_posix_mode()) {
                        return false;
                    }
                    associative_array_mode = true;
                    indexed_array_mode = false;
                    return true;
                default:
                    return false;
            }
        });
    if (!options_ok) {
        return 2;
    }

    if (function_mode) {
        if (config::dialect_policy().builtin.print_export_declarations &&
            start_index >= args.size()) {
            return list_as_declare("-fr");
        }
        if (print_mode || start_index >= args.size()) {
            auto readonly_funcs = readonly_function_manager_list();
            for (const std::string& func : readonly_funcs) {
                std::cout << "readonly -f " << func << '\n';
            }
            return 0;
        }

        if (!shell || !shell->get_interpreter()) {
            print_error(
                {ErrorType::RUNTIME_ERROR, "readonly", "shell interpreter not available", {}});
            return 1;
        }

        auto* interpreter = shell->get_interpreter();
        for (std::size_t i = start_index; i < args.size(); ++i) {
            const std::string& func_name = args[i];
            if (!interpreter->has_function(func_name)) {
                print_error({ErrorType::INVALID_ARGUMENT,
                             "readonly",
                             func_name + ": function not found",
                             {}});
                return 1;
            }
            readonly_function_manager_set(func_name);
        }
        return 0;
    }

    if (config::dialect_policy().builtin.print_export_declarations && start_index >= args.size()) {
        return list_as_declare(indexed_array_mode ? "-ar" : associative_array_mode ? "-Ar" : "-r");
    }
    if (print_mode && start_index >= args.size()) {
        print_readonly_variables(true);
        return 0;
    }

    for (std::size_t i = start_index; i < args.size(); ++i) {
        const auto operand = parse_assignment_operand(args[i], "readonly");
        bool append = false;
        std::string target_name = operand.name;
        if (config::active_profile().grammar.append_assignment && operand.has_assignment &&
            !target_name.empty() && target_name.back() == '+') {
            append = true;
            target_name.pop_back();
        }

        if (cjsh_env::TemporaryEnvAssignmentScope::keep(
                target_name,
                operand.has_assignment ? std::optional<std::string>(operand.value) : std::nullopt,
                true)) {
            continue;
        }

        if (operand.has_assignment) {
            if (!cjsh_env::is_valid_env_name(target_name)) {
                print_error(
                    {ErrorType::INVALID_ARGUMENT, "readonly", "invalid name: " + operand.name, {}});
                return 1;
            }

            if (!readonly_manager_can_assign(target_name, "readonly")) {
                return 1;
            }

            const std::string& value = operand.value;
            if (indexed_array_mode || associative_array_mode) {
                if (!shell || !shell->get_interpreter()) {
                    print_error(
                        {ErrorType::FATAL_ERROR, "readonly", "shell not initialized properly", {}});
                    return 1;
                }
                auto& variables = shell->get_interpreter()->get_variable_manager();
                bool ok =
                    variables.declare_array_attribute(target_name, associative_array_mode, false,
                                                      !variables.is_local_variable(target_name));
                if (ok && value.size() > 1 && value.front() == '(' && value.back() == ')') {
                    ok = shell->get_interpreter()->assign_array_text(
                        value, target_name, append, !variables.is_local_variable(target_name));
                } else if (ok) {
                    ok = variables.assign_variable(target_name, value, append);
                }
                if (!ok) {
                    return 1;
                }
            } else if (!cjsh_env::set_shell_or_local_variable_value(shell.get(), target_name, value,
                                                                    append)) {
                if (!shell || !shell->get_interpreter()) {
                    print_error(
                        {ErrorType::FATAL_ERROR, "readonly", "shell not initialized properly", {}});
                    return 1;
                }
                print_error({ErrorType::INVALID_ARGUMENT,
                             "readonly",
                             "invalid assignment target: " + target_name,
                             {}});
                return 1;
            }

            auto& variables = shell->get_interpreter()->get_variable_manager();
            variables.mark_readonly(variables.write_target_name(target_name));
        } else {
            if (!cjsh_env::is_valid_env_name(target_name)) {
                print_error(
                    {ErrorType::INVALID_ARGUMENT, "readonly", "invalid name: " + operand.name, {}});
                return 1;
            }
            if (!shell || !shell->get_interpreter()) {
                print_error(
                    {ErrorType::FATAL_ERROR, "readonly", "shell not initialized properly", {}});
                return 1;
            }
            auto& variables = shell->get_interpreter()->get_variable_manager();
            if (const std::string empty = variables.write_target_name(target_name);
                variables.is_empty_nameref(empty)) {
                // As in Bash, a prefix gives the operand its target, but not a reference behind it.
                const auto target =
                    empty == target_name
                        ? cjsh_env::TemporaryEnvAssignmentScope::take_own_value(empty)
                        : std::nullopt;
                if (target && *target == empty) {
                    // A reference cannot have its own name as a target, but it becomes readonly.
                    variables.mark_readonly(empty);
                    continue;
                }
                if (target && variables.is_valid_nameref_target(empty, *target) &&
                    variables.set_first_target(empty, *target)) {
                    variables.mark_readonly(empty);
                    continue;
                }
                // As in Bash, this error does not change the status.
                print_error({ErrorType::INVALID_ARGUMENT,
                             "readonly",
                             target_name + ": name reference has no target",
                             {}});
                continue;
            }
            if (!config::is_posix_mode() && !variables.is_local_variable(target_name)) {
                variables.declare_global_unset(target_name);
            }
            // As in Bash, -a and -A do not change a variable without a value.
            variables.mark_readonly(variables.write_target_name(target_name));
        }
    }

    return 0;
}
