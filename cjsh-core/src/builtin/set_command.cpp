/*
  set_command.cpp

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

#include "set_command.h"

#include "builtin.h"
#include "builtin_help.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstring>
#include <functional>
#include <iostream>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "declare_command.h"
#include "dialect_options.h"
#include "error_out.h"
#include "exit_command.h"
#include "flags.h"
#include "interpreter.h"
#include "interpreter_error.h"
#include "numeric_utils.h"
#include "parser_utils.h"
#include "readonly_command.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"
#include "string_utils.h"

namespace {

constexpr size_t kOptionNamePadding = 15;

// set checks every option first and applies the changes only when all are valid.
using OptionChanges = std::vector<std::function<void()>>;

std::string pad_option_name(const std::string& name) {
    if (name.size() >= kOptionNamePadding) {
        return name;
    }
    std::string padded = name;
    (void)padded.append(kOptionNamePadding - name.size(), ' ');
    return padded;
}

void print_option_status(Shell* shell, bool reusable = false) {
    if (const auto* mapping = config::active_profile().options) {
        mapping->print(*shell, reusable);
        return;
    }
    std::map<std::string_view, bool> options;
    if (config::posix_selector) {
        options.emplace("posix", config::is_posix_mode());
    }
    for (const auto& opt : get_shell_option_descriptors()) {
        if (opt.shopt || (config::is_posix_mode() && (opt.option == ShellOption::BraceExpand ||
                                                      opt.option == ShellOption::HistExpand ||
                                                      opt.option == ShellOption::Errtrace))) {
            continue;
        }
        options.emplace(opt.name, shell->get_shell_option(opt.option));
    }

    for (const auto& [name, enabled] : options) {
        if (reusable) {
            std::cout << "set " << (enabled ? "-o " : "+o ") << name << '\n';
        } else {
            std::cout << pad_option_name(std::string(name)) << '\t' << (enabled ? "on" : "off")
                      << '\n';
        }
    }
    if (config::dialect_policy().builtin.show_errexit_severity) {
        if (reusable) {
            std::cout << "set -o errexit_severity=" << shell->get_errexit_severity() << '\n';
        } else {
            std::cout << pad_option_name("errexit_severity") << '\t'
                      << shell->get_errexit_severity() << '\n';
        }
    }
}

bool add_short_flag(char flag, bool enable, Shell* shell, OptionChanges& changes) {
    if (const auto* mapping = config::active_profile().options) {
        if (const auto entry = mapping->by_flag(flag)) {
            changes.emplace_back([shell, entry, enable] { entry->set(*shell, enable); });
            return true;
        }
        if (mapping->exclusive) {
            return false;
        }
    }

    auto option = parse_shell_option_short(flag);
    if (!option.has_value()) {
        return false;
    }
    if (config::is_posix_mode() &&
        (*option == ShellOption::BraceExpand || *option == ShellOption::HistExpand ||
         *option == ShellOption::Errtrace)) {
        return false;
    }

    changes.emplace_back([shell, option, enable] { shell->set_shell_option(*option, enable); });
    return true;
}

std::string normalize_option_key(std::string key) {
    if (key.empty()) {
        return key;
    }

    size_t first_non_dash = key.find_first_not_of('-');
    if (first_non_dash == std::string::npos) {
        key.clear();
    } else if (first_non_dash > 0) {
        (void)key.erase(0, first_non_dash);
    }

    key = string_utils::to_lower_copy(key);
    std::replace(key.begin(), key.end(), '-', '_');
    return key;
}

bool handle_named_option(const std::string& raw_option, bool enable, Shell* shell,
                         OptionChanges& changes) {
    size_t eq_pos = raw_option.find('=');
    std::string option_key =
        (eq_pos == std::string::npos) ? raw_option : raw_option.substr(0, eq_pos);
    std::string option_value = (eq_pos == std::string::npos || eq_pos + 1 >= raw_option.size())
                                   ? ""
                                   : raw_option.substr(eq_pos + 1);

    std::string normalized_key = normalize_option_key(option_key);
    if (normalized_key.empty()) {
        return false;
    }

    if (normalized_key == "errexit_severity") {
        changes.emplace_back([shell, option_value] { shell->set_errexit_severity(option_value); });
        return true;
    }

    if (eq_pos != std::string::npos) {
        return false;
    }

    if (config::posix_selector && normalized_key == "posix") {
        changes.emplace_back([enable] { config::set_posix_mode(enable); });
        return true;
    }

    if (const auto* mapping = config::active_profile().options) {
        const auto entry = mapping->by_name(normalized_key);
        if (!entry) {
            return false;
        }
        changes.emplace_back([shell, entry, enable] { entry->set(*shell, enable); });
        return true;
    }
    const auto option = parse_shell_option(normalized_key);
    if (option) {
        changes.emplace_back([shell, option, enable] { shell->set_shell_option(*option, enable); });
        return true;
    }

    return false;
}

bool handle_long_errexit_severity(const std::vector<std::string>& args, size_t& index, Shell* shell,
                                  OptionChanges& changes) {
    const std::string& arg = args[index];
    const std::string hyphenated_prefix = "--errexit-severity";
    const std::string underscored_prefix = "--errexit_severity";

    auto matches_prefix = [&](const std::string& prefix) {
        if (arg.rfind(prefix, 0) != 0) {
            return false;
        }

        std::string value;
        if (arg.size() > prefix.size() && arg[prefix.size()] == '=') {
            value = arg.substr(prefix.size() + 1);
        } else if (arg.size() == prefix.size()) {
            if (index + 1 < args.size()) {
                value = args[++index];
            } else {
                value.clear();
            }
        } else {
            return false;
        }

        changes.emplace_back([shell, value] { shell->set_errexit_severity(value); });
        return true;
    };

    return matches_prefix(hyphenated_prefix) || matches_prefix(underscored_prefix);
}

int report_invalid_option(const std::string& context) {
    const auto message = "option '" + context + "' not supported";
    if (config::dialect_policy().builtin.fatal_option_errors && special_builtin_error_is_fatal()) {
        throw InterpreterError(message, InterpreterError::Kind::InputAbort);
    }
    print_error({ErrorType::INVALID_ARGUMENT, "set", message, {}});

    // An invalid option is a usage error in Bash. Native mode keeps status 1.
    return config::dialect_policy().builtin.option_error_status_two || config::is_posix_mode() ? 2
                                                                                               : 1;
}

bool option_is_non_posix(ShellOption option) {
    return option == ShellOption::BraceExpand || option == ShellOption::HistExpand ||
           option == ShellOption::Errtrace;
}

}  // namespace

int set_command(const std::vector<std::string>& args, Shell* shell) {
    if (builtin_handle_help(
            args, {"Usage: set [-+abBCEefhHmnPTuvx] [-+o [option]] [--|-] [ARG ...]",
                   "Set or unset shell options and positional parameters.",
                   "",
                   "Options:",
                   "  -a              Auto-export modified variables (allexport)",
                   "  -b              Report background job status immediately (notify)",
                   "  -B              Enable brace expansion (braceexpand)",
                   "  -C              Prevent file overwriting (noclobber)",
                   "  -E              Inherit the ERR trap in functions and subshells (errtrace)",
                   "  -e              Exit on error (errexit)",
                   "  -f              Disable pathname expansion (noglob)",
                   "  -h              Cache command locations during lookup (hashall)",
                   "  -H              Enable ! style history expansion (histexpand)",
                   "  -m              Enable job-control monitor mode (monitor)",
                   "  -n              Read commands without executing them (noexec)",
                   "  -P              Resolve symbolic links in cd and pwd (physical)",
                   "  -T              Inherit DEBUG and RETURN traps in functions (functrace)",
                   "  -u              Treat unset variables as errors (nounset)",
                   "  -v              Print shell input lines as they are read (verbose)",
                   "  -x              Print commands before execution (xtrace)",
                   "  -o [option]     Enable option by name (or list current settings)",
                   "  +o [option]     Disable option by name (or print reusable commands)",
                   "                  Named options include pipefail, ignoreeof, nolog, vi, emacs",
                   "                  Use shopt for globstar, huponexit, extglob, and glob options",
                   "  +<option>       Disable the specified short option",
                   "  -               Disable -x and -v, then set positional parameters if given",
                   "  --              End options, then set positional parameters $1, $2, ...",
                   "",
                   "With no arguments, print all shell variables in reusable format.",
                   "",
                   "Special options:",
                   "  --errexit-severity=LEVEL  Set errexit sensitivity level"})) {
        return 0;
    }

    const bool zsh = config::supports(config::DialectFeature::EmulationOptions);
    const bool names_only = zsh && args.size() == 2 && args[1] == "+";
    if (args.size() == 1 || names_only) {
        if (names_only) {
            flags::set_positional_parameters({});
        }
        cjsh_env::TemporaryEnvAssignmentScope::end_own();
        auto& manager = shell->get_interpreter()->get_variable_manager();
        auto names = manager.get_variable_names();
        std::sort(names.begin(), names.end());
        for (const auto& name : names) {
            if (!cjsh_env::is_valid_env_name(name)) {
                continue;
            }
            if (zsh) {
                if (names_only) {
                    std::cout << name << '\n';
                } else {
                    print_zsh_value(name, manager);
                }
                continue;
            }
            if (manager.is_nameref(name)) {
                // The list shows the name that a reference holds, as in Bash.
                if (const std::string target = manager.get_nameref_target(name); !target.empty()) {
                    std::cout << name << '=' << cjsh_env::quote_reusable_value(target) << '\n';
                }
                continue;
            }
            if (!config::is_posix_mode() &&
                (manager.is_indexed_array(name) || manager.is_associative_array(name))) {
                std::cout << name << '='
                          << cjsh_env::format_array_assignment(manager.get_array_entries(name),
                                                               manager.is_associative_array(name))
                          << '\n';
                continue;
            }
            if (!manager.variable_is_set(name)) {
                continue;
            }
            const std::string value = manager.get_variable_value(name);
            std::cout << name << '=';
            if (config::is_posix_mode()) {
                std::cout << cjsh_env::quote_shell_value(value);
            } else if (!value.empty()) {
                std::cout << cjsh_env::quote_reusable_value(value);
            }
            std::cout << '\n';
        }
        if (config::dialect_policy().builtin.list_functions_with_set) {
            auto functions = shell->get_interpreter()->get_function_names();
            std::sort(functions.begin(), functions.end());
            for (const auto& name : functions) {
                std::cout << shell->get_interpreter()->get_function_definition_text(name).value_or(
                                 name)
                          << '\n';
            }
        }
        return 0;
    }

    std::string array;
    bool keep_tail = false;
    int sort_order = 0;
    bool parsing_options = true;
    bool positional_specified = false;
    std::vector<std::string> positional_params;
    positional_params.reserve(args.size());
    OptionChanges changes;
    const auto* mapping = config::active_profile().options;
    const bool exclusive = mapping && mapping->exclusive;
    auto apply_changes = [&changes] {
        for (const auto& change : changes) {
            change();
        }
        changes.clear();
    };

    // check the option name of -o or +o. returns 0 when it is valid, else the error status.
    auto handle_o = [&](const std::string& option_name, const std::string& context,
                        bool enable_option, size_t& i) -> int {
        if (exclusive) {
            const auto entry = mapping->by_name(option_name);
            if (!entry) {
                return report_invalid_option("-o " + option_name);
            }
            changes.emplace_back(
                [shell, entry, enable_option] { entry->set(*shell, enable_option); });
            return 0;
        }
        if (option_name.empty()) {
            return report_invalid_option(context);
        }

        std::string normalized_key = normalize_option_key(option_name);
        bool inline_value = option_name.find('=') != std::string::npos;

        if (config::dialect_policy().builtin.reject_errexit_severity &&
            normalized_key.rfind("errexit_severity", 0) == 0) {
            return report_invalid_option(option_name);
        }
        if (config::is_posix_mode()) {
            if (normalized_key.rfind("errexit_severity", 0) == 0) {
                print_error({ErrorType::INVALID_ARGUMENT,
                             "set",
                             "errexit severity is disabled in POSIX mode",
                             {}});
                return 2;
            }
            auto requested_option = parse_shell_option(normalized_key);
            if (requested_option.has_value() && option_is_non_posix(*requested_option)) {
                print_error({ErrorType::INVALID_ARGUMENT,
                             "set",
                             "option '" + option_name + "' is not available in POSIX mode",
                             {"Use POSIX options only or run without --posix"}});
                return 1;
            }
        }

        if (normalized_key == "errexit_severity" && !inline_value) {
            std::string severity_value;
            if (i + 1 < args.size()) {
                severity_value = args[++i];
            }
            changes.emplace_back(
                [shell, severity_value] { shell->set_errexit_severity(severity_value); });
            return 0;
        }

        if (!handle_named_option(option_name, enable_option, shell, changes)) {
            return report_invalid_option(option_name);
        }
        return 0;
    };

    for (size_t i = 1; i < args.size(); ++i) {
        const std::string& arg = args[i];

        if (parsing_options) {
            if (arg == "--") {
                parsing_options = false;
                positional_specified = true;
                continue;
            }
            if (arg == "-" || (arg == "+" && zsh)) {
                if (arg == "-" && !zsh) {
                    (void)add_short_flag('x', false, shell, changes);
                    (void)add_short_flag('v', false, shell, changes);
                }
                parsing_options = false;
                positional_specified = zsh || i + 1 < args.size();
                continue;
            }
            // A lone '+' is ignored as an empty option flag (POSIX/Bash).
            if (arg == "+") {
                continue;
            }

            if (!exclusive && config::is_posix_mode() &&
                (arg.rfind("--errexit-severity", 0) == 0 ||
                 arg.rfind("--errexit_severity", 0) == 0)) {
                print_error({ErrorType::INVALID_ARGUMENT,
                             "set",
                             "errexit severity is disabled in POSIX mode",
                             {}});
                return 2;
            }
            if (!exclusive && !config::dialect_policy().builtin.reject_errexit_severity &&
                !arg.empty() && arg[0] == '-' &&
                handle_long_errexit_severity(args, i, shell, changes)) {
                continue;
            }

            if (!exclusive && arg.rfind("--", 0) == 0) {
                return report_invalid_option(arg);
            }

            if (arg.size() > 1 && (arg[0] == '-' || arg[0] == '+')) {
                const bool enable = arg[0] == '-';
                if (arg[1] == 'o' && arg.size() > 2 && !(mapping && mapping->separate_arguments)) {
                    if (const int status = handle_o(arg.substr(2), arg, enable, i)) {
                        return status;
                    }
                    continue;
                }
                // each o in a flag cluster takes the next argument as an option name.
                for (size_t j = 1; j < arg.size(); ++j) {
                    const char flag = arg[j];
                    if (zsh && flag == 's') {
                        sort_order = enable ? 1 : -1;
                    } else if (zsh && flag == 'A') {
                        array = arg.substr(j + 1);
                        if (array.empty() && i + 1 < args.size()) {
                            array = args[++i];
                        }
                        if (!is_valid_identifier(array)) {
                            print_error({ErrorType::INVALID_ARGUMENT,
                                         "set",
                                         "expected an array name after -A",
                                         {}});
                            return 2;
                        }
                        if (!readonly_manager_can_assign(array, "set")) {
                            return 1;
                        }
                        keep_tail = !enable;
                        parsing_options = false;
                        break;
                    } else if (flag != 'o') {
                        if (!add_short_flag(flag, enable, shell, changes)) {
                            return report_invalid_option(std::string(1, arg[0]) + flag);
                        }
                    } else if (i + 1 >= args.size()) {
                        apply_changes();
                        print_option_status(shell, !enable);
                        if (!mapping || !mapping->separate_arguments) {
                            return 0;
                        }
                    } else {
                        ++i;
                        if (const int status = handle_o(args[i], arg, enable, i)) {
                            return status;
                        }
                    }
                    if (mapping && mapping->apply_in_order) {
                        apply_changes();
                    }
                }
                continue;
            }
        }

        parsing_options = false;
        positional_specified = true;
        positional_params.push_back(arg);
    }

    apply_changes();
    if (sort_order != 0) {
        std::stable_sort(positional_params.begin(), positional_params.end(),
                         [sort_order](const auto& left, const auto& right) {
                             const int order = std::strcoll(left.c_str(), right.c_str());
                             return sort_order > 0 ? order < 0 : order > 0;
                         });
    }
    if (!array.empty()) {
        auto& variables = shell->get_interpreter()->get_variable_manager();
        if (keep_tail) {
            const auto entries = variables.get_array_entries(array);
            for (size_t i = positional_params.size(); i < entries.size(); ++i) {
                positional_params.push_back(entries[i].second);
            }
        }
        const bool assigned = variables.set_indexed_array_elements(array, positional_params);
        return assigned || (zsh && shell->get_interpreter()->line_stopped()) ? 0 : 1;
    }
    if (positional_specified) {
        flags::set_positional_parameters(positional_params);
    }

    return 0;
}

int shift_command(const std::vector<std::string>& args, Shell* shell) {
    if (builtin_handle_help(args, {"Usage: shift [--] [N]",
                                   "Discard the first N positional parameters (default 1)."})) {
        return 0;
    }

    const bool zsh = config::dialect_policy().builtin.arithmetic_shift;
    const auto reject = [&](const std::string& message, int status) {
        if (!config::dialect_policy().builtin.quiet_shift ||
            shell->get_shell_option(ShellOption::ShiftVerbose)) {
            print_error({ErrorType::INVALID_ARGUMENT, "shift", message, {}});
        }
        return status;
    };
    size_t first = 1;
    bool from_end = false;
    while (zsh && first < args.size() && args[first].size() > 1 && args[first][0] == '-' &&
           args[first].find_first_not_of('p', 1) == std::string::npos) {
        from_end = true;
        ++first;
    }
    if (first < args.size() && (args[first] == "--" || (zsh && args[first] == "-"))) {
        ++first;
    } else if (first < args.size() && args[first].size() > 1 && args[first][0] == '-' && zsh &&
               !std::isdigit(static_cast<unsigned char>(args[first][1]))) {
        return reject("invalid option: " + args[first], 1);
    }
    long number = 0;
    bool is_number = !zsh && first < args.size() &&
                     numeric_utils::parse_long_strict(numeric_operand(args[first]), number);
    if (is_number && config::is_posix_mode()) {
        // POSIX mode also rejects a number outside the range of int.
        int small = 0;
        is_number = numeric_utils::parse_int_strict(args[first], small);
    }
    // As in Bash, an operand that is not a number is the first error. The command then continues.
    if (!zsh && args.size() > first + 1 && (is_number || config::is_posix_mode())) {
        print_error({ErrorType::INVALID_ARGUMENT,
                     "shift",
                     "too many arguments",
                     {"Usage: shift [--] [N]"}});
        if (config::is_posix_mode()) {
            return 2;
        }
        return shell->get_interpreter()->abandon_input();
    }

    auto& interpreter = *shell->get_interpreter();
    auto& variables = interpreter.get_variable_manager();
    long long count = 1;
    if (first < args.size() &&
        !(zsh && (args[first] == "argv" || variables.is_indexed_array(args[first])))) {
        if (zsh) {
            count = interpreter.evaluate_arithmetic_expression(args[first]);
        } else if (is_number) {
            count = number;
        } else {
            print_error(
                {ErrorType::INVALID_ARGUMENT, "shift", "invalid shift count: " + args[first], {}});
            return 2;
        }
        ++first;
    }
    if (count < 0) {
        return reject("negative shift count", 1);
    }
    const auto shift_parameters = [&] {
        if (static_cast<unsigned long long>(count) > flags::get_positional_parameter_count()) {
            return reject("shift count out of range", 1);
        }
        return flags::shift_positional_parameters(static_cast<size_t>(count), from_end);
    };
    if (!zsh || first == args.size()) {
        return shift_parameters();
    }

    int errors = 0;
    for (size_t i = first; i < args.size(); ++i) {
        const auto& name = args[i];
        if (name == "argv") {
            errors += shift_parameters();
        } else if (variables.is_indexed_array(name)) {
            const auto length = variables.get_array_length(name + "[@]").value_or(0);
            if (static_cast<unsigned long long>(count) > length) {
                errors += reject(name + ": shift count out of range", 1);
                continue;
            }
            const auto values = variables.get_indexed_array_slice(
                name, from_end ? 0 : count, static_cast<long long>(length) - count);
            if (values && !variables.set_indexed_array_elements(name, *values)) {
                ++errors;
            }
        }
    }
    return errors;
}
