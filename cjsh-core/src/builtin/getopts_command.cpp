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
#include <cstddef>
#include <optional>
#include <string>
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

size_t find_option(const std::string& spec, char option, bool colon_option) {
    if (option != ':') {
        return spec.find(option);
    }
    if (colon_option) {
        // A colon can name an option unless it marks a required argument.
        for (size_t i = 0; i < spec.size(); ++i) {
            if (spec[i] == ':') {
                return i;
            }
            if (i + 1 < spec.size() && spec[i + 1] == ':') {
                ++i;
            }
        }
    }
    return std::string::npos;
}

}  // namespace

GetoptsResult scan_getopts(const std::vector<std::string>& args, flags::GetoptsCursor& cursor,
                           GetoptsRules rules) {
    const std::string& optstring = args[1];
    const bool explicit_args = args.size() > 3;
    const size_t argv_count =
        explicit_args ? args.size() - 3 : flags::get_positional_parameter_count();
    const auto argv_at = [&](size_t index) -> std::string {
        if (index >= argv_count) {
            return {};
        }
        return explicit_args ? args[index + 3] : flags::get_positional_parameter(index);
    };

    using Advance = GetoptsRules::Advance;
    const bool early = rules.advance == Advance::GroupStart;
    if (cursor.index == 0 || (early && cursor.index > argv_count + 1)) {
        cursor = {};
    }
    // An early index points past the word that contains the next option.
    if (early && cursor.offset > 1 && cursor.index > 1) {
        --cursor.index;
    }
    auto current = argv_at(cursor.index - 1);
    if (cursor.offset > 1 && (early || !current.empty()) && cursor.offset >= current.size()) {
        current = argv_at(cursor.index);
        ++cursor.index;
        cursor.offset = 1;
    }
    const bool plus = rules.plus_options && !current.empty() && current.front() == '+';
    if ((!early || cursor.offset == 1) &&
        (current.size() < 2 || (current.front() != '-' && !plus) || current == "--")) {
        if (current == "--") {
            ++cursor.index;
        } else if (rules.advance == Advance::GroupEnd) {
            cursor.index = std::min(cursor.index, argv_count + 1);
        }
        cursor.offset = 1;
        return {GetoptsKind::End, {}, {}};
    }

    const char option = current[cursor.offset++];
    const std::string value = plus ? std::string("+") + option : std::string(1, option);
    const size_t pos = find_option(optstring, option, rules.colon_option);
    GetoptsKind kind = GetoptsKind::Unknown;
    if (pos != std::string::npos) {
        if (pos + 1 >= optstring.size() || optstring[pos + 1] != ':') {
            kind = GetoptsKind::Flag;
        } else if (cursor.offset < current.size()) {
            const auto argument = current.substr(cursor.offset);
            ++cursor.index;
            cursor.offset = 1;
            return {GetoptsKind::Argument, value, argument};
        } else if (cursor.index < argv_count) {
            const auto argument = argv_at(cursor.index);
            cursor.index += 2;
            cursor.offset = 1;
            return {GetoptsKind::Argument, value, argument};
        } else {
            kind = GetoptsKind::Missing;
        }
    }
    if (early) {
        ++cursor.index;
        if (kind == GetoptsKind::Missing) {
            cursor.offset = 1;
        }
    } else if (rules.advance == Advance::GroupEnd && cursor.offset >= current.size()) {
        ++cursor.index;
        cursor.offset = 1;
    }
    return {kind, value, {}};
}

int getopts_command(const std::vector<std::string>& args, Shell* shell) {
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

    auto* interpreter = shell->get_interpreter();
    const bool local = config::dialect_policy().builtin.local_getopts;
    const auto index = interpreter ? interpreter->get_variable_value("OPTIND")
                                   : cjsh_env::get_shell_variable_value("OPTIND");
    int optind = 1;
    int offset = 1;
    if (!numeric_utils::parse_int_strict(index, optind) || optind < 1) {
        optind = 1;
    }
    if (!numeric_utils::parse_int_strict(cjsh_env::get_shell_variable_value("GETOPTS_POS"),
                                         offset) ||
        offset < 1) {
        offset = 1;
    }
    flags::GetoptsCursor cursor{static_cast<size_t>(optind), static_cast<size_t>(offset)};
    GetoptsRules rules;
    if (local) {
        rules.advance = GetoptsRules::Advance::NextCall;
        rules.plus_options = true;
    }
    const auto result = scan_getopts(args, cursor, rules);

    const std::string& name = args[2];
    const bool silent = !args[1].empty() && args[1].front() == ':';
    const bool optarg_set =
        !local || (interpreter && interpreter->get_variable_manager().variable_is_set("OPTARG"));
    bool invalid_name = false;
    bool readonly = false;
    using Prefix = cjsh_env::TemporaryEnvAssignmentScope;
    const auto set_name = [&](const std::string& value) {
        if (!is_valid_identifier(name)) {
            invalid_name = true;
        } else if (!readonly_manager_can_assign(name, "getopts")) {
            readonly = true;
        } else {
            (void)Prefix::write_result(shell, name, value);
        }
    };
    const auto set_arg = [&](const std::string& value) {
        if (!optarg_set) {
            return;
        }
        if (!readonly_manager_can_assign("OPTARG", "getopts")) {
            readonly = true;
            return;
        }
        (void)Prefix::write_result(shell, "OPTARG", value);
    };
    const auto clear_arg = [&] {
        if (local) {
            set_arg("");
        } else if (!readonly_manager_can_assign("OPTARG", "getopts")) {
            readonly = true;
        } else {
            (void)cjsh_env::unset_shell_or_local_variable_value(shell, "OPTARG");
            Prefix::record_result("OPTARG", std::nullopt);
        }
    };
    const auto save = [&] {
        if (readonly_manager_can_assign("OPTIND", "getopts")) {
            (void)Prefix::write_result(shell, "OPTIND", std::to_string(cursor.index));
        }
        (void)cjsh_env::set_shell_variable_value("GETOPTS_POS", std::to_string(cursor.offset));
    };
    const auto report = [&](const std::string& message) {
        if (config::is_posix_mode() || local ||
            cjsh_env::get_shell_variable_value("OPTERR") != "0") {
            print_error(
                {ErrorType::INVALID_ARGUMENT, "getopts", message + result.option.back(), {}});
        }
    };
    if (result.kind == GetoptsKind::End) {
        save();
        if (!local) {
            clear_arg();
            set_name("?");
        }
    } else {
        set_name(result.kind == GetoptsKind::Unknown ? "?" : result.option);
        switch (result.kind) {
            case GetoptsKind::Unknown:
                if (silent) {
                    set_arg(result.option);
                } else {
                    clear_arg();
                    report("illegal option -- ");
                }
                break;
            case GetoptsKind::Missing:
                if (silent) {
                    set_name(":");
                    set_arg(result.option);
                } else {
                    report("option requires an argument -- ");
                    set_name("?");
                    clear_arg();
                }
                break;
            case GetoptsKind::Flag:
                clear_arg();
                break;
            case GetoptsKind::Argument:
                set_arg(result.argument);
                break;
            case GetoptsKind::End:
                break;
        }
        save();
    }
    if (invalid_name) {
        if (config::is_posix_mode()) {
            print_error(
                {ErrorType::INVALID_ARGUMENT, "getopts", name + ": invalid identifier", {}});
            return 2;
        }
        print_error(
            {ErrorType::INVALID_ARGUMENT, "getopts", "`" + name + "': not a valid identifier", {}});
        return 1;
    }
    if (readonly) {
        return 2;
    }
    return result.kind == GetoptsKind::End ? 1 : 0;
}
