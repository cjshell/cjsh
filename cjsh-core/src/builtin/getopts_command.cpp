/*
  getopts_command.cpp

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

#include "getopts_command.h"

#include "builtin_help.h"

#include <algorithm>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>
#include "error_out.h"
#include "flags.h"
#include "interpreter.h"
#include "numeric_utils.h"
#include "parser_utils.h"
#include "readonly_command.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"

namespace {

// A readonly result variable keeps its value and makes getopts return status 2.
bool g_readonly_destination = false;
// An invalid result name makes getopts fail after it reads the option.
bool g_invalid_destination = false;

void set_special_var(Shell* shell, const std::string& key, const std::string& value,
                     bool name_destination = false) {
    if (name_destination && !is_valid_identifier(key)) {
        g_invalid_destination = true;
        return;
    }
    if (!readonly_manager_can_assign(key, "getopts")) {
        g_readonly_destination = g_readonly_destination || name_destination || key == "OPTARG";
        return;
    }
    (void)cjsh_env::set_shell_or_local_variable_value(shell, key, value);
}

void set_special_var(Shell* shell, const std::string& key, int value) {
    set_special_var(shell, key, std::to_string(value));
}

void unset_special_var(Shell* shell, const std::string& key) {
    if (readonly_manager_can_assign(key, "getopts")) {
        (void)cjsh_env::unset_shell_or_local_variable_value(shell, key);
    } else {
        g_readonly_destination = true;
    }
}

}  // namespace

int getopts_parse(const std::vector<std::string>& args, Shell* shell);

int getopts_command(const std::vector<std::string>& args, Shell* shell) {
    g_readonly_destination = false;
    g_invalid_destination = false;
    const int status = getopts_parse(args, shell);
    if (std::exchange(g_invalid_destination, false)) {
        if (config::is_posix_mode()) {
            print_error(
                {ErrorType::INVALID_ARGUMENT, "getopts", args[2] + ": invalid identifier", {}});
            return 2;
        }
        print_error({ErrorType::INVALID_ARGUMENT,
                     "getopts",
                     "`" + args[2] + "': not a valid identifier",
                     {}});
        return 1;
    }
    return std::exchange(g_readonly_destination, false) ? 2 : status;
}

int getopts_parse(const std::vector<std::string>& args, Shell* shell) {
    if (builtin_handle_help(args,
                            {"Usage: getopts OPTSTRING NAME [ARG ...]",
                             "Parse positional parameters as options, storing results in NAME.",
                             "With no ARG values, uses the shell's positional parameters."})) {
        return 0;
    }

    if (args.size() < 3) {
        print_error({ErrorType::INVALID_ARGUMENT,
                     "getopts",
                     "missing OPTSTRING or NAME operand",
                     {"Usage: getopts OPTSTRING NAME [ARG ...]"}});
        return 2;
    }

    const std::string& optstring = args[1];
    const std::string& name = args[2];
    const bool explicit_args = args.size() > 3;
    const size_t argv_count =
        explicit_args ? args.size() - 3 : flags::get_positional_parameter_count();
    const auto argv_at = [&](size_t index) -> std::string {
        if (index >= argv_count) {
            return {};
        }
        return explicit_args ? args[index + 3] : flags::get_positional_parameter(index);
    };

    const bool dash = config::is_dash_mode();
    const bool ksh = config::is_ksh_mode();
    const bool zsh = config::is_zsh_mode();
    if (ksh && !is_valid_identifier(name)) {
        g_invalid_destination = true;
        return 1;
    }
    flags::GetoptsPosition position;
    int& optind = position.argument;
    int& char_index = position.character;
    auto* interpreter = shell->get_interpreter();
    if (dash) {
        if (interpreter && interpreter->get_variable_manager().variable_is_set("OPTIND")) {
            position = flags::dash_getopts();
        }
    } else {
        const auto index = interpreter ? interpreter->get_variable_value("OPTIND")
                                       : cjsh_env::get_shell_variable_value("OPTIND");
        if (!numeric_utils::parse_int_strict(index, optind) || optind < 1) {
            optind = 1;
        }
        if (!numeric_utils::parse_int_strict(cjsh_env::get_shell_variable_value("GETOPTS_POS"),
                                             char_index) ||
            char_index < 1) {
            char_index = 1;
        }
    }
    const auto save = [&] {
        if (dash) {
            flags::dash_getopts() = position;
            set_special_var(shell, "OPTIND", optind + (char_index > 1));
        } else {
            set_special_var(shell, "OPTIND", optind);
            (void)cjsh_env::set_shell_variable_value("GETOPTS_POS", std::to_string(char_index));
        }
    };

    std::string current_arg = argv_at(static_cast<size_t>(optind - 1));
    // Zsh advances past a completed flag group on the next call.
    if (char_index > 1 && !current_arg.empty() &&
        static_cast<size_t>(char_index) >= current_arg.size()) {
        current_arg = argv_at(static_cast<size_t>(optind));
        ++optind;
        char_index = 1;
    }
    const bool plus = zsh && !current_arg.empty() && current_arg.front() == '+';
    if (current_arg.size() < 2 || (current_arg.front() != '-' && !plus) || current_arg == "--") {
        if (current_arg == "--") {
            ++optind;
        } else if (!ksh && !zsh) {
            optind = std::min(optind, static_cast<int>(argv_count) + 1);
        }
        char_index = 1;
        save();
        if (!dash && !zsh) {
            unset_special_var(shell, "OPTARG");
        }
        if (!zsh) {
            set_special_var(shell, name, "?", true);
        }
        return 1;
    }

    const char opt = current_arg[static_cast<size_t>(char_index++)];
    std::string opt_val(1, opt);
    if (plus) {
        opt_val.insert(opt_val.begin(), '+');
    }
    const bool optarg_set =
        !zsh || (interpreter && interpreter->get_variable_manager().variable_is_set("OPTARG"));
    const auto set_arg = [&](const std::string& value) {
        if (optarg_set) {
            set_special_var(shell, "OPTARG", value);
        }
    };
    const auto clear_arg = [&](bool valid) {
        if (zsh || (dash && valid)) {
            set_arg("");
        } else {
            unset_special_var(shell, "OPTARG");
        }
    };
    const auto finish_flag = [&] {
        if (!zsh && static_cast<size_t>(char_index) >= current_arg.size()) {
            ++optind;
            char_index = 1;
        }
        save();
        return 0;
    };
    const bool silent_errors = !optstring.empty() && optstring.front() == ':';
    const auto report = [&](const std::string& message) {
        // OPTERR is a Bash variable. POSIX mode ignores it.
        if (config::is_posix_mode() || ksh || zsh ||
            cjsh_env::get_shell_variable_value("OPTERR") != "0") {
            print_error({ErrorType::INVALID_ARGUMENT, "getopts", message + opt, {}});
        }
    };
    const size_t opt_pos = opt == ':' ? std::string::npos : optstring.find(opt);
    if (opt_pos == std::string::npos) {
        set_special_var(shell, name, "?", true);
        if (silent_errors) {
            set_arg(opt_val);
        } else {
            clear_arg(false);
            report("illegal option -- ");
        }
        return finish_flag();
    }
    set_special_var(shell, name, opt_val, true);
    if (opt_pos + 1 >= optstring.size() || optstring[opt_pos + 1] != ':') {
        clear_arg(true);
        return finish_flag();
    }

    if (static_cast<size_t>(char_index) < current_arg.size()) {
        set_arg(current_arg.substr(static_cast<size_t>(char_index)));
        ++optind;
    } else if (static_cast<size_t>(optind) < argv_count) {
        set_arg(argv_at(static_cast<size_t>(optind)));
        optind += 2;
    } else {
        if (silent_errors) {
            set_special_var(shell, name, ":", true);
            set_arg(opt_val);
        } else {
            report("option requires an argument -- ");
            set_special_var(shell, name, "?", true);
            clear_arg(false);
        }
        return finish_flag();
    }
    char_index = 1;
    save();
    return 0;
}
