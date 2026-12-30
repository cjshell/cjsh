/*
  double_bracket_command.cpp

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

#include "double_bracket_command.h"

#include "error_out.h"
#include "interpreter.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"
#include "test_expression_utils.h"

#include <regex.h>
#include <cstddef>
#include <string>
#include <vector>
#include "dialect_options.h"

bool evaluate_unary_condition(const std::string& op, const std::string& operand) {
    if (op == "-o") {
        if (operand == "history") {
            return config::interactive_mode && config::history_enabled;
        }
        if (const auto* mapping = config::active_profile().options) {
            const auto entry = mapping->by_name(operand);
            return entry && shell && shell->get_shell_option(entry->option) != entry->inverted;
        }

        const auto option = parse_shell_option(operand);
        return option && shell && shell->get_shell_option(*option);
    }
    auto* interpreter = shell ? shell->get_interpreter() : nullptr;
    if (op == "-v") {
        return interpreter != nullptr ? interpreter->get_variable_manager().variable_is_set(operand)
                                      : cjsh_env::shell_variable_is_set(operand);
    }
    if (op == "-R") {
        return interpreter != nullptr && interpreter->get_variable_manager().is_nameref(operand);
    }
    return test_expression_utils::evaluate_unary_operator(op, operand);
}

int match_regular_expression(const std::string& text, const std::string& expression) {
    const auto& rules = config::active_profile().regex;
    const bool nocasematch = shell && (shell->get_shell_option(rules.case_option) !=
                                       (rules.case_option == ShellOption::CaseMatch));
    auto* interpreter = shell ? shell->get_interpreter() : nullptr;
    if (interpreter && rules.capture_array) {
        (void)interpreter->get_variable_manager().unset_variable(rules.capture_array);
    }
    struct RegexGuard {
        regex_t value{};
        bool compiled = false;
        ~RegexGuard() {
            if (compiled) {
                regfree(&value);
            }
        }
    } regex;
    const int regex_flags = REG_EXTENDED | (nocasematch ? REG_ICASE : 0);
    if (regcomp(&regex.value, expression.c_str(), regex_flags) != 0) {
        if (rules.report_errors) {
            print_error({ErrorType::INVALID_ARGUMENT, "[[", "invalid regular expression", {}});
        }
        return rules.error_status;
    }
    regex.compiled = true;
    std::vector<regmatch_t> matches(regex.value.re_nsub + 1);
    const int matched = regexec(&regex.value, text.c_str(), matches.size(), matches.data(), 0);
    if (matched == 0 && interpreter) {
        std::vector<std::string> captures;
        captures.reserve(matches.size());
        for (const auto& match : matches) {
            captures.push_back(match.rm_so < 0
                                   ? std::string()
                                   : text.substr(static_cast<size_t>(match.rm_so),
                                                 static_cast<size_t>(match.rm_eo - match.rm_so)));
        }
        auto& variables = interpreter->get_variable_manager();
        if (rules.store_match) {
            rules.store_match(variables, captures, text, static_cast<size_t>(matches.front().rm_so),
                              static_cast<size_t>(matches.front().rm_eo));
        } else if (rules.capture_array) {
            (void)variables.set_indexed_array_elements(rules.capture_array, captures, true);
        }
    }
    return matched == 0 ? 0 : 1;
}
