/*
  grammar_rules.cpp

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

#include "grammar_rules.h"

#include <algorithm>
#include <cstring>
#include <iterator>
#include <string_view>
#include <type_traits>

#include "dialect_syntax.h"

#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"

namespace syntax {

bool same_grammar(const GrammarRules& left, const GrammarRules& right) {
    // Compare only the flags as bytes. Padding before the provider pointers can differ.
    static_assert(std::has_unique_object_representations_v<GrammarFlags>);
    const GrammarFlags& a = left;
    const GrammarFlags& b = right;
    return left.dialect == right.dialect && left.parameter_syntax == right.parameter_syntax &&
           left.word_ending_operator == right.word_ending_operator &&
           left.pattern_syntax == right.pattern_syntax && left.validation == right.validation &&
           std::memcmp(&a, &b, sizeof(GrammarFlags)) == 0;
}

GrammarRules grammar_rules(config::ShellDialect dialect, bool extended_glob) {
    auto rules = config::dialect_profile(dialect).grammar;
    rules.arithmetic_subshell_with_separator = true;
    rules.extended_glob = rules.extended_glob && extended_glob;
    rules.condition_extended_glob = rules.condition_extended_glob && extended_glob;
    return rules;
}

GrammarRules with_runtime_extensions(GrammarRules rules) {
    rules.runtime_extensions = true;
    // Zsh defers bad substitutions until the command actually expands the word.
    rules.check_zsh_substitutions = false;
    rules.arithmetic_subshell_with_separator = true;
    if (rules.relaxed_compound_lists) {
        rules.background_separator = true;
        rules.empty_compound_list = true;
    }
    // Execution reads extglob groups in both dialects. Expansion checks the option.
    rules.extended_glob = rules.extended_glob || rules.diagnose_extensions;
    if (rules.validation) {
        rules.validation->prepare_execution(rules);
    }
    // Bash requires an assignment builtin before an array operand.
    rules.array_literal_operand = rules.array_assignment && !rules.require_assignment_builtin;
    return rules;
}

GrammarRules current_grammar_rules() {
    auto rules = grammar_rules(config::shell_dialect(), config::extglob_enabled);
    if (rules.zsh_loops && shell) {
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
    return (rules.zsh_loops && (word == "repeat" || word == "foreach" || word == "end")) ||
           (rules.double_bracket_test && (word == "[[" || word == "]]")) ||
           (rules.function_keyword && word == "function") ||
           (rules.select_loop && !rules.posix && word == "select");
}

bool is_keyword(std::string_view word, const GrammarRules& rules) {
    return is_reserved_word(word, rules) || (rules.time_keyword && word == "time") ||
           (rules.coprocess && word == "coproc");
}

}  // namespace syntax
