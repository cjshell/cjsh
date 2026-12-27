/*
  declare_command.cpp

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
#include "error_out.h"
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
    AttributeAction compound_action = AttributeAction::NoChange;
    AttributeAction float_action = AttributeAction::NoChange;
    AttributeAction exponent_action = AttributeAction::NoChange;
    AttributeAction integer_action = AttributeAction::NoChange;
    AttributeAction lowercase_action = AttributeAction::NoChange;
    AttributeAction uppercase_action = AttributeAction::NoChange;
    AttributeAction capitalize_action = AttributeAction::NoChange;
    AttributeAction unique_action = AttributeAction::NoChange;
    bool print_mode = false;
    bool function_mode = false;
    bool function_name_only = false;
    bool global_scope = false;
    bool inherit = false;
    std::optional<int> float_precision;
};

bool has_float_options() {
    return config::is_zsh_mode() || config::is_ksh_mode();
}

std::string preferred_command_name(const std::string& command_name) {
    return command_name == "typeset" || command_name == "local" || command_name == "integer" ||
                   command_name == "float" || command_name == "nameref"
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
            if (prefix == '+') {
                return print_invalid_option(command_name, prefix, option);
            }
            opts.function_mode = true;
            return true;
        case 'F':
            if (has_float_options()) {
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
            if (has_float_options()) {
                opts.exponent_action =
                    (prefix == '-') ? AttributeAction::Set : AttributeAction::Clear;
                return true;
            }
            return print_invalid_option(command_name, prefix, option);
        case 'g':
            if (prefix == '+') {
                return print_invalid_option(command_name, prefix, option);
            }
            opts.global_scope = true;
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
            if (config::is_zsh_mode()) {
                return print_invalid_option(command_name, prefix, option);
            }
            opts.nameref_action = (prefix == '-') ? AttributeAction::Set : AttributeAction::Clear;
            return true;
        case 'C':
            if (command_name == "typeset" && config::is_ksh_mode() && prefix == '-') {
                opts.compound_action = AttributeAction::Set;
                return true;
            }
            return print_invalid_option(command_name, prefix, option);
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
            if (config::is_ksh_mode() && prefix == '-') {
                opts.uppercase_action = AttributeAction::Clear;
                opts.capitalize_action = AttributeAction::Clear;
            }
            return true;
        case 'u':
            opts.uppercase_action = (prefix == '-') ? AttributeAction::Set : AttributeAction::Clear;
            if (config::is_ksh_mode() && prefix == '-') {
                opts.lowercase_action = AttributeAction::Clear;
                opts.capitalize_action = AttributeAction::Clear;
            }
            return true;
        case 'U':
            if (!config::is_zsh_mode()) {
                return print_invalid_option(command_name, prefix, option);
            }
            opts.unique_action = (prefix == '-') ? AttributeAction::Set : AttributeAction::Clear;
            return true;
        case 'c':
            opts.capitalize_action =
                (prefix == '-') ? AttributeAction::Set : AttributeAction::Clear;
            if (config::is_ksh_mode() && prefix == '-') {
                opts.lowercase_action = AttributeAction::Clear;
                opts.uppercase_action = AttributeAction::Clear;
            }
            return true;
        default:
            return print_invalid_option(command_name, prefix, option);
    }
}

bool parse_float_precision(std::string_view text, int& precision) {
    if (text.empty()) {
        return false;
    }
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), precision);
    return error == std::errc{} && end == text.data() + text.size() && precision >= 0 &&
           precision <= 999;
}

bool parse_declare_options(const std::vector<std::string>& args, const std::string& command_name,
                           DeclareOptions& opts, size_t& operand_start) {
    operand_start = 1;

    for (size_t i = 1; i < args.size(); ++i) {
        const std::string& token = args[i];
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
        for (size_t j = 1; j < token.size(); ++j) {
            const char option = token[j];
            if (config::is_zsh_mode() &&
                ((command_name == "integer" && (option == 'E' || option == 'F')) ||
                 (command_name == "float" && option == 'i'))) {
                return print_invalid_option(command_name, prefix, option);
            }
            if (!apply_option_char(prefix, option, command_name, opts)) {
                return false;
            }
            if (prefix != '-' || !has_float_options()) {
                continue;
            }
            if (config::is_ksh_mode() && (option == 'F' || option == 'E' || option == 'i')) {
                if (option != 'i') {
                    opts.integer_action = AttributeAction::NoChange;
                }
                if (option != 'F') {
                    opts.float_action = AttributeAction::NoChange;
                }
                if (option != 'E') {
                    opts.exponent_action = AttributeAction::NoChange;
                }
            }
            if (option != 'F' && option != 'E') {
                continue;
            }
            std::string_view digits;
            if (j + 1 < token.size()) {
                const auto rest = std::string_view(token).substr(j + 1);
                digits = rest.substr(0, rest.find_first_not_of("0123456789"));
                j += digits.size();
            } else if (i + 1 < args.size() && !args[i + 1].empty() &&
                       args[i + 1].find_first_not_of("0123456789") == std::string::npos) {
                digits = args[++i];
            }
            if (config::is_zsh_mode()) {
                if (!digits.empty() && j + 1 < token.size()) {
                    return print_invalid_option(command_name, token);
                }
                if (option == 'E' && opts.float_action == AttributeAction::Set) {
                    continue;
                }
                if (option == 'F') {
                    opts.float_precision.reset();
                }
            }
            if (!digits.empty()) {
                int precision = 0;
                if (!parse_float_precision(digits, precision)) {
                    return print_invalid_option(command_name, token);
                }
                opts.float_precision = config::is_zsh_mode() && precision == 0 ? 10 : precision;
            } else if (config::is_ksh_mode()) {
                opts.float_precision = 10;
            }
        }

        operand_start = i + 1;
    }

    // Two letter case attributes cancel each other, as in Bash.
    const auto sets = [](AttributeAction action) { return action == AttributeAction::Set; };
    if (config::is_zsh_mode()) {
        if (sets(opts.integer_action) && (sets(opts.float_action) || sets(opts.exponent_action))) {
            opts.integer_action = opts.float_action = opts.exponent_action =
                AttributeAction::NoChange;
        } else if (sets(opts.float_action) && sets(opts.exponent_action)) {
            opts.exponent_action = AttributeAction::NoChange;
        }
    }
    if (!config::is_ksh_mode() &&
        sets(opts.lowercase_action) + sets(opts.uppercase_action) + sets(opts.capitalize_action) >
            1) {
        opts.lowercase_action = AttributeAction::Clear;
        opts.uppercase_action = AttributeAction::Clear;
        opts.capitalize_action = AttributeAction::Clear;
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

    if (opts.function_mode && (opts.array_action == AttributeAction::Set ||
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
                         const DeclareOptions& opts, const std::string& command_name,
                         Shell* shell) {
    auto* interpreter = shell->get_interpreter();

    bool success = true;
    std::vector<std::string> function_names;
    if (operand_start >= args.size()) {
        function_names = interpreter->get_function_names();
    } else {
        function_names.assign(args.begin() + static_cast<std::ptrdiff_t>(operand_start),
                              args.end());
    }

    std::sort(function_names.begin(), function_names.end());

    std::vector<std::string> found_names;
    for (const std::string& function_name : function_names) {
        if (!interpreter->has_function(function_name)) {
            if (!opts.function_name_only) {
                print_error({ErrorType::INVALID_ARGUMENT,
                             command_name,
                             function_name + ": function not found",
                             {}});
            }
            success = false;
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
                exported_function_manager_set(
                    function_name, interpreter->get_function_definition_text(function_name)
                                       .value_or(function_name));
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
    if (opts.compound_action == AttributeAction::Set &&
        (variables.get_variable_attributes(name) & VariableManager::AttrCompound) == 0) {
        return false;
    }
    if (opts.array_action == AttributeAction::Set && !variables.is_indexed_array(name)) {
        return false;
    }
    if (opts.associative_action == AttributeAction::Set && !variables.is_associative_array(name)) {
        return false;
    }
    const std::uint16_t var_attrs = variables.get_variable_attributes(name);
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
    const bool zsh = config::is_zsh_mode();
    std::string result = zsh ? "( " : "(";
    bool keys = associative != nullptr;
    for (size_t i = 0; !zsh && !keys && i < entries.size(); ++i) {
        keys = entries[i].first != std::to_string(i);
    }
    const auto quote = zsh ? cjsh_env::quote_reusable_value : cjsh_env::quote_ksh_value;
    for (size_t i = 0; i < entries.size(); ++i) {
        if (i != 0) {
            result += ' ';
        }
        if (keys) {
            result += '[' + quote(entries[i].first) + "]=";
        }
        if (!zsh && associative && associative->is_compound(entries[i].first)) {
            result += "()";
        } else {
            result += quote(entries[i].second);
        }
    }
    if (zsh && (!entries.empty() || !associative)) {
        result += ' ';
    }
    return result + ')';
}

void print_variable_declaration(const std::string& name, ShellScriptInterpreter* interpreter) {
    if (config::is_zsh_mode() && name == "ZSH_SUBSHELL") {
        return;
    }
    const bool zsh = config::is_zsh_mode();
    std::string attrs;
    const auto& variables = interpreter->get_variable_manager();
    const bool is_nameref = variables.is_nameref(name);
    const std::uint16_t var_attrs = variables.get_variable_attributes(name);
    const bool is_compound =
        config::is_ksh_mode() && !is_nameref && (var_attrs & VariableManager::AttrCompound) != 0;
    const auto* associative =
        is_nameref || is_compound ? nullptr : variables.get_associative_array(name);
    const bool is_associative = associative != nullptr;
    const bool is_indexed = !is_nameref && !is_compound && variables.is_indexed_array(name);
    const bool ksh = config::is_ksh_mode();
    const bool exported = variables.is_exported(name);
    if (ksh && exported) {
        attrs.push_back('x');
    }
    if (ksh && readonly_manager_is(name)) {
        attrs.push_back('r');
    }
    if (is_compound) {
        attrs.push_back('C');
    }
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
    if (ksh) {
        append_case_attributes();
    }
    if ((var_attrs & VariableManager::AttrFloat) != 0) {
        attrs.push_back('F');
    }
    if ((var_attrs & VariableManager::AttrExponent) != 0) {
        attrs.push_back('E');
    }
    if ((var_attrs & VariableManager::AttrInteger) != 0) {
        attrs += config::is_zsh_dimension(name) ? "i10" : "i";
    }
    if (is_nameref) {
        attrs.push_back('n');
    }
    if (!ksh && readonly_manager_is(name)) {
        attrs.push_back('r');
    }
    if (!ksh && !zsh && exported) {
        attrs.push_back('x');
    }
    if (!ksh) {
        append_case_attributes();
    }
    if (zsh && (var_attrs & VariableManager::AttrUnique) != 0) {
        attrs.push_back('U');
    }

    if (zsh) {
        std::cout << (exported ? "export" : "typeset");
        if (!exported && variables.in_function_scope() && !variables.is_local_variable(name)) {
            std::cout << " -g";
        }
        if (!attrs.empty()) {
            std::cout << " -" << attrs;
        }
    } else if (!ksh) {
        std::cout << "declare -" << (attrs.empty() ? "-" : attrs);
    } else if (!attrs.empty()) {
        std::cout << "typeset";
        for (const char attr : attrs) {
            std::cout << " -" << attr;
        }
        if ((var_attrs & (VariableManager::AttrFloat | VariableManager::AttrExponent)) != 0 &&
            variables.get_float_precision(name) != 10) {
            std::cout << ' ' << variables.get_float_precision(name);
        }
    }

    std::string value;
    bool has_value = false;
    if (is_nameref) {
        value = variables.get_nameref_target(name);
        has_value = !value.empty();
    } else if (is_compound) {
        std::cout << ' ' << name << "=()\n";
        return;
    } else if (is_associative || is_indexed) {
        const auto entries = variables.get_array_entries(name);
        std::cout << ' ' << name;
        if (ksh || zsh) {
            if (zsh || is_associative || !entries.empty()) {
                std::cout << '=' << format_typeset_array(entries, associative);
            }
        } else if (!entries.empty() || (var_attrs & VariableManager::AttrUnassigned) == 0) {
            std::cout << '=' << cjsh_env::format_array_assignment(entries, is_associative);
        }
        std::cout << '\n';
        return;
    } else if (variables.variable_is_set(name)) {
        value = variables.get_variable_value(name);
        has_value = true;
    } else if (!interpreter->is_local_variable(name)) {
        if (const char* env_val = std::getenv(name.c_str()); env_val != nullptr) {
            value = env_val;
            has_value = true;
        }
    }

    if (!ksh || !attrs.empty()) {
        std::cout << ' ';
    } else if (!has_value) {
        return;
    }
    std::cout << name;
    if (has_value || zsh) {
        const auto quote = ksh   ? cjsh_env::quote_ksh_value
                           : zsh ? cjsh_env::quote_reusable_value
                                 : cjsh_env::quote_declared_value;
        std::cout << '=' << quote(value);
    }
    std::cout << '\n';
}

void print_zsh_value(const std::string& name, const VariableManager& variables) {
    if (variables.is_associative_array(name) || variables.is_indexed_array(name)) {
        const bool associative = variables.is_associative_array(name);
        const auto entries = variables.get_array_entries(name);
        std::cout << name << "=( ";
        for (size_t i = 0; i < entries.size(); ++i) {
            const auto& [key, value] = entries[i];
            if (i > 0) {
                std::cout << ' ';
            }
            if (associative) {
                std::cout << '[' << cjsh_env::quote_reusable_value(key) << "]=";
            }
            std::cout << cjsh_env::quote_reusable_value(value);
        }
        std::cout << " )\n";
        return;
    }
    std::cout << name << '=' << cjsh_env::quote_reusable_value(variables.get_variable_value(name))
              << '\n';
}

int handle_print_mode(const std::vector<std::string>& args, size_t operand_start,
                      const DeclareOptions& opts, const std::string& command_name,
                      ShellScriptInterpreter* interpreter) {
    const bool local_only =
        command_name == "local" && (!config::is_zsh_mode() || interpreter->in_function_scope());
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
            print_variable_declaration(name, interpreter);
        }
        return 0;
    }

    for (size_t i = operand_start; i < args.size(); ++i) {
        const std::string& name = args[i];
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
            cjsh_env::env_vars()[name] = *value;
        }
        (void)cjsh_env::set_process_env(name.c_str(), value->c_str(), 1);
    }
}

bool assign_value_for_scope(VariableManager& variable_manager, bool force_global,
                            const std::string& target, const std::string& value, bool append) {
    return force_global ? variable_manager.assign_global_variable(target, value, append)
                        : variable_manager.assign_variable(target, value, append);
}

}  // namespace

int declare_command(const std::vector<std::string>& args, Shell* shell) {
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
    if (without_filter && command_name != "local" && config::is_bash_mode()) {
        return set_command({"set"}, shell);
    }

    auto* interpreter = shell->get_interpreter();

    DeclareOptions opts;
    if (command_name == "integer" || command_name == "float") {
        (command_name == "integer" ? opts.integer_action : opts.exponent_action) =
            AttributeAction::Set;
        if (config::is_ksh_mode()) {
            opts.lowercase_action = AttributeAction::Set;
        }
    } else if (command_name == "nameref") {
        opts.nameref_action = AttributeAction::Set;
    }
    size_t operand_start = 1;
    if (!parse_declare_options(args, command_name, opts, operand_start)) {
        if (config::is_ksh_mode()) {
            interpreter->abandon_line();
        }
        return config::is_zsh_mode() ? 1 : 2;
    }

    if (opts.function_mode) {
        return handle_function_mode(args, operand_start, opts, command_name, shell);
    }

    if (opts.print_mode) {
        return handle_print_mode(args, operand_start, opts, command_name, interpreter);
    }

    if (operand_start >= args.size()) {
        return handle_print_mode(args, operand_start, opts, command_name, interpreter);
    }

    const bool in_function_scope = interpreter->in_function_scope();
    const bool force_global_scope = in_function_scope && opts.global_scope;
    const bool local_scope = in_function_scope && !opts.global_scope;

    bool all_successful = true;
    auto& variable_manager = interpreter->get_variable_manager();

    for (size_t i = operand_start; i < args.size(); ++i) {
        if (config::is_ksh_mode() && interpreter->line_stopped()) {
            break;
        }
        if (command_name == "local" && args[i] == "-" &&
            (config::is_bash_mode() || config::is_dash_mode())) {
            variable_manager.save_local_options();
            continue;
        }
        const auto operand = parse_assignment_operand(args[i], command_name);
        bool append = false;
        std::string normalized_target = normalize_assignment_target(operand.name, append);
        std::string base_name = assignment_target_base_name(normalized_target);
        const bool had_existing_value = variable_manager.variable_is_set(base_name);
        const bool was_current_local = variable_manager.is_current_local_variable(base_name);
        const auto fail = [&](const std::string& message) {
            print_error({ErrorType::INVALID_ARGUMENT, command_name, message, {}});
            all_successful = false;
            if (config::is_ksh_mode()) {
                interpreter->abandon_line();
            }
        };

        if (!is_valid_identifier(base_name) ||
            (normalized_target.size() > base_name.size() && normalized_target.back() != ']') ||
            (config::is_posix_mode() && operand.name != base_name)) {
            fail("invalid variable name: " + operand.name);
            continue;
        }

        const bool associative = opts.associative_action == AttributeAction::Set;
        // Like Bash, name[index] declares the array. An assignment keeps a global value and
        // an associative array.
        const bool indexed = opts.array_action == AttributeAction::Set ||
                             (target_has_index(normalized_target) &&
                              (!operand.has_assignment ||
                               (local_scope && !variable_manager.is_associative_array(base_name))));

        if (config::is_zsh_mode() && opts.readonly_action == AttributeAction::Clear) {
            readonly_manager_clear(base_name);
        }
        if (config::is_zsh_dimension(base_name) &&
            (associative || indexed || opts.integer_action == AttributeAction::Clear ||
             opts.float_action == AttributeAction::Set ||
             opts.exponent_action == AttributeAction::Set)) {
            throw InterpreterError(base_name + ": cannot change the type of a special parameter",
                                   InterpreterError::Kind::Parameter);
        }

        // a readonly name keeps its value and type, and a function cannot shadow it.
        if (readonly_manager_is_declared(base_name) &&
            (operand.has_assignment || (local_scope && !config::is_dash_mode()) || associative ||
             indexed || opts.readonly_action == AttributeAction::Clear ||
             opts.nameref_action == AttributeAction::Set)) {
            if (config::is_zsh_mode() || config::is_ksh_mode()) {
                throw InterpreterError(base_name + ": readonly variable",
                                       InterpreterError::Kind::InputAbort);
            }
            fail(base_name + ": readonly variable");
            if (config::is_dash_mode()) {
                return cjsh_env::posix_line_error_exit(2);
            }
            continue;
        }

        const bool creates_local =
            local_scope && !variable_manager.is_current_local_variable(base_name);
        if (creates_local && opts.nameref_action != AttributeAction::Set) {
            variable_manager.declare_local(base_name, opts.inherit || config::is_dash_mode());
            if (const auto value =
                    cjsh_env::TemporaryEnvAssignmentScope::value_for_local(base_name)) {
                variable_manager.set_local_variable(base_name, *value);
            }
        }
        const auto is_array = [&] {
            return force_global_scope ? variable_manager.is_global_indexed_array(base_name) ||
                                            variable_manager.is_global_associative_array(base_name)
                                      : variable_manager.is_indexed_array(base_name) ||
                                            variable_manager.is_associative_array(base_name);
        };
        const bool sets_numeric = opts.integer_action == AttributeAction::Set ||
                                  opts.float_action == AttributeAction::Set ||
                                  opts.exponent_action == AttributeAction::Set;
        const bool sets_case = opts.lowercase_action == AttributeAction::Set ||
                               opts.uppercase_action == AttributeAction::Set ||
                               opts.capitalize_action == AttributeAction::Set;
        if (config::is_ksh_mode()) {
            if (sets_numeric && !sets_case) {
                for (const auto attribute :
                     {VariableManager::AttrLowercase, VariableManager::AttrUppercase,
                      VariableManager::AttrCapitalize}) {
                    variable_manager.set_variable_attribute(base_name, attribute, false,
                                                            local_scope, force_global_scope);
                }
            } else if (sets_case && !sets_numeric) {
                for (const auto attribute :
                     {VariableManager::AttrInteger, VariableManager::AttrFloat,
                      VariableManager::AttrExponent}) {
                    variable_manager.set_variable_attribute(base_name, attribute, false,
                                                            local_scope, force_global_scope);
                }
            }
        }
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
        // Zsh discards the old attributes when a declaration changes the array type.
        if (opts.nameref_action != AttributeAction::Set && (associative || indexed) &&
            !variable_manager.declare_array_attribute(base_name, associative, local_scope,
                                                      force_global_scope)) {
            fail(base_name + ": cannot convert " +
                 (associative ? "indexed to associative" : "associative to indexed") + " array");
            continue;
        }

        for (const auto [action, attribute] :
             {std::pair{opts.integer_action, VariableManager::AttrInteger},
              std::pair{opts.float_action, VariableManager::AttrFloat},
              std::pair{opts.exponent_action, VariableManager::AttrExponent},
              std::pair{opts.lowercase_action, VariableManager::AttrLowercase},
              std::pair{opts.uppercase_action, VariableManager::AttrUppercase},
              std::pair{opts.capitalize_action, VariableManager::AttrCapitalize},
              std::pair{opts.unique_action, VariableManager::AttrUnique}}) {
            if (action != AttributeAction::NoChange) {
                variable_manager.set_variable_attribute(base_name, attribute,
                                                        action == AttributeAction::Set, local_scope,
                                                        force_global_scope);
            }
        }

        if (opts.float_precision) {
            variable_manager.set_float_precision(base_name, *opts.float_precision, local_scope,
                                                 force_global_scope);
        }

        if (!local_scope && (opts.export_action == AttributeAction::Set ||
                             opts.readonly_action == AttributeAction::Set)) {
            (void)cjsh_env::TemporaryEnvAssignmentScope::keep(
                base_name,
                operand.has_assignment ? std::optional<std::string>(operand.value) : std::nullopt,
                opts.readonly_action == AttributeAction::Set);
        }

        bool assignment_ok = true;

        if (opts.nameref_action == AttributeAction::Set) {
            std::string nameref_target;
            if (operand.has_assignment) {
                nameref_target = operand.value;
            } else if (variable_manager.is_nameref(base_name)) {
                nameref_target = variable_manager.get_nameref_target(base_name);
            } else if (variable_manager.variable_is_set(base_name)) {
                nameref_target = variable_manager.get_variable_value(base_name);
            }
            assignment_ok =
                variable_manager.set_nameref(base_name, nameref_target, force_global_scope);
        } else {
            if (!operand.has_assignment) {
                const bool transform =
                    (has_float_options() && sets_numeric) || (config::is_ksh_mode() && sets_case);
                if (opts.compound_action == AttributeAction::Set) {
                    assignment_ok = variable_manager.assign_array_literal(base_name, {}, false,
                                                                          force_global_scope);
                } else if (transform && !is_array() &&
                           (config::is_zsh_mode() || variable_manager.variable_is_set(base_name))) {
                    const auto previous_float = variable_manager.get_float_value(base_name);
                    assignment_ok = assign_value_for_scope(
                        variable_manager, force_global_scope, normalized_target,
                        previous_float
                            ? ShellScriptInterpreter::format_decimal(*previous_float, false)
                            : variable_manager.get_variable_value(base_name),
                        false);
                } else if (!local_scope) {
                    variable_manager.declare_global_unset(base_name);
                }
            } else if (operand.value.size() > 1 && operand.value.front() == '(' &&
                       operand.value.back() == ')' &&
                       (is_array() || (config::is_ksh_mode() && operand.value == "()"))) {
                assignment_ok = interpreter->assign_array_text(
                    operand.value, base_name, append, force_global_scope,
                    opts.associative_action == AttributeAction::Set);
            } else {
                assignment_ok = assign_value_for_scope(variable_manager, force_global_scope,
                                                       normalized_target, operand.value, append);
            }
        }

        if (!assignment_ok) {
            fail("invalid assignment target: " + operand.name);
            continue;
        }

        if (opts.readonly_action == AttributeAction::Set) {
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
        const bool plain_declaration = opts.export_action == AttributeAction::NoChange &&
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
                                       !opts.global_scope && !opts.inherit;
        if (config::is_zsh_mode() && plain_declaration && !operand.has_assignment &&
            had_existing_value && (!local_scope || was_current_local)) {
            print_zsh_value(base_name, variable_manager);
        }
    }

    return all_successful ? 0 : 1;
}
