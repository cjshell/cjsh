/*
  declare_command.cpp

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

#include "declare_command.h"
#include <cstdint>
#include <string_view>
#include <system_error>

#include "builtin_help.h"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include "associative_array.h"
#include "dialect_services.h"
#include "error_out.h"
#include "expansion_engine.h"
#include "function_export.h"
#include "interpreter.h"
#include "interpreter_error.h"
#include "parser_utils.h"
#include "readonly_command.h"
#include "set_command.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"

namespace {

enum class AttributeAction : unsigned char {
    NoChange,
    Set,
    Clear,
};

struct DeclareOptions {
    AttributeAction export_action = AttributeAction::NoChange;
    AttributeAction readonly_action = AttributeAction::NoChange;
    AttributeAction array_action = AttributeAction::NoChange;
    AttributeAction associative_action = AttributeAction::NoChange;
    AttributeAction nameref_action = AttributeAction::NoChange;
    AttributeAction float_action = AttributeAction::NoChange;
    AttributeAction exponent_action = AttributeAction::NoChange;
    AttributeAction integer_action = AttributeAction::NoChange;
    AttributeAction lowercase_action = AttributeAction::NoChange;
    AttributeAction uppercase_action = AttributeAction::NoChange;
    AttributeAction capitalize_action = AttributeAction::NoChange;
    AttributeAction unique_action = AttributeAction::NoChange;
    AttributeAction tag = AttributeAction::NoChange;
    AttributeAction hide = AttributeAction::NoChange;
    AttributeAction hide_value = AttributeAction::NoChange;
    AttributeAction left = AttributeAction::NoChange;
    AttributeAction right = AttributeAction::NoChange;
    AttributeAction zeros = AttributeAction::NoChange;
    std::optional<size_t> width;
    std::optional<int> base;
    bool tie = false;
    bool print_mode = false;
    bool names_only = false;
    bool function_mode = false;
    bool function_name_only = false;
    std::optional<bool> global_scope;
    bool inherit = false;
    std::optional<int> float_precision;
};

std::string preferred_command_name(const std::string& command_name) {
    if (config::dialect_policy().variables.typeset_attributes &&
        (command_name == "export" || command_name == "readonly")) {
        return command_name;
    }
    return command_name == "typeset" || command_name == "local" || command_name == "integer" ||
                   command_name == "float"
               ? command_name
               : "declare";
}

bool print_invalid_option(const std::string& command_name, const std::string& option) {
    print_error({ErrorType::INVALID_ARGUMENT, command_name, "invalid option: " + option, {}});
    return false;
}

bool print_invalid_option(const std::string& command_name, char prefix, char option) {
    return print_invalid_option(command_name, std::string(1, prefix) + option);
}

bool apply_option_char(char prefix, char option, const std::string& command_name,
                       DeclareOptions& opts) {
    switch (option) {
        case 'p':
            if (prefix == '+') {
                return print_invalid_option(command_name, prefix, option);
            }
            opts.print_mode = true;
            return true;
        case 'f':
            if (prefix == '+' && !config::dialect_policy().variables.typeset_attributes) {
                return print_invalid_option(command_name, prefix, option);
            }
            opts.function_mode = true;
            if (config::dialect_policy().variables.typeset_attributes) {
                opts.function_name_only = prefix == '+';
            }
            return true;
        case 'F':
            if (config::dialect_policy().variables.typeset_attributes) {
                opts.float_action = (prefix == '-') ? AttributeAction::Set : AttributeAction::Clear;
                return true;
            }
            if (prefix == '+') {
                return print_invalid_option(command_name, prefix, option);
            }
            opts.function_mode = true;
            opts.function_name_only = true;
            return true;
        case 'E':
            if (config::dialect_policy().variables.typeset_attributes) {
                opts.exponent_action =
                    (prefix == '-') ? AttributeAction::Set : AttributeAction::Clear;
                return true;
            }
            return print_invalid_option(command_name, prefix, option);
        case 'g':
            if (prefix == '+' && !config::dialect_policy().variables.typeset_attributes) {
                return print_invalid_option(command_name, prefix, option);
            }
            opts.global_scope = prefix == '-';
            return true;
        case 'I':
            opts.inherit = prefix == '-';
            return true;
        case 'a':
            opts.array_action = (prefix == '-') ? AttributeAction::Set : AttributeAction::Clear;
            return true;
        case 'A':
            opts.associative_action =
                (prefix == '-') ? AttributeAction::Set : AttributeAction::Clear;
            return true;
        case 'n':
            if (config::dialect_policy().variables.typeset_attributes) {
                return print_invalid_option(command_name, prefix, option);
            }
            opts.nameref_action = (prefix == '-') ? AttributeAction::Set : AttributeAction::Clear;
            return true;
        case 'L':
        case 'R':
        case 'Z': {
            if (!config::dialect_policy().variables.typeset_attributes) {
                return print_invalid_option(command_name, prefix, option);
            }
            auto& action = option == 'L' ? opts.left : option == 'R' ? opts.right : opts.zeros;
            action = prefix == '-' ? AttributeAction::Set : AttributeAction::Clear;
            return true;
        }
        case 'x':
            opts.export_action = (prefix == '-') ? AttributeAction::Set : AttributeAction::Clear;
            return true;
        case 'r':
            opts.readonly_action = (prefix == '-') ? AttributeAction::Set : AttributeAction::Clear;
            return true;
        case 'i':
            opts.integer_action = (prefix == '-') ? AttributeAction::Set : AttributeAction::Clear;
            return true;
        case 'l':
            opts.lowercase_action = (prefix == '-') ? AttributeAction::Set : AttributeAction::Clear;

            return true;
        case 'u':
            opts.uppercase_action = (prefix == '-') ? AttributeAction::Set : AttributeAction::Clear;

            return true;
        case 'T':
            if (!config::dialect_policy().variables.typeset_attributes || prefix != '-') {
                return print_invalid_option(command_name, prefix, option);
            }
            opts.tie = true;
            return true;
        case 't':
        case 'h':
        case 'H':
        case 'U':
            if (!config::dialect_policy().variables.typeset_attributes) {
                return print_invalid_option(command_name, prefix, option);
            }
            (option == 'H'   ? opts.hide_value
             : option == 'h' ? opts.hide
             : option == 't' ? opts.tag
                             : opts.unique_action) =
                (prefix == '-') ? AttributeAction::Set : AttributeAction::Clear;
            return true;
        case 'c':
            opts.capitalize_action =
                (prefix == '-') ? AttributeAction::Set : AttributeAction::Clear;

            return true;
        default:
            return print_invalid_option(command_name, prefix, option);
    }
}

bool parse_declare_options(const std::vector<std::string>& args, const std::string& command_name,
                           DeclareOptions& opts, size_t& operand_start) {
    operand_start = 1;

    for (size_t i = 1; i < args.size(); ++i) {
        const std::string& token = args[i];
        if (config::dialect_policy().variables.typeset_attributes && token == "+") {
            opts.names_only = true;
            operand_start = i + 1;
            break;
        }
        if (token == "--") {
            operand_start = i + 1;
            break;
        }

        if (token.rfind("--", 0) == 0) {
            return print_invalid_option(command_name, token);
        }

        if (token.size() <= 1 || (token[0] != '-' && token[0] != '+')) {
            operand_start = i;
            break;
        }

        const char prefix = token[0];
        if (config::dialect_policy().variables.typeset_attributes && prefix == '+' &&
            i + 1 == args.size()) {
            opts.names_only = true;
        }
        for (size_t j = 1; j < token.size(); ++j) {
            const char option = token[j];
            if (config::dialect_policy().variables.typeset_attributes &&
                (option == 'I' || option == 'c' ||
                 (command_name == "integer" &&
                  std::string_view("aAEFTUf").find(option) != std::string_view::npos) ||
                 (command_name == "float" &&
                  std::string_view("aAiTUf").find(option) != std::string_view::npos) ||
                 (command_name == "local" && (option == 'g' || option == 'f')) ||
                 (command_name == "export" && (option == 'g' || option == 'x' || option == 'A')) ||
                 (command_name == "readonly" && option == 'r'))) {
                return print_invalid_option(command_name, prefix, option);
            }
            if (!apply_option_char(opts.names_only ? '-' : prefix, option, command_name, opts)) {
                return false;
            }
            if (prefix != '-' || !config::dialect_policy().variables.typeset_attributes) {
                continue;
            }

            const bool width = option == 'L' || option == 'R' || option == 'Z';
            if (!width && option != 'i' && option != 'F' && option != 'E') {
                continue;
            }
            std::string_view digits;
            const auto rest = std::string_view(token).substr(j + 1);
            if (!rest.empty() && rest.front() >= '0' && rest.front() <= '9') {
                digits = rest;
            } else if (i + 1 < args.size() && !args[i + 1].empty() &&
                       args[i + 1].find_first_not_of("0123456789") == std::string::npos) {
                digits = args[++i];
            }
            if (option == 'F') {
                opts.float_precision.reset();
            }
            if (digits.empty()) {
                continue;
            }
            j = token.size();
            int number = 0;
            const auto [end, error] =
                std::from_chars(digits.data(), digits.data() + digits.size(), number);
            if (error != std::errc{} || end != digits.data() + digits.size() || number < 0) {
                return print_invalid_option(command_name, token);
            }
            if (width) {
                if (static_cast<size_t>(number) > ExpansionEngine::MAX_EXPANSION_SIZE) {
                    return print_invalid_option(command_name, token);
                }
                opts.width = static_cast<size_t>(number);
            } else if (option == 'i') {
                if (number < 2 || number > 36) {
                    return print_invalid_option(command_name, token);
                }
                opts.base = number;
            } else if (number > 999) {
                return print_invalid_option(command_name, token);
            } else if (option != 'E' || opts.float_action != AttributeAction::Set) {
                opts.float_precision = number == 0 ? 10 : number;
            }
        }

        operand_start = i + 1;
    }

    // Two letter case attributes cancel each other, as in Bash.
    const auto sets = [](AttributeAction action) { return action == AttributeAction::Set; };
    if (config::dialect_policy().variables.typeset_attributes) {
        if (sets(opts.right) && (sets(opts.left) || sets(opts.zeros))) {
            opts.left = opts.right = opts.zeros = AttributeAction::NoChange;
            opts.width.reset();
        }
        if (sets(opts.integer_action) && (sets(opts.float_action) || sets(opts.exponent_action))) {
            opts.integer_action = opts.float_action = opts.exponent_action =
                AttributeAction::NoChange;
        } else if (sets(opts.float_action) && sets(opts.exponent_action)) {
            opts.exponent_action = AttributeAction::NoChange;
        }
    }
    if (sets(opts.lowercase_action) + sets(opts.uppercase_action) + sets(opts.capitalize_action) >
        1) {
        const auto action = config::dialect_policy().variables.typeset_attributes
                                ? AttributeAction::NoChange
                                : AttributeAction::Clear;
        opts.lowercase_action = opts.uppercase_action = opts.capitalize_action = action;
    }
    if (opts.array_action == AttributeAction::Set &&
        opts.associative_action == AttributeAction::Set) {
        print_error({ErrorType::INVALID_ARGUMENT,
                     command_name,
                     "cannot combine indexed and associative array attributes",
                     {}});
        return false;
    }
    if (opts.nameref_action == AttributeAction::Set &&
        (opts.array_action == AttributeAction::Set ||
         opts.associative_action == AttributeAction::Set)) {
        print_error({ErrorType::INVALID_ARGUMENT,
                     command_name,
                     "cannot combine nameref and array attributes",
                     {}});
        return false;
    }

    if (!config::dialect_policy().variables.typeset_attributes && opts.function_mode &&
        (opts.array_action == AttributeAction::Set ||
         opts.associative_action == AttributeAction::Set ||
         opts.nameref_action == AttributeAction::Set)) {
        print_error({ErrorType::INVALID_ARGUMENT,
                     command_name,
                     "incompatible option combination for function mode",
                     {"Use -f/-F with optional -r, -x, or -p"}});
        return false;
    }

    return true;
}

bool target_has_index(const std::string& target) {
    size_t left_bracket = target.find('[');
    return left_bracket != std::string::npos && !target.empty() && target.back() == ']';
}

void print_function_attributes(const std::string& name) {
    std::string flags = "f";
    if (readonly_function_manager_is(name)) {
        flags += 'r';
    }
    if (exported_function_manager_is(name)) {
        flags += 'x';
    }
    std::cout << "declare -" << flags << ' ' << name << '\n';
}

int handle_function_mode(const std::vector<std::string>& args, size_t operand_start,
                         const DeclareOptions& opts, const std::string& command_name, Shell* shell,
                         size_t first_assignment) {
    auto* interpreter = shell->get_interpreter();
    const bool zsh = config::dialect_policy().variables.typeset_attributes;
    const auto end = zsh ? std::min(args.size(), first_assignment) : args.size();
    const bool list = operand_start >= end;
    bool success = true;
    std::vector<std::string> function_names;
    if (list) {
        function_names = interpreter->get_function_names();
    } else {
        function_names.assign(args.begin() + static_cast<std::ptrdiff_t>(operand_start),
                              args.begin() + static_cast<std::ptrdiff_t>(end));
    }

    if (list || !zsh) {
        std::sort(function_names.begin(), function_names.end());
    }

    std::vector<std::string> found_names;
    for (const std::string& function_name : function_names) {
        if (!interpreter->has_function(function_name)) {
            if (!opts.function_name_only && !zsh) {
                print_error({ErrorType::INVALID_ARGUMENT,
                             command_name,
                             function_name + ": function not found",
                             {}});
            }
            success = false;
            continue;
        }

        if (zsh) {
            if (opts.tag != AttributeAction::NoChange) {
                if (!list) {
                    interpreter->set_function_trace(function_name,
                                                    opts.tag == AttributeAction::Set);
                    continue;
                }
                if (!interpreter->function_traced(function_name)) {
                    continue;
                }
            }
            if (opts.names_only || opts.function_name_only || opts.tag == AttributeAction::Clear) {
                std::cout << function_name << '\n';
            } else {
                std::cout << interpreter->get_function_definition_text(function_name)
                                 .value_or(function_name)
                          << '\n';
            }
            continue;
        }
        if (opts.readonly_action == AttributeAction::Set) {
            if (operand_start >= args.size()) {
                if (!readonly_function_manager_is(function_name)) {
                    continue;  // -r without a name lists only the readonly functions
                }
            } else {
                readonly_function_manager_set(function_name);
            }
        }
        if (opts.export_action == AttributeAction::Set) {
            if (operand_start >= args.size()) {
                if (!exported_function_manager_is(function_name)) {
                    continue;  // -x without a name lists only the exported functions
                }
            } else {
                if (!exported_function_manager_set(
                        function_name, interpreter->get_function_definition_text(function_name)
                                           .value_or(function_name))) {
                    success = false;
                }
            }
        } else if (opts.export_action == AttributeAction::Clear) {
            if (operand_start >= args.size()) {
                if (exported_function_manager_is(function_name)) {
                    continue;
                }
            } else {
                exported_function_manager_clear(function_name);
            }
        }
        found_names.push_back(function_name);
    }

    if ((operand_start >= args.size() || opts.print_mode || opts.function_name_only ||
         (opts.readonly_action == AttributeAction::NoChange &&
          opts.export_action == AttributeAction::NoChange)) &&
        !found_names.empty()) {
        // Like Bash, -F with a name operand prints only the name.
        const bool names_only =
            opts.function_name_only && !opts.print_mode && operand_start < args.size();
        for (const std::string& name : found_names) {
            if (names_only) {
                std::cout << name;
                if (shell->get_shell_option(ShellOption::Extdebug)) {
                    std::cout << ' ' << interpreter->function_location(name);
                }
                std::cout << '\n';
                continue;
            }
            if (!opts.function_name_only) {
                std::cout << interpreter->get_function_definition_text(name).value_or(name) << '\n';
            }
            const bool has_extra_attrs =
                readonly_function_manager_is(name) || exported_function_manager_is(name);
            if (opts.function_name_only ||
                ((operand_start >= args.size() || opts.print_mode) && has_extra_attrs)) {
                print_function_attributes(name);
            }
        }
    }

    return success ? 0 : 1;
}

std::vector<std::string> collect_printable_variable_names(ShellScriptInterpreter* interpreter) {
    std::vector<std::string> names = interpreter->get_variable_manager().get_variable_names();
    (void)names.erase(
        std::remove_if(names.begin(), names.end(),
                       [](const std::string& name) { return !is_valid_identifier(name); }),
        names.end());
    std::sort(names.begin(), names.end());
    return names;
}

bool variable_matches_print_filter(const std::string& name, const DeclareOptions& opts,
                                   ShellScriptInterpreter* interpreter) {
    if (opts.readonly_action == AttributeAction::Set && !readonly_manager_is(name)) {
        return false;
    }

    const auto& variables = interpreter->get_variable_manager();
    if (opts.export_action == AttributeAction::Set && !variables.is_exported(name)) {
        return false;
    }
    if (opts.nameref_action == AttributeAction::Set && !variables.is_nameref(name)) {
        return false;
    }
    if (opts.array_action == AttributeAction::Set && !variables.is_indexed_array(name)) {
        return false;
    }
    if (opts.associative_action == AttributeAction::Set && !variables.is_associative_array(name)) {
        return false;
    }
    const std::uint16_t var_attrs = variables.get_variable_attributes(name);
    if ((opts.left == AttributeAction::Set && !(var_attrs & VariableManager::AttrLeft)) ||
        (opts.right == AttributeAction::Set && !(var_attrs & VariableManager::AttrRight)) ||
        (opts.zeros == AttributeAction::Set && !(var_attrs & VariableManager::AttrZeros)) ||
        (opts.unique_action == AttributeAction::Set &&
         !(var_attrs & VariableManager::AttrUnique)) ||
        (opts.tag == AttributeAction::Set && !(var_attrs & VariableManager::AttrTag)) ||
        (opts.hide == AttributeAction::Set && !(var_attrs & VariableManager::AttrHide)) ||
        (opts.hide_value == AttributeAction::Set &&
         !(var_attrs & VariableManager::AttrHideValue))) {
        return false;
    }
    if (opts.float_action == AttributeAction::Set &&
        (var_attrs & VariableManager::AttrFloat) == 0) {
        return false;
    }
    if (opts.exponent_action == AttributeAction::Set &&
        (var_attrs & VariableManager::AttrExponent) == 0) {
        return false;
    }
    if (opts.integer_action == AttributeAction::Set &&
        (var_attrs & VariableManager::AttrInteger) == 0) {
        return false;
    }
    if (opts.lowercase_action == AttributeAction::Set &&
        (var_attrs & VariableManager::AttrLowercase) == 0) {
        return false;
    }
    if (opts.uppercase_action == AttributeAction::Set &&
        (var_attrs & VariableManager::AttrUppercase) == 0) {
        return false;
    }
    if (opts.capitalize_action == AttributeAction::Set &&
        (var_attrs & VariableManager::AttrCapitalize) == 0) {
        return false;
    }

    return true;
}

std::string format_typeset_array(const std::vector<std::pair<std::string, std::string>>& entries,
                                 const AssociativeArray* associative) {
    std::string result = "( ";
    const auto quote = cjsh_env::quote_reusable_value;
    for (size_t i = 0; i < entries.size(); ++i) {
        if (i != 0) {
            result += ' ';
        }
        if (associative) {
            result += '[' + quote(entries[i].first) + "]=";
        }
        result += quote(entries[i].second);
    }
    if (!entries.empty() || !associative) {
        result += ' ';
    }
    return result + ')';
}

void print_variable_declaration(const std::string& name, ShellScriptInterpreter* interpreter) {
    const auto* params = config::active_profile().parameters;
    if (params && params->omit_declaration && params->omit_declaration(name) &&
        !interpreter->get_variable_manager().hides_special_parameter(name)) {
        return;
    }
    const bool zsh = config::dialect_policy().variables.typeset_attributes;
    std::string attrs;
    const auto& variables = interpreter->get_variable_manager();
    const bool is_nameref = variables.is_nameref(name);
    const std::uint16_t var_attrs = variables.get_variable_attributes(name);

    const auto* associative = is_nameref ? nullptr : variables.get_associative_array(name);
    const bool is_associative = associative != nullptr;
    const bool is_indexed = !is_nameref && variables.is_indexed_array(name);

    const bool exported = variables.is_exported(name);
    const bool readonly = zsh ? variables.readonly_attribute(name) : readonly_manager_is(name);
    const bool local = zsh && variables.parameter_local(name);
    const bool current = local && variables.is_current_local_variable(name);
    const bool export_command = zsh && exported && !is_associative && !is_indexed && !current;
    const bool export_flag = exported && (!export_command || local);

    if (is_associative) {
        attrs.push_back('A');
    } else if (is_indexed) {
        attrs.push_back('a');
    }
    const auto append_case_attributes = [&] {
        if ((var_attrs & VariableManager::AttrLowercase) != 0) {
            attrs.push_back('l');
        }
        if ((var_attrs & VariableManager::AttrCapitalize) != 0) {
            attrs.push_back('c');
        }
        if ((var_attrs & VariableManager::AttrUppercase) != 0) {
            attrs.push_back('u');
        }
    };
    if ((var_attrs & VariableManager::AttrFloat) != 0) {
        attrs.push_back('F');
    }
    if ((var_attrs & VariableManager::AttrExponent) != 0) {
        attrs.push_back('E');
    }
    const auto format = variables.display_state(name);
    if ((var_attrs & VariableManager::AttrInteger) != 0) {
        attrs.push_back('i');
        if ((config::is_terminal_dimension(name) || config::is_identity_parameter(name)) &&
            !variables.hides_special_parameter(name)) {
            attrs += "10";
        } else if (zsh && format.base) {
            attrs += std::to_string(format.base);
        }
    }
    if (zsh) {
        const auto separate = [&] {
            if (!attrs.empty() && attrs.back() >= '0' && attrs.back() <= '9') {
                attrs += " -";
            }
        };
        for (auto [flag, letter] :
             {std::pair{VariableManager::AttrLeft, 'L'}, std::pair{VariableManager::AttrRight, 'R'},
              std::pair{VariableManager::AttrZeros, 'Z'}}) {
            if (var_attrs & flag) {
                separate();
                attrs.push_back(letter);
                if (format.width) {
                    attrs += std::to_string(format.width);
                }
            }
        }
        if ((var_attrs & (VariableManager::AttrLowercase | VariableManager::AttrUppercase |
                          VariableManager::AttrCapitalize | VariableManager::AttrUnique |
                          VariableManager::AttrTag)) ||
            readonly || variables.parameter_tie(name) || export_flag) {
            separate();
        }
        append_case_attributes();
    }
    if (is_nameref) {
        attrs.push_back('n');
    }
    if (readonly) {
        attrs.push_back('r');
    }
    if (zsh && (var_attrs & VariableManager::AttrTag)) {
        attrs.push_back('t');
    }
    if (export_flag) {
        attrs.push_back('x');
    }
    if (!zsh) {
        append_case_attributes();
    }
    if (zsh && (var_attrs & VariableManager::AttrUnique) != 0) {
        attrs.push_back('U');
    }

    if (zsh) {
        std::cout << (export_command ? "export" : "typeset");
        const auto tie = variables.parameter_tie(name);
        if (tie) {
            attrs.push_back('T');
        }
        if (!export_command && variables.in_function_scope() && !current) {
            std::cout << " -g";
        }
        if (!attrs.empty()) {
            std::cout << " -" << attrs;
        }
        if ((var_attrs & VariableManager::AttrHideValue) != 0) {
            if (tie) {
                std::cout << ' ' << tie->scalar << ' ' << tie->array;
            } else {
                std::cout << ' ' << name;
            }
            std::cout << '\n';
            return;
        }
        if (tie) {
            std::cout << ' ' << tie->scalar << ' ' << tie->array << '='
                      << format_typeset_array(variables.get_array_entries(tie->array), nullptr);
            if (tie->separator != ':') {
                std::cout << ' ' << cjsh_env::quote_reusable_value(std::string(1, tie->separator));
            }
            std::cout << '\n';
            return;
        }
    } else {
        std::cout << "declare -" << (attrs.empty() ? "-" : attrs);
    }

    std::string value;
    bool has_value = false;
    if (is_nameref) {
        value = variables.get_nameref_target(name);
        has_value = !value.empty();
    } else if (is_associative || is_indexed) {
        const auto entries = variables.get_array_entries(name);
        std::cout << ' ' << name;
        if (zsh) {
            std::cout << '=' << format_typeset_array(entries, associative);
        } else if (!entries.empty() || (var_attrs & VariableManager::AttrUnassigned) == 0) {
            std::cout << '=' << cjsh_env::format_array_assignment(entries, is_associative);
        }
        std::cout << '\n';
        return;
    } else if (variables.variable_is_set(name)) {
        value = variables.get_declared_value(name);
        has_value = true;
    } else if (!interpreter->is_local_variable(name)) {
        if (const char* env_val = std::getenv(name.c_str()); env_val != nullptr) {
            value = env_val;
            has_value = true;
        }
    }

    {
        std::cout << ' ';
    }
    std::cout << name;
    if (has_value || zsh) {
        const auto quote = zsh ? cjsh_env::quote_reusable_value : cjsh_env::quote_declared_value;
        std::cout << '=' << quote(value);
    }
    std::cout << '\n';
}

void print_zsh_attributes(const std::string& name, const VariableManager& variables) {
    const auto type = variables.parameter_type(name);
    size_t start = 0;
    while (start < type.size()) {
        const auto end = type.find('-', start);
        const auto attr = type.substr(start, end - start);
        if (attr == "tied") {
            const auto tie = variables.parameter_tie(name);
            if (tie) {
                std::cout << "tied " << (name == tie->scalar ? tie->array : tie->scalar) << ' ';
            }
        } else if (attr == "upper" || attr == "lower") {
            std::cout << attr << "case ";
        } else if (attr != "scalar" && attr != "export" && attr != "hideval") {
            std::cout << attr << ' ';
        }
        if (end == std::string::npos) {
            break;
        }
        start = end + 1;
    }
}

int handle_print_mode(const std::vector<std::string>& args, size_t operand_start,
                      const DeclareOptions& opts, const std::string& command_name,
                      ShellScriptInterpreter* interpreter) {
    const bool local_only = command_name == "local" &&
                            (!config::dialect_policy().variables.typeset_attributes ||
                             (interpreter->in_function_scope() && operand_start >= args.size()));
    std::vector<std::string> all_names =
        local_only ? interpreter->get_variable_manager().get_current_local_names()
                   : collect_printable_variable_names(interpreter);
    std::unordered_set<std::string> all_name_set(all_names.begin(), all_names.end());
    const auto& variables = interpreter->get_variable_manager();

    bool success = true;

    if (operand_start >= args.size()) {
        for (const std::string& name : all_names) {
            // Like Bash, local lists each local variable with any attributes.
            if (!local_only && !variable_matches_print_filter(name, opts, interpreter)) {
                continue;
            }
            if (!config::dialect_policy().variables.typeset_attributes || opts.print_mode) {
                print_variable_declaration(name, interpreter);
                continue;
            }
            if (args.size() == 1 || (args.size() == 2 && args[1] == "+")) {
                print_zsh_attributes(name, variables);
            }
            if (opts.names_only) {
                std::cout << name << '\n';
            } else {
                print_zsh_value(name, variables);
            }
        }
        return 0;
    }

    for (size_t i = operand_start; i < args.size(); ++i) {
        const auto& operand = args[i];
        const auto name = config::dialect_policy().variables.typeset_attributes
                              ? operand.substr(0, operand.find('='))
                              : operand;
        if (!is_valid_identifier(name)) {
            print_error(
                {ErrorType::INVALID_ARGUMENT, command_name, "invalid variable name: " + name, {}});
            success = false;
            continue;
        }

        // Like Bash, -g does not change which variables -p prints.
        const bool exists =
            all_name_set.find(name) != all_name_set.end() ||
            (!local_only &&
             (variables.variable_is_set(name) || variables.is_declared_unset(name, false) ||
              variables.is_indexed_array(name) || variables.is_associative_array(name) ||
              std::getenv(name.c_str()) != nullptr));
        if (!exists) {
            if (config::active_profile().prompt_peer &&
                !VariableManager::prompt_peer(name).empty()) {
                continue;
            }
            print_error({ErrorType::INVALID_ARGUMENT, command_name, name + ": not found", {}});
            success = false;
            continue;
        }

        // Like Bash, a name operand prints with any attributes.
        print_variable_declaration(name, interpreter);
    }

    return success ? 0 : 1;
}

void apply_export_attribute(const std::string& name, AttributeAction action, bool local_scope,
                            ShellScriptInterpreter* interpreter) {
    if (action == AttributeAction::NoChange) {
        return;
    }

    auto& variables = interpreter->get_variable_manager();
    if (action == AttributeAction::Clear) {
        variables.clear_export(name, !local_scope);
        return;
    }
    if (local_scope) {
        interpreter->mark_local_as_exported(name);
    } else if (config::dialect_policy().variables.export_shadowed_globals &&
               variables.is_local_variable(name)) {
        variables.export_shadowed_global(name);
        return;
    } else {
        cjsh_env::mark_exported(name);
    }
    // The environment gets the name that a reference holds, as in Bash.
    if (variables.is_nameref(name)) {
        const std::string target = variables.get_nameref_target(name);
        (void)cjsh_env::set_process_env(name.c_str(), target.c_str(), 1);
        return;
    }
    // An exported array stays out of the environment, as in Bash.
    if (variables.is_indexed_array(name) || variables.is_associative_array(name)) {
        return;
    }
    if (const auto value = variables.get_variable_if_set(name)) {
        if (!local_scope) {
            cjsh_env::env_vars()[name] = config::dialect_policy().variables.typeset_attributes
                                             ? variables.get_declared_value(name)
                                             : *value;
        }
        (void)cjsh_env::set_process_env(name.c_str(), variables.export_value(name).c_str(), 1);
    }
}

int declare_tied_parameters(const std::vector<std::string>& args, size_t start,
                            const DeclareOptions& opts, const std::string& command,
                            ShellScriptInterpreter* interpreter, const DeclarationArrays& arrays) {
    auto& variables = interpreter->get_variable_manager();
    const auto fail = [&](const std::string& message) {
        print_error({ErrorType::INVALID_ARGUMENT, command, message, {}});
        return 1;
    };
    if (args.size() - start < 2 || args.size() - start > 3) {
        return fail("expected two parameter names and an optional separator");
    }
    const auto scalar = parse_assignment_operand(args[start], command);
    const auto array = parse_assignment_operand(args[start + 1], command);
    if (!is_valid_identifier(scalar.name) || !is_valid_identifier(array.name) ||
        scalar.name == array.name) {
        return fail("invalid tied parameter names");
    }
    const auto initializer = arrays.find(start + 1);
    if (array.has_assignment && initializer == arrays.end()) {
        return fail(array.name + ": expected an array");
    }
    if (scalar.has_assignment && array.has_assignment) {
        throw InterpreterError(command + ": only one tied parameter can have a value",
                               InterpreterError::Kind::InputAbort);
    }
    if (!variables.writable(scalar.name) || !variables.writable(array.name)) {
        return 1;
    }
    const bool local = interpreter->in_function_scope() && !opts.global_scope.value_or(false);
    const char separator = args.size() - start == 3 ? args.back()[0] : ':';
    if (initializer != arrays.end()) {
        if (local && !variables.is_current_local_variable(array.name)) {
            variables.declare_local(array.name, false);
        }
        if (!variables.declare_array_attribute(array.name, false, local, !local) ||
            !variables.assign_array_literal(array.name, initializer->second, false, !local)) {
            return fail(array.name + ": array declaration failed");
        }
    }
    const auto initial =
        scalar.has_assignment ? std::optional<std::string>{scalar.value} : std::nullopt;
    if (!variables.tie_parameters(scalar.name, array.name, separator, local, initial,
                                  array.has_assignment)) {
        return fail("parameter already has a different tie");
    }
    for (const auto [action, attribute] :
         {std::pair{opts.unique_action, VariableManager::AttrUnique},
          std::pair{opts.tag, VariableManager::AttrTag},
          std::pair{opts.hide, VariableManager::AttrHide},
          std::pair{opts.hide_value, VariableManager::AttrHideValue}}) {
        if (action != AttributeAction::NoChange) {
            for (const auto* name : {&scalar.name, &array.name}) {
                variables.set_variable_attribute(*name, attribute, action == AttributeAction::Set,
                                                 local, !local);
            }
        }
    }
    apply_export_attribute(scalar.name, opts.export_action, local, interpreter);
    if (opts.readonly_action == AttributeAction::Set) {
        variables.mark_readonly(scalar.name);
        variables.mark_readonly(array.name);
    }
    return 0;
}

bool assign_value_for_scope(VariableManager& variable_manager, bool force_global,
                            const std::string& target, const std::string& value, bool append) {
    return force_global ? variable_manager.assign_global_variable(target, value, append)
                        : variable_manager.assign_variable(target, value, append);
}

}  // namespace

void print_zsh_value(const std::string& name, const VariableManager& variables,
                     bool explicit_name) {
    if (!explicit_name &&
        (variables.get_variable_attributes(name) & VariableManager::AttrHideValue)) {
        std::cout << name << '\n';
        return;
    }
    std::cout << name << '=';
    const auto* associative = variables.get_associative_array(name);
    if (associative || variables.is_indexed_array(name)) {
        std::cout << format_typeset_array(variables.get_array_entries(name), associative);
    } else {
        std::cout << cjsh_env::quote_reusable_value(variables.get_declared_value(name));
    }
    std::cout << '\n';
}

int declare_command(const std::vector<std::string>& args, Shell* shell,
                    const DeclarationArrays& arrays, size_t first_assignment) {
    const std::string command_name =
        args.empty() ? std::string("declare") : preferred_command_name(args[0]);

    if (config::is_posix_mode() && command_name != "local") {
        print_error({ErrorType::INVALID_ARGUMENT,
                     command_name,
                     "'" + command_name + "' is disabled in POSIX mode",
                     {"Use assignment, 'export', and 'readonly' instead"}});
        return 1;
    }

    if (builtin_handle_help(
            args,
            {"Usage: " + command_name + " [-aAcFfgIilnprxu] [NAME[=VALUE] ...]",
             "Set variable attributes and values.", "-a declare indexed arrays.",
             "-A declare associative arrays.", "-i treat values as integers.",
             "-l convert values to lowercase on assignment.",
             "-u convert values to uppercase on assignment.", "-c capitalize values on assignment.",
             "-I inherit the value and attributes of the previous scope.",
             "-n make names references to variables.", "-f/-F operate on shell functions.",
             "-g force global scope inside functions.", "-p print declarations.",
             "-r mark names readonly.", "-x mark names exported.",
             "+x remove export attribute."})) {
        return 0;
    }

    const bool without_filter = std::all_of(args.begin() + 1, args.end(),
                                            [](const std::string& arg) { return arg == "-g"; });
    if (without_filter && command_name != "local" &&
        config::dialect_policy().builtin.print_all_declarations) {
        return set_command({"set"}, shell);
    }

    auto* interpreter = shell->get_interpreter();

    DeclareOptions opts;
    if (command_name == "export") {
        opts.global_scope = true;
        opts.export_action = AttributeAction::Set;
    } else if (command_name == "readonly") {
        opts.readonly_action = AttributeAction::Set;
    }
    if (command_name == "integer" || command_name == "float") {
        (command_name == "integer" ? opts.integer_action : opts.exponent_action) =
            AttributeAction::Set;
    }
    size_t operand_start = 1;
    if (!parse_declare_options(args, command_name, opts, operand_start)) {
        return config::dialect_policy().variables.typeset_attributes ? 1 : 2;
    }

    if (opts.function_mode) {
        return handle_function_mode(args, operand_start, opts, command_name, shell,
                                    first_assignment);
    }

    if (config::dialect_policy().variables.typeset_attributes && !opts.global_scope.has_value() &&
        command_name != "local" && opts.export_action != AttributeAction::NoChange &&
        shell->get_shell_option(ShellOption::GlobalExport)) {
        opts.global_scope = true;
    }
    if (opts.tie && !opts.print_mode && operand_start < args.size()) {
        return declare_tied_parameters(args, operand_start, opts, command_name, interpreter,
                                       arrays);
    }

    if (operand_start >= args.size()) {
        cjsh_env::TemporaryEnvAssignmentScope::end_own();
    }
    if (opts.print_mode) {
        return handle_print_mode(args, operand_start, opts, command_name, interpreter);
    }

    if (operand_start >= args.size()) {
        return handle_print_mode(args, operand_start, opts, command_name, interpreter);
    }

    const bool in_function_scope = interpreter->in_function_scope();
    const bool global = opts.global_scope.value_or(false);

    bool all_successful = true;
    auto& variable_manager = interpreter->get_variable_manager();

    for (size_t i = operand_start; i < args.size(); ++i) {
        if (command_name == "local" && args[i] == "-" &&
            config::dialect_policy().builtin.local_option_snapshot) {
            variable_manager.save_local_options(true);
            continue;
        }
        auto operand = parse_assignment_operand(args[i], command_name);
        bool append = false;
        std::string normalized_target = normalize_assignment_target(operand.name, append);
        std::string base_name = assignment_target_base_name(normalized_target);
        // Zsh -g reuses the nearest binding, even when a caller owns it.
        const bool reuse_local = config::dialect_policy().variables.typeset_attributes && global &&
                                 variable_manager.is_local_variable(base_name);
        const bool force_global_scope = in_function_scope && global && !reuse_local;
        const bool local_scope = in_function_scope && !force_global_scope;
        if (opts.nameref_action == AttributeAction::NoChange &&
            config::dialect_policy().variables.namerefs) {
            // As in Bash, a declaration without -n changes the target of a name reference.
            const std::string resolved =
                variable_manager.declaration_target(normalized_target, force_global_scope);
            const bool element = normalized_target != base_name;
            const bool makes_array =
                arrays.count(i) == 0 && !local_scope && !readonly_manager_is(base_name) &&
                ((element && operand.has_assignment) || opts.array_action == AttributeAction::Set ||
                 opts.associative_action == AttributeAction::Set) &&
                !config::dialect_policy().variables.typeset_attributes &&
                variable_manager.is_empty_nameref(assignment_target_base_name(resolved),
                                                  force_global_scope);
            if (makes_array && operand.has_assignment && !force_global_scope) {
                // The array must stay after the prefix of this declaration.
                cjsh_env::TemporaryEnvAssignmentScope::end_own(base_name);
            }
            if (makes_array) {
                // No reference leads to a variable, so the first name becomes the array.
                variable_manager.replace_nameref_with_array(base_name, force_global_scope,
                                                            !element);
            } else {
                normalized_target = resolved;
                base_name = assignment_target_base_name(normalized_target);
            }
        }
        if (operand.has_assignment && arrays.count(i) == 0 &&
            opts.nameref_action == AttributeAction::NoChange &&
            config::dialect_policy().variables.namerefs &&
            // -a and -A replace the reference, so the value is an element.
            (local_scope || (opts.array_action != AttributeAction::Set &&
                             opts.associative_action != AttributeAction::Set)) &&
            !variable_manager.accepts_first_target(
                normalized_target, operand.value, force_global_scope,
                opts.integer_action == AttributeAction::Set || (append && operand.value.empty()))) {
            print_error({ErrorType::INVALID_ARGUMENT,
                         command_name,
                         "invalid assignment target: " + normalized_target,
                         {}});
            all_successful = false;
            continue;
        }
        if (operand.has_assignment && local_scope && arrays.count(i) == 0 &&
            opts.nameref_action == AttributeAction::NoChange &&
            opts.array_action != AttributeAction::Set &&
            opts.associative_action != AttributeAction::Set && normalized_target == base_name &&
            variable_manager.is_current_local_variable(base_name) &&
            variable_manager.is_circular_nameref(base_name)) {
            // A local declaration does not change the global variable that the cycle selects.
            print_error({ErrorType::INVALID_ARGUMENT,
                         command_name,
                         "invalid assignment target: " + normalized_target,
                         {}});
            all_successful = false;
            continue;
        }
        using Kind = DialectModules::Parameter;
        const auto special = (config::active_profile().modules != nullptr) && !local_scope &&
                                     !variable_manager.has_parameter_binding(base_name)
                                 ? shell->dialect_modules().parameter(base_name, false)
                                 : Kind::None;
        const auto fail = [&](const std::string& message) {
            print_error({ErrorType::INVALID_ARGUMENT, command_name, message, {}});
            all_successful = false;
        };

        if (!is_valid_identifier(base_name) ||
            (normalized_target.size() > base_name.size() && normalized_target.back() != ']') ||
            (config::is_posix_mode() && normalized_target != base_name) ||
            (append && config::is_posix_mode() &&
             (!operand.has_assignment || !config::active_profile().grammar.append_assignment))) {
            fail("invalid variable name: " + operand.name);
            continue;
        }

        if (!in_function_scope && !config::dialect_policy().variables.typeset_attributes &&
            operand.has_assignment && opts.associative_action != AttributeAction::Set &&
            (opts.array_action == AttributeAction::Set || target_has_index(normalized_target)) &&
            cjsh_env::TemporaryEnvAssignmentScope::own_hides(base_name)) {
            // As in Bash, an indexed array value changes the variable behind the prefix of the
            // declaration.
            cjsh_env::TemporaryEnvAssignmentScope::end_own(base_name);
        }
        if (local_scope && !config::dialect_policy().variables.typeset_attributes &&
            operand.has_assignment && arrays.count(i) == 0 && normalized_target == base_name &&
            opts.array_action != AttributeAction::Set &&
            opts.associative_action != AttributeAction::Set &&
            opts.nameref_action != AttributeAction::Set &&
            cjsh_env::TemporaryEnvAssignmentScope::own_hides_local_array(base_name)) {
            // Bash drops the elements of the array. Store the value in the array instead.
            cjsh_env::TemporaryEnvAssignmentScope::end_own(base_name);
        }
        const bool had_existing_value =
            special == Kind::Autoload || variable_manager.variable_is_set(base_name);
        const bool was_current_local = variable_manager.is_current_local_variable(base_name);

        const auto literal = arrays.find(i);
        const bool has_array = literal != arrays.end();
        std::optional<cjsh_env::TemporaryEnvAssignmentScope::HiddenGlobal> hidden_global;
        if (global && !config::dialect_policy().variables.typeset_attributes &&
            cjsh_env::TemporaryEnvAssignmentScope::HiddenGlobal::any_prefix()) {
            hidden_global.emplace(base_name);
        }
        std::vector<VariableManager::ArrayElement> visible_elements;
        const bool array_text =
            operand.value.size() > 1 && operand.value.front() == '(' && operand.value.back() == ')';
        const bool changes_hidden = hidden_global && hidden_global->exists();
        if (changes_hidden) {
            const bool integer =
                opts.integer_action == AttributeAction::Set ||
                (opts.integer_action == AttributeAction::NoChange && hidden_global->is_integer());
            const bool map =
                opts.associative_action == AttributeAction::Set ||
                (opts.array_action != AttributeAction::Set && hidden_global->is_associative());
            // The expressions read the visible variables, such as the prefix value.
            if (array_text &&
                (opts.array_action == AttributeAction::Set ||
                 opts.associative_action == AttributeAction::Set || hidden_global->is_array())) {
                visible_elements = interpreter->expand_array_text(operand.value, base_name, map);
                VariableManager::evaluate_elements(visible_elements, integer, !map);
            } else if (integer && !operand.value.empty()) {
                operand.value = std::to_string(VariableManager::evaluate_integer(operand.value));
            }
            if (target_has_index(normalized_target) && normalized_target.back() == ']') {
                std::string index = normalized_target.substr(
                    base_name.size() + 1, normalized_target.size() - base_name.size() - 2);
                if (!map) {
                    std::vector<VariableManager::ArrayElement> target{{{}, index}};
                    VariableManager::evaluate_elements(target, false, true);
                    index = *target.front().key;
                } else if (index.find_first_of("$`") != std::string::npos) {
                    index =
                        cjsh_env::quote_shell_value(interpreter->expand_subscript(index, false));
                }
                normalized_target = base_name;
                normalized_target.append(1, '[').append(index).append(1, ']');
            }
            hidden_global->show();
            // The prefix hid a reference without a target, so check the value now.
            if (operand.has_assignment && !has_array &&
                opts.nameref_action == AttributeAction::NoChange &&
                opts.array_action != AttributeAction::Set &&
                opts.associative_action != AttributeAction::Set &&
                variable_manager.is_empty_nameref(base_name, true) &&
                !variable_manager.accepts_first_target(
                    normalized_target, operand.value, true,
                    opts.integer_action == AttributeAction::Set ||
                        (append && operand.value.empty()))) {
                fail("invalid assignment target: " + normalized_target);
                continue;
            }
            const bool element = target_has_index(normalized_target);
            if (operand.has_assignment &&
                (element || opts.array_action == AttributeAction::Set ||
                 opts.associative_action == AttributeAction::Set) &&
                variable_manager.is_empty_nameref(base_name, true)) {
                variable_manager.replace_nameref_with_array(base_name, true, !element);
            }
        }
        std::optional<VariableManager::GlobalReadonly> global_readonly;
        if (force_global_scope && !changes_hidden) {
            global_readonly.emplace(variable_manager, base_name);
        }
        const bool keeps_type = !local_scope || reuse_local || was_current_local;
        const bool associative = opts.associative_action == AttributeAction::Set ||
                                 (has_array && opts.array_action != AttributeAction::Set &&
                                  keeps_type && variable_manager.is_associative_array(base_name));
        // Like Bash, name[index] declares the array. An assignment keeps a global value and
        // an associative array.
        const bool indexed = opts.array_action == AttributeAction::Set ||
                             (has_array && !associative) ||
                             (target_has_index(normalized_target) &&
                              (!operand.has_assignment ||
                               (local_scope && !variable_manager.is_associative_array(base_name))));

        const bool sets_numeric = opts.integer_action == AttributeAction::Set ||
                                  opts.float_action == AttributeAction::Set ||
                                  opts.exponent_action == AttributeAction::Set;

        if (special != Kind::None) {
            const bool is_map =
                special == Kind::Association || special == Kind::ReadonlyAssociation;
            const bool is_array = special == Kind::Array || special == Kind::ReadonlyArray;
            if ((associative && !is_map) || (indexed && !is_array) || sets_numeric) {
                throw InterpreterError(
                    base_name + ": cannot change the type of a special parameter",
                    InterpreterError::Kind::Parameter);
            }
            if (!operand.has_assignment && (associative || indexed)) {
                continue;
            }
        }
        if (has_array && sets_numeric) {
            throw InterpreterError(base_name + ": inconsistent type for assignment",
                                   InterpreterError::Kind::InputAbort);
        }
        if (config::dialect_policy().variables.typeset_attributes && operand.has_assignment &&
            !has_array &&
            (associative || opts.array_action == AttributeAction::Set ||
             (keeps_type && !sets_numeric && !target_has_index(normalized_target) &&
              (variable_manager.is_indexed_array(base_name) ||
               variable_manager.is_associative_array(base_name))))) {
            throw InterpreterError(operand.name + ": inconsistent type for assignment",
                                   InterpreterError::Kind::InputAbort);
        }
        const bool creates_local = local_scope && !reuse_local && !was_current_local;
        std::optional<VariableManager::CallerReadonly> caller_readonly;
        if (creates_local) {
            caller_readonly.emplace(variable_manager, base_name);
        }
        const bool hide_special =
            creates_local && config::dialect_policy().variables.typeset_attributes &&
            (opts.hide == AttributeAction::Set ||
             (opts.hide == AttributeAction::NoChange &&
              (variable_manager.get_variable_attributes(base_name) & VariableManager::AttrHide)));
        if (config::is_terminal_dimension(base_name) && !hide_special &&
            !variable_manager.hides_special_parameter(base_name) &&
            (associative || indexed || opts.integer_action == AttributeAction::Clear ||
             opts.float_action == AttributeAction::Set ||
             opts.exponent_action == AttributeAction::Set)) {
            throw InterpreterError(base_name + ": cannot change the type of a special parameter",
                                   InterpreterError::Kind::Parameter);
        }

        struct RestoreReadonly {
            const std::string* name = nullptr;
            ~RestoreReadonly() {
                if (name) {
                    readonly_manager_set(*name);
                }
            }
        } restore;
        if (config::dialect_policy().variables.typeset_attributes &&
            readonly_manager_is_declared(base_name)) {
            // A new local hides the readonly attribute. A type conversion keeps it.
            const auto previous = variable_manager.get_variable_attributes(base_name);
            const bool new_type =
                (associative && !variable_manager.is_associative_array(base_name)) ||
                (indexed && !variable_manager.is_indexed_array(base_name)) ||
                (opts.integer_action == AttributeAction::Set &&
                 !(previous & VariableManager::AttrInteger)) ||
                (opts.float_action == AttributeAction::Set &&
                 !(previous & VariableManager::AttrFloat)) ||
                (opts.exponent_action == AttributeAction::Set &&
                 !(previous & VariableManager::AttrExponent));
            if (creates_local) {
                variable_manager.shadow_readonly(base_name);
            } else if (opts.readonly_action == AttributeAction::Clear) {
                readonly_manager_clear(base_name);
            } else if (new_type) {
                restore.name = &base_name;
                readonly_manager_clear(base_name);
            } else if (operand.has_assignment) {
                throw InterpreterError(base_name + ": readonly variable",
                                       InterpreterError::Kind::InputAbort);
            }
        } else if (readonly_manager_is_declared(base_name) &&
                   (operand.has_assignment || local_scope || associative || indexed ||
                    opts.readonly_action == AttributeAction::Clear ||
                    opts.nameref_action == AttributeAction::Set ||
                    opts.integer_action != AttributeAction::NoChange ||
                    opts.lowercase_action != AttributeAction::NoChange ||
                    opts.uppercase_action != AttributeAction::NoChange ||
                    opts.capitalize_action != AttributeAction::NoChange)) {
            fail(base_name + ": readonly variable");
            continue;
        }

        const bool implicit_partner = (config::active_profile().parameter_tie != nullptr) &&
                                      was_current_local &&
                                      !variable_manager.parameter_local(base_name);
        if (creates_local && opts.nameref_action != AttributeAction::Set) {
            const auto prefix_value = cjsh_env::TemporaryEnvAssignmentScope::value_for_local(
                base_name, associative || indexed);
            if (hide_special) {
                variable_manager.declare_local_unset(base_name, true);
                variable_manager.set_variable_attribute(base_name, VariableManager::AttrOrdinary,
                                                        true, true, false);
            } else {
                variable_manager.declare_local(base_name, opts.inherit);
            }
            if (caller_readonly->hidden() && (opts.inherit || VariableManager::inherits_locals())) {
                // As in Bash, the local also inherits the readonly attribute.
                variable_manager.mark_readonly(base_name);
                if (operand.has_assignment) {
                    fail(base_name + ": readonly variable");
                    continue;
                }
            }
            if (prefix_value) {
                variable_manager.set_local_variable(base_name, *prefix_value);
            }
        }
        const auto is_array = [&] {
            return force_global_scope ? variable_manager.is_global_indexed_array(base_name) ||
                                            variable_manager.is_global_associative_array(base_name)
                                      : variable_manager.is_indexed_array(base_name) ||
                                            variable_manager.is_associative_array(base_name);
        };
        if ((opts.array_action == AttributeAction::Clear ||
             opts.associative_action == AttributeAction::Clear) &&
            is_array()) {
            fail(base_name + ": cannot destroy array variables in this way");
            continue;
        }

        if (opts.nameref_action == AttributeAction::Clear &&
            !variable_manager.clear_nameref_attribute(base_name, force_global_scope)) {
            fail("invalid assignment target: " + operand.name);
            continue;
        }
        const bool new_association =
            has_array && associative && !variable_manager.is_associative_array(base_name);
        // Zsh discards the old attributes when a declaration changes the array type.
        if (opts.nameref_action != AttributeAction::Set && (associative || indexed) &&
            !variable_manager.declare_array_attribute(base_name, associative, local_scope,
                                                      force_global_scope)) {
            fail(base_name + ": cannot convert " +
                 (associative ? "indexed to associative" : "associative to indexed") + " array");
            continue;
        }

        const auto previous_attrs = variable_manager.get_variable_attributes(base_name);
        const bool integer = opts.integer_action == AttributeAction::Set ||
                             (opts.integer_action == AttributeAction::NoChange &&
                              (previous_attrs & VariableManager::AttrInteger));
        std::optional<std::string> as_text;
        if (config::dialect_policy().variables.typeset_attributes && !operand.has_assignment &&
            opts.integer_action == AttributeAction::Clear &&
            (previous_attrs & VariableManager::AttrInteger)) {
            as_text = variable_manager.export_value(base_name);
        }
        const bool floating =
            (previous_attrs & (VariableManager::AttrFloat | VariableManager::AttrExponent)) != 0;
        const bool new_numeric =
            sets_numeric && (opts.integer_action == AttributeAction::Set
                                 ? !(previous_attrs & VariableManager::AttrInteger)
                                 : !floating);
        const bool clears_number = (opts.integer_action == AttributeAction::Clear &&
                                    (previous_attrs & VariableManager::AttrInteger)) ||
                                   (opts.float_action == AttributeAction::Clear &&
                                    (previous_attrs & VariableManager::AttrFloat)) ||
                                   (opts.exponent_action == AttributeAction::Clear &&
                                    (previous_attrs & VariableManager::AttrExponent));
        if (config::dialect_policy().variables.typeset_attributes &&
            (new_numeric || (clears_number && !sets_numeric))) {
            variable_manager.change_scalar_type(base_name);
        }
        const auto upper = config::dialect_policy().variables.typeset_attributes && integer
                               ? AttributeAction::Clear
                               : opts.uppercase_action;
        const auto set_attributes = [&] {
            for (const auto [action, attribute] :
                 {std::pair{opts.integer_action, VariableManager::AttrInteger},
                  std::pair{opts.float_action, VariableManager::AttrFloat},
                  std::pair{opts.exponent_action, VariableManager::AttrExponent},
                  std::pair{opts.lowercase_action, VariableManager::AttrLowercase},
                  std::pair{upper, VariableManager::AttrUppercase},
                  std::pair{opts.left, VariableManager::AttrLeft},
                  std::pair{opts.right, VariableManager::AttrRight},
                  std::pair{opts.zeros, VariableManager::AttrZeros},
                  std::pair{opts.capitalize_action, VariableManager::AttrCapitalize},
                  std::pair{opts.unique_action, VariableManager::AttrUnique},
                  std::pair{opts.tag, VariableManager::AttrTag},
                  std::pair{opts.hide, VariableManager::AttrHide},
                  std::pair{opts.hide_value, VariableManager::AttrHideValue}}) {
                if (action != AttributeAction::NoChange) {
                    variable_manager.set_variable_attribute(base_name, attribute,
                                                            action == AttributeAction::Set,
                                                            local_scope, force_global_scope);
                }
            }
        };
        if (opts.nameref_action != AttributeAction::Set) {
            set_attributes();
        }

        if (implicit_partner && !reuse_local) {
            variable_manager.declare_special_parameter(base_name);
        }
        if (opts.width || opts.base) {
            variable_manager.set_display_format(base_name, local_scope && !force_global_scope,
                                                opts.width, opts.base);
        }
        if (opts.float_precision) {
            variable_manager.set_float_precision(base_name, *opts.float_precision, local_scope,
                                                 force_global_scope);
        }

        if (!local_scope && !changes_hidden &&
            (opts.export_action == AttributeAction::Set ||
             opts.readonly_action == AttributeAction::Set)) {
            using Prefix = cjsh_env::TemporaryEnvAssignmentScope;
            const bool make_readonly = opts.readonly_action == AttributeAction::Set;
            (void)Prefix::keep(
                base_name,
                operand.has_assignment ? std::optional<std::string>(operand.value) : std::nullopt,
                make_readonly);
            (void)Prefix::keep_from_command(base_name, make_readonly);
        }

        bool assignment_ok = true;

        if (opts.nameref_action == AttributeAction::Set) {
            if (!local_scope &&
                cjsh_env::TemporaryEnvAssignmentScope::own_hides_global_array(base_name)) {
                continue;  // As in Bash, the array behind the prefix does not change.
            }
            const bool is_array_here =
                local_scope ? variable_manager.is_current_local_variable(base_name) &&
                                  !variable_manager.is_nameref(base_name) &&
                                  (variable_manager.is_indexed_array(base_name) ||
                                   variable_manager.is_associative_array(base_name))
                            : variable_manager.is_global_indexed_array(base_name) ||
                                  variable_manager.is_global_associative_array(base_name);
            if (is_array_here && !config::dialect_policy().variables.typeset_attributes) {
                fail(base_name + ": a name reference cannot be an array");
                continue;
            }
            const bool new_local = local_scope && !was_current_local;
            // A new local does not read the variable that it hides.
            std::string nameref_target;
            if (!operand.has_assignment || append) {
                nameref_target =
                    new_local && !opts.inherit && !VariableManager::inherits_locals()
                        ? cjsh_env::TemporaryEnvAssignmentScope::value_for_local(base_name)
                              .value_or("")
                        : variable_manager.nameref_source(base_name, force_global_scope);
            }
            if (operand.has_assignment) {
                nameref_target += operand.value;
                nameref_target = VariableManager::apply_case(
                    std::move(nameref_target),
                    (opts.lowercase_action == AttributeAction::Set ? VariableManager::AttrLowercase
                     : opts.uppercase_action == AttributeAction::Set
                         ? VariableManager::AttrUppercase
                     : opts.capitalize_action == AttributeAction::Set
                         ? VariableManager::AttrCapitalize
                         : VariableManager::AttrNone));
            }
            const bool evaluates =
                operand.has_assignment && opts.integer_action == AttributeAction::Set;
            if (evaluates || (operand.has_assignment && nameref_target.empty())) {
                // As in Bash, a number or an empty value is not a target, but a local stays.
                if (new_local) {
                    variable_manager.declare_local(base_name, false);
                }
                if (evaluates &&
                    (local_scope || had_existing_value || variable_manager.is_nameref(base_name) ||
                     variable_manager.is_declared_unset(base_name, true))) {
                    set_attributes();
                }
                assignment_ok = false;
            } else {
                assignment_ok =
                    variable_manager.set_nameref(base_name, nameref_target, force_global_scope);
                if (assignment_ok) {
                    // As in Bash, a new reference keeps none of these attributes.
                    variable_manager.set_variable_attribute(
                        base_name,
                        VariableManager::AttrInteger | VariableManager::AttrLowercase |
                            VariableManager::AttrUppercase | VariableManager::AttrCapitalize,
                        false, local_scope, force_global_scope);
                    set_attributes();
                }
            }
        } else {
            if (has_array) {
                assignment_ok = variable_manager.assign_array_literal(
                    base_name, literal->second, false, force_global_scope, new_association);
            } else if (!operand.has_assignment) {
                if (config::dialect_policy().variables.typeset_attributes && sets_numeric &&
                    !is_array() && !readonly_manager_is(base_name)) {
                    const auto previous_float = variable_manager.get_float_value(base_name);
                    assignment_ok = assign_value_for_scope(
                        variable_manager, force_global_scope, normalized_target,
                        previous_float
                            ? ShellScriptInterpreter::format_decimal(*previous_float, false)
                            : variable_manager.get_declared_value(base_name),
                        false);
                } else if (as_text) {
                    assignment_ok = assign_value_for_scope(variable_manager, force_global_scope,
                                                           normalized_target, *as_text, false);
                } else if (!local_scope && special == Kind::None) {
                    variable_manager.declare_global_unset(base_name);
                }
            } else if (array_text && is_array()) {
                assignment_ok = changes_hidden
                                    ? variable_manager.assign_array_literal(
                                          base_name, visible_elements, append, true)
                                    : interpreter->assign_array_text(operand.value, base_name,
                                                                     append, force_global_scope);
            } else {
                assignment_ok = assign_value_for_scope(variable_manager, force_global_scope,
                                                       normalized_target, operand.value, append);
            }
        }

        if (!assignment_ok) {
            fail("invalid assignment target: " + operand.name);
            continue;
        }

        if (opts.readonly_action == AttributeAction::Set && !restore.name) {
            if (local_scope) {
                variable_manager.mark_readonly(base_name);
            } else {
                readonly_manager_set(base_name);
            }
        }

        apply_export_attribute(base_name, opts.export_action, local_scope, interpreter);
        if (local_scope) {
            variable_manager.apply_local_effect(base_name);
        }
        const bool plain_declaration =
            opts.export_action == AttributeAction::NoChange &&
            opts.readonly_action == AttributeAction::NoChange &&
            opts.array_action == AttributeAction::NoChange &&
            opts.associative_action == AttributeAction::NoChange &&
            opts.nameref_action == AttributeAction::NoChange &&
            opts.float_action == AttributeAction::NoChange &&
            opts.exponent_action == AttributeAction::NoChange &&
            opts.integer_action == AttributeAction::NoChange &&
            opts.lowercase_action == AttributeAction::NoChange &&
            opts.uppercase_action == AttributeAction::NoChange &&
            opts.capitalize_action == AttributeAction::NoChange &&
            opts.unique_action == AttributeAction::NoChange &&
            opts.tag == AttributeAction::NoChange && opts.hide == AttributeAction::NoChange &&
            opts.hide_value == AttributeAction::NoChange &&
            opts.left == AttributeAction::NoChange && opts.right == AttributeAction::NoChange &&
            opts.zeros == AttributeAction::NoChange && !opts.global_scope && !opts.inherit;
        if (config::dialect_policy().variables.typeset_attributes && plain_declaration &&
            !operand.has_assignment && had_existing_value && !implicit_partner &&
            (!local_scope || was_current_local)) {
            if (special == Kind::Autoload) {
                std::cout << base_name << '\n';
            } else {
                print_zsh_value(base_name, variable_manager, true);
            }
        }
    }

    return all_successful ? 0 : 1;
}
