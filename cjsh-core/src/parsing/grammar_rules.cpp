/*
  grammar_rules.cpp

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

#include "grammar_rules.h"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <string_view>

#include "shell_dialect.h"
#include "shell_env.h"

namespace syntax {

static GrammarRules enable_native_extensions(GrammarRules rules) {
    rules.double_bracket_test = true;
    rules.function_keyword = true;
    rules.arithmetic_command = true;
    rules.brace_loop_body = true;
    rules.select_loop = true;
    rules.coprocess = true;
    rules.array_assignment = true;
    rules.here_string = true;
    rules.pipe_stderr = true;
    rules.redirect_output_and_error = true;
    rules.process_substitution = true;
    rules.case_continue_matching = true;
    rules.repeated_bang = true;
    rules.any_function_name = true;
    // The POSIX runtime validator needs the operator to report POSIX012.
    rules.auto_background =
        rules.dialect == config::ShellDialect::Cjsh || config::uses_posix_grammar(rules.dialect);
    rules.bash_parameter_operators = true;
    rules.reject_special_builtin_function = rules.dialect == config::ShellDialect::Dash;
    rules.reject_local_options = false;
    return rules;
}

GrammarRules grammar_rules(config::ShellDialect dialect, bool extended_glob) {
    GrammarRules rules{dialect};
    rules.arithmetic_subshell_with_separator = true;
    rules.case_fallthrough = dialect != config::ShellDialect::Dash;
    if (config::uses_posix_grammar(dialect)) {
        return rules;
    }
    rules.reject_in_loop_variable = (dialect == config::ShellDialect::Cjsh);
    rules.check_zsh_substitutions = dialect == config::ShellDialect::Zsh;
    // ksh93 -n permits a command operand that execution checks after alias expansion.
    rules.array_literal_operand = dialect == config::ShellDialect::Ksh93;
    rules.extended_glob = extended_glob;
    rules.condition_extended_glob = extended_glob && dialect == config::ShellDialect::Bash;
    rules.time_keyword = true;
    rules.named_descriptor = true;
    rules.quotes_in_double_quoted_parameter = true;
    rules.bracket_arithmetic = dialect != config::ShellDialect::Ksh93;
    rules.control_escape_takes_quote = false;
    return enable_native_extensions(rules);
}

GrammarRules with_runtime_extensions(GrammarRules rules) {
    // Zsh defers bad substitutions until the command actually expands the word.
    rules.check_zsh_substitutions = false;
    rules.arithmetic_subshell_with_separator = true;
    if (rules.dialect == config::ShellDialect::Cjsh) {
        rules.background_separator = true;
        rules.empty_compound_list = true;
    }
    rules.time_keyword = !config::uses_posix_grammar(rules.dialect);
    // Execution reads extglob groups in both dialects. Expansion checks the option.
    rules.extended_glob = true;
    rules = enable_native_extensions(rules);
    if (config::uses_posix_grammar(rules.dialect)) {
        rules.double_bracket_test = rules.dialect != config::ShellDialect::Dash;
        rules.array_assignment = rules.dialect != config::ShellDialect::Dash;
        rules.extended_glob = rules.dialect != config::ShellDialect::Dash;
        rules.function_keyword = rules.dialect != config::ShellDialect::Dash;
        rules.redirect_output_and_error = false;
        rules.ampersand_ends_command = true;
        rules.repeated_bang = false;
        rules.any_function_name = false;
        rules.coprocess = false;
    }
    // Bash and ksh93 require an assignment builtin before an array operand.
    rules.array_literal_operand = rules.array_assignment &&
                                  rules.dialect != config::ShellDialect::Bash &&
                                  rules.dialect != config::ShellDialect::Ksh93;
    return rules;
}

bool is_zsh_glob_qualifier(std::string_view suffix) {
    return suffix.size() > 2 && suffix.front() == '(' && suffix.back() == ')' &&
           suffix.substr(1, suffix.size() - 2).find_first_not_of("./@*xDN") ==
               std::string_view::npos;
}

bool has_zsh_ksh_glob_operator(std::string_view text) {
    bool escaped = false;
    for (size_t i = 0; i < text.size(); ++i) {
        if (escaped) {
            escaped = false;
        } else if (text[i] == '\\') {
            escaped = true;
        } else if (i + 1 < text.size() && text[i + 1] == '(' &&
                   std::string_view("?*+@!").find(text[i]) != std::string_view::npos &&
                   !is_zsh_glob_qualifier(text.substr(i + 1))) {
            return true;
        }
    }
    return false;
}

bool has_zsh_unclosed_glob_bracket(std::string_view text) {
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\\') {
            ++i;
        } else if (text[i] == '[') {
            size_t close = i + 1;
            if (close < text.size() && (text[close] == '!' || text[close] == '^')) {
                ++close;
            }
            if (close < text.size() && text[close] == ']') {
                ++close;
            }
            while (close < text.size()) {
                if (text[close] == '\\' && close + 1 < text.size()) {
                    ++close;
                } else if (text[close] == ']') {
                    break;
                }
                ++close;
            }
            if (close == text.size()) {
                return true;
            }
            i = close;
        }
    }
    return false;
}

GrammarRules current_grammar_rules() {
    return grammar_rules(config::shell_dialect(), config::extglob_enabled);
}

bool is_condition_unary_operator(std::string_view word) {
    return word.size() == 2 && word[0] == '-' &&
           std::string_view("abcdefghknoprstuvwxzGLOSNR").find(word[1]) != std::string_view::npos;
}

bool is_condition_binary_operator(std::string_view word) {
    static constexpr std::string_view kOperators[] = {"=",   "==",  "!=",  "=~",  "<",
                                                      ">",   "-nt", "-ot", "-ef", "-eq",
                                                      "-ne", "-lt", "-le", "-gt", "-ge"};
    return std::find(std::begin(kOperators), std::end(kOperators), word) != std::end(kOperators);
}

bool is_reserved_word(std::string_view word, const GrammarRules& rules) {
    static constexpr std::string_view kPosixReservedWords[] = {
        "!",    "{",  "}",   "case", "do", "done", "elif",  "else",
        "esac", "fi", "for", "if",   "in", "then", "until", "while"};
    for (std::string_view reserved : kPosixReservedWords) {
        if (word == reserved) {
            return true;
        }
    }
    return (rules.double_bracket_test && (word == "[[" || word == "]]")) ||
           (rules.function_keyword && word == "function") ||
           (rules.select_loop && !config::uses_posix_grammar(rules.dialect) && word == "select");
}

bool is_keyword(std::string_view word, const GrammarRules& rules) {
    return is_reserved_word(word, rules) || (rules.time_keyword && word == "time") ||
           (rules.coprocess && word == "coproc");
}

}  // namespace syntax
