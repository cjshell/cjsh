/*
  dash_builtins.cpp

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

#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "builtin.h"
#include "dash_signals.h"
#include "dialect_builtins.h"
#include "echo_command.h"
#include "error_out.h"
#include "flags.h"
#include "interpreter.h"
#include "interpreter_error.h"
#include "numeric_utils.h"
#include "parser_utils.h"
#include "readonly_command.h"
#include "shell.h"
#include "shell_env.h"
#include "shell_option.h"
#include "test_command.h"
#include "variable_manager.h"

size_t dash_name_hash(std::string_view name) {
    size_t hash = name.empty() ? 0 : 16U * static_cast<unsigned char>(name.front());
    for (const char ch : name) {
        hash += static_cast<unsigned char>(ch);
    }
    return hash;
}

bool dash_nonnegative_number(std::string_view value, int& number) {
    const size_t last = value.find_last_not_of(" \t\n\r\v\f");
    return last != std::string_view::npos &&
           numeric_utils::parse_int_strict(value.substr(0, last + 1), number) && number >= 0;
}

namespace {

size_t negation_prefix(const std::string* operands, size_t count) {
    // A leading ! negates the whole short test. A second ! can start a comparison.
    size_t prefix = 0;
    if (count == 4 && operands[0] == "!") {
        ++prefix;
    }
    if (count - prefix == 3 && operands[prefix] == "!" &&
        !is_test_binary_operator(operands[prefix + 1])) {
        ++prefix;
    }
    return prefix;
}

int dash_test(Built_ins&, const std::vector<std::string>& args) {
    constexpr TestRules rules{false, "aN", true, negation_prefix};
    return test_command(args, rules);
}

int dash_shift(Built_ins&, const std::vector<std::string>& args) {
    int count = 1;
    if (args.size() > 1 && !dash_nonnegative_number(args[1], count)) {
        print_error({ErrorType::INVALID_ARGUMENT, "shift", "Illegal number: " + args[1], {}});
        return 2;
    }
    if (flags::shift_positional_parameters(static_cast<size_t>(count))) {
        print_error({ErrorType::INVALID_ARGUMENT, "shift", "can't shift that many", {}});
        return 2;
    }
    return 0;
}

int dash_echo(Built_ins&, const std::vector<std::string>& args) {
    const bool omit_newline = args.size() > 1 && args[1] == "-n";
    const size_t first = omit_newline ? 2 : 1;
    std::string out;
    for (size_t i = first; i < args.size(); ++i) {
        if (i > first) {
            out += ' ';
        }
        if (!append_echo_escapes(out, args[i])) {
            return write_echo_output(out);
        }
    }
    if (!omit_newline) {
        out += '\n';
    }
    return write_echo_output(out);
}

int dash_local(Built_ins& state, const std::vector<std::string>& args) {
    auto* interpreter = state.owner_shell()->get_interpreter();
    // The command prefix gives local a temporary scope that ends with the command.
    const bool temporary = command_prefix_invokes_builtin();
    if (!interpreter || (!temporary && !interpreter->in_function_scope())) {
        print_error({ErrorType::RUNTIME_ERROR, "local", "not in a function", {}});
        return 2;
    }
    auto& variables = interpreter->get_variable_manager();
    for (size_t i = 1; i < args.size(); ++i) {
        const auto& operand = args[i];
        if (operand == "-") {
            if (!temporary) {
                variables.save_local_options(false);
            }
            continue;
        }
        const size_t equals = operand.find('=');
        const auto name = operand.substr(0, equals);
        if (!is_valid_identifier(name)) {
            if (equals != std::string::npos) {
                if (temporary) {
                    throw InterpreterError(name + ": bad variable name");
                }
                interpreter->defer_local_error(name + ": bad variable name");
                continue;
            }
            print_error({ErrorType::INVALID_ARGUMENT, "local", name + ": bad variable name", {}});
            return 2;
        }
        if (equals != std::string::npos && readonly_manager_is_declared(name)) {
            print_error({ErrorType::INVALID_ARGUMENT, "local", name + ": is read only", {}});
            return 2;
        }
        if (name == "OPTIND" && equals != std::string::npos) {
            int number = 0;
            if (!dash_nonnegative_number(operand.substr(equals + 1), number)) {
                print_error({ErrorType::INVALID_ARGUMENT,
                             "local",
                             "Illegal number: " + operand.substr(equals + 1),
                             {}});
                return 2;
            }
        }
        if (temporary) {
            continue;
        }
        if (!variables.is_current_local_variable(name)) {
            const bool fresh = !variables.is_local_variable(name) &&
                               !variables.variable_is_set(name) && !variables.is_exported(name) &&
                               !readonly_manager_is_declared(name);
            const auto cursor = flags::positional_getopts();
            if (name == "OPTIND" && equals != std::string::npos) {
                variables.declare_local_unset(name);
            } else {
                variables.declare_local_value(name);
            }
            if (name == "OPTIND") {
                flags::positional_getopts() = cursor;
            }
            if (fresh) {
                auto* owner = state.owner_shell();
                if (owner->get_shell_option(ShellOption::Allexport)) {
                    variables.mark_local_as_exported(name);
                }
                // Removing a new local acts like unset with the options at that point.
                variables.restore_at_scope_exit([owner, name] {
                    if (owner->get_shell_option(ShellOption::Allexport)) {
                        cjsh_env::mark_exported(name);
                    }
                });
            }
            if (const auto value = cjsh_env::TemporaryEnvAssignmentScope::value_for_local(name)) {
                variables.set_local_variable(name, *value);
            }
        }
        if (equals != std::string::npos) {
            variables.set_local_variable(name, operand.substr(equals + 1));
        }
    }
    return 0;
}

// A regular builtin that evaluates shell text restores its locals after it
// handles input errors. The command prefix already owns a scope for its operand.
template <BuiltinHandler Handler>
int scoped_builtin(Built_ins& state, const std::vector<std::string>& args) {
    if (command_prefix_invokes_builtin()) {
        return Handler(state, args);
    }
    auto& interpreter = *state.owner_shell()->get_interpreter();
    using Scope = ShellScriptInterpreter::LocalScope;
    const Scope locals(interpreter, Scope::Kind::Command);
    const int status = Handler(state, args);
    return locals.finish(interpreter.recover_script_error(status));
}

constexpr std::array<BuiltinEntry, 35> kBuiltins = {{
    {".", dash_source, kFlagPosixSpecial | kFlagNoSpecialAbort},
    {"[", dash_test, kFlagLeaf},
    {"alias", dash_alias, kFlagAlias | kFlagTextAssignment},
    {"bg", dash_control_job},
    {"break", dash_loop, kFlagPosixSpecial | kFlagNoSpecialAbort | kFlagFastStandalone},
    {"cd", dash_cd},
    {"chdir", dash_cd},
    {"command", scoped_builtin<dash_command>, kFlagCommandPrefix},
    {"continue", dash_loop, kFlagPosixSpecial | kFlagNoSpecialAbort | kFlagFastStandalone},
    {"echo", dash_echo},
    {"eval", dash_literal, kFlagPosixSpecial | kFlagNoSpecialAbort | kFlagTextAssignment},
    {"exec", dash_literal, kFlagPosixSpecial | kFlagExec},
    {"exit", dash_exit, kFlagPosixSpecial},
    {"export", dash_declare, kFlagPosixSpecial | kFlagDeclaration},
    {"fc", nullptr},
    {"fg", dash_control_job},
    {"getopts", dash_getopts},
    {"hash", scoped_builtin<dash_hash>},
    {"jobs", dash_list_jobs},
    {"kill", dash_kill},
    {"local", dash_local, kFlagPosixSpecial | kFlagDeclaration},
    {"printf", dash_printf, kFlagLeaf},
    {"pwd", dash_pwd},
    {"read", dash_read, kFlagLeaf},
    {"readonly", dash_declare, kFlagPosixSpecial | kFlagDeclaration},
    {"return", dash_return, kFlagPosixSpecial | kFlagNoSpecialAbort | kFlagFastStandalone},
    {"shift", dash_shift, kFlagPosixSpecial},
    {"test", dash_test, kFlagLeaf},
    {"trap", dash_trap, kFlagPosixSpecial | kFlagNoSpecialAbort | kFlagTrap},
    {"type", scoped_builtin<dash_type>},
    {"ulimit", dash_ulimit},
    {"umask", dash_umask},
    {"unalias", dash_unalias},
    {"unset", dash_unset, kFlagPosixSpecial | kFlagUnset},
    {"wait", dash_wait},
}};

}  // namespace

size_t config::parse_dash_optind(std::string_view value, bool restoring) {
    int number = 0;
    if (!dash_nonnegative_number(value, number)) {
        if (restoring) {
            // A different dialect can leave a nonnumeric OPTIND in an outer scope.
            return 1;
        }
        throw InterpreterError("Illegal number: " + std::string(value));
    }
    return number == 0 ? 1 : static_cast<size_t>(number);
}

constexpr BuiltinTable config::dash_builtins{kBuiltins};
