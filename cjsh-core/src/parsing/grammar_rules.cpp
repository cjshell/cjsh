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
#include <charconv>
#include <cstddef>
#include <iterator>
#include <optional>
#include <string_view>
#include <system_error>

#include "shell.h"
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
    rules.reject_special_builtin_function = false;
    rules.reject_local_options = false;
    return rules;
}

GrammarRules grammar_rules(config::ShellDialect dialect, bool extended_glob) {
    GrammarRules rules{dialect};
    rules.arithmetic_subshell_with_separator = true;
    if (config::uses_posix_grammar(dialect)) {
        return rules;
    }
    rules.reject_in_loop_variable = (dialect == config::ShellDialect::Cjsh);
    rules.background_separator = dialect == config::ShellDialect::Zsh;
    rules.check_zsh_substitutions = dialect == config::ShellDialect::Zsh;
    rules.short_loops = dialect == config::ShellDialect::Zsh;
    rules.extended_glob = extended_glob;
    rules.condition_extended_glob = extended_glob && dialect == config::ShellDialect::Bash;
    rules.time_keyword = true;
    rules.named_descriptor = true;
    rules.quotes_in_double_quoted_parameter = true;
    rules.bracket_arithmetic = true;
    rules.control_escape_takes_quote = false;
    return enable_native_extensions(rules);
}

GrammarRules with_runtime_extensions(GrammarRules rules) {
    rules.runtime_extensions = true;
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
        rules.redirect_output_and_error = false;
        rules.ampersand_ends_command = true;
        rules.repeated_bang = false;
        rules.any_function_name = false;
        rules.coprocess = false;
    }
    // Bash requires an assignment builtin before an array operand.
    rules.array_literal_operand =
        rules.array_assignment && rules.dialect != config::ShellDialect::Bash;
    return rules;
}

ZshModifier zsh_modifier(std::string_view text) {
    ZshModifier result;
    if (text.empty() || text.front() != ':') {
        return {};
    }
    size_t pos = 1;
    while (pos < text.size()) {
        const auto ch = text[pos++];
        if (ch == 'w') {
            result.words = true;
        } else if (ch == 'g') {
            result.global = true;
        } else if (ch == 'f') {
            result.repeat = true;
        } else if ((ch == 'W' || ch == 'F') && pos < text.size()) {
            const auto end = text.find(text[pos], pos + 1);
            if (end == std::string_view::npos) {
                return {};
            }
            const auto argument = text.substr(pos + 1, end - pos - 1);
            if (ch == 'W') {
                result.words = true;
                result.separator = argument;
            } else {
                result.count = argument;
            }
            pos = end + 1;
        } else if (std::string_view("aAPchtreulqQs&").find(ch) != std::string_view::npos) {
            result.length = pos;
            result.operation = ch;
            return result;
        } else {
            return {};
        }
    }
    return {};
}

std::string_view zsh_parameter_flags(std::string_view& expr) {
    if (expr.size() < 3 || expr.front() != '(') {
        return {};
    }
    size_t end = 1;
    while (end < expr.size() && expr[end] != ')') {
        const char ch = expr[end++];
        if (ch == 'j' || ch == 's' || ch == 'Z' || ch == 'I') {
            if (end == expr.size()) {
                return {};
            }
            const auto close = expr.find(expr[end], end + 1);
            if (close == std::string_view::npos) {
                return {};
            }
            end = close + 1;
        } else if (ch == 'q' && end < expr.size() && (expr[end] == '-' || expr[end] == '+')) {
            ++end;
        } else if (std::string_view("t@kvPuULCoOqfzQVpMRSBENbniawW").find(ch) ==
                   std::string_view::npos) {
            return {};
        }
    }
    if (end == expr.size() || end == 1) {
        return {};
    }
    const auto flag = expr.substr(1, end - 1);
    expr.remove_prefix(end + 1);
    return flag;
}

// A Zsh numeric range is part of a word, even where '<' can start a redirection.
size_t zsh_number_pattern_size(std::string_view text) {
    if (text.empty() || text.front() != '<') {
        return 0;
    }
    const auto dash = text.find_first_not_of("0123456789", 1);
    if (dash == std::string_view::npos || text[dash] != '-') {
        return 0;
    }
    const auto end = text.find_first_not_of("0123456789", dash + 1);
    return end != std::string_view::npos && text[end] == '>' ? end + 1 : 0;
}

std::optional<ZshGlobQualifiers> zsh_glob_qualifiers(std::string_view suffix) {
    if (suffix.size() <= 2 || suffix.front() != '(' || suffix.back() != ')') {
        return std::nullopt;
    }
    suffix.remove_prefix(1);
    suffix.remove_suffix(1);
    ZshGlobQualifiers result;
    bool invert = false;
    bool follow = false;
    while (!suffix.empty()) {
        const char flag = suffix.front();
        if (flag == ':') {
            result.modifiers = suffix;
            break;
        }
        suffix.remove_prefix(1);
        switch (flag) {
            case '^':
                invert = !invert;
                break;
            case '-':
                follow = !follow;
                break;
            case 'D':
                result.dots = !invert;
                break;
            case 'N':
                result.nullglob = !invert;
                break;
            case 'n':
                result.numeric = !invert;
                break;
            case 'o':
            case 'O':
                if (suffix.empty() ||
                    std::string_view("nNm").find(suffix.front()) == std::string_view::npos) {
                    return std::nullopt;
                }
                result.order = suffix.front();
                result.reverse = result.order != 'N' && ((flag == 'O') != invert);
                suffix.remove_prefix(1);
                break;
            case '[': {
                const auto close = suffix.find(']');
                if (close == std::string_view::npos) {
                    return std::nullopt;
                }
                const auto range = suffix.substr(0, close);
                const auto comma = range.find(',');
                const auto index = [](std::string_view text, long long& value) {
                    if (text.empty()) {
                        return true;
                    }
                    const auto* end = text.data() + text.size();
                    const auto parsed = std::from_chars(text.data(), end, value);
                    return parsed.ec == std::errc{} && parsed.ptr == end;
                };
                if (range.empty() || !index(range.substr(0, comma), result.first)) {
                    return std::nullopt;
                }
                if (comma == std::string_view::npos) {
                    result.last = result.first;
                } else if (!index(range.substr(comma + 1), result.last)) {
                    return std::nullopt;
                }
                suffix.remove_prefix(close + 1);
                break;
            }
            default:
                if (std::string_view("./@*xF").find(flag) == std::string_view::npos) {
                    return std::nullopt;
                }
                result.filters.push_back({flag, invert, follow});
        }
    }
    return result;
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
    auto rules = grammar_rules(config::shell_dialect(), config::extglob_enabled);
    if (rules.dialect == config::ShellDialect::Zsh && shell) {
        rules.short_loops = shell->get_shell_option(ShellOption::ShortLoops);
        rules.short_repeat = shell->get_shell_option(ShellOption::ShortRepeat);
    }
    return rules;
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
    return (rules.dialect == config::ShellDialect::Zsh &&
            (word == "repeat" || word == "foreach" || word == "end")) ||
           (rules.double_bracket_test && (word == "[[" || word == "]]")) ||
           (rules.function_keyword && word == "function") ||
           (rules.select_loop && !config::uses_posix_grammar(rules.dialect) && word == "select");
}

bool is_keyword(std::string_view word, const GrammarRules& rules) {
    return is_reserved_word(word, rules) || (rules.time_keyword && word == "time") ||
           (rules.coprocess && word == "coproc");
}

}  // namespace syntax
