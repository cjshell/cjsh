/*
  grammar_rules.h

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

#ifndef CJSH_CORE_SRC_PARSING_GRAMMAR_RULES_H
#define CJSH_CORE_SRC_PARSING_GRAMMAR_RULES_H

#include <cstddef>
#include <string_view>

#include "shell_dialect.h"

namespace syntax {

// The parser uses the same extension flags for syntax checks and execution.
struct GrammarRules {
    config::ShellDialect dialect = config::ShellDialect::Posix;
    bool runtime_extensions = false;
    bool double_bracket_test = false;  // [[ expression ]]
    bool function_keyword = false;     // function name { list; }
    bool bracket_arithmetic = false;   // $[expression]
    bool arithmetic_command = false;   // (( expression )) and for (( ...; ...; ... ))
    bool coprocess = false;            // coproc [name] pipeline
    bool short_loops = false;
    bool short_repeat = false;
    bool brace_loop_body = false;            // for name in words; { list; }
    bool select_loop = false;                // select name in words; do list; done
    bool array_assignment = false;           // name=( words ), name+=value, name[i]=value
    bool here_string = false;                // <<< word
    bool pipe_stderr = false;                // |&
    bool redirect_output_and_error = false;  // &> and &>>
    // POSIX reads "a &> b" as "a &" and "> b". A syntax check reports the operator.
    bool ampersand_ends_command = false;
    bool process_substitution = false;                // <( list ) and >( list )
    bool case_continue_matching = false;              // ;;& (;& is in POSIX.1-2024)
    bool arithmetic_subshell_with_separator = false;  // $(( list; )) runs a subshell
    bool background_separator = false;  // an optional semicolon after a background operator
    bool auto_background = false;       // &^ and &^! after a command
    // Execution accepts an empty body before a closing keyword, as the legacy executor did.
    bool empty_compound_list = false;
    // Execution accepts name=( words ) as an operand of any command, as in OSH.
    bool array_literal_operand = false;
    // ${a[0]}, ${x:1:2}, ${x/a/b}, ${!x}, ${x^^}, ${x,,}, and ${x@Q}
    bool bash_parameter_operators = false;
    bool check_zsh_substitutions = false;
    bool comments = true;
    bool repeated_bang = false;            // ! ! pipeline
    bool any_function_name = false;        // name-with-dashes() ... (POSIX requires a name)
    bool reject_in_loop_variable = false;  // for in in words: a likely typo
    bool extended_glob = false;            // @( ... ) and the other extglob groups
    // In [[ ]], !( starts an extglob group and not a negated condition.
    bool condition_extended_glob = false;
    bool time_keyword = false;      // time [-p] pipeline
    bool named_descriptor = false;  // {name}>file
    // In "${name-word}", a single quote is a quote character. POSIX quotes only
    // after the pattern operators # and %.
    bool quotes_in_double_quoted_parameter = false;
    // A function name must not be a special builtin, such as eval() { ...; }.
    bool reject_special_builtin_function = true;
    // POSIX mode accepts local NAME and local NAME=VALUE, but no option of local.
    bool reject_local_options = true;
    // In $'...', \c takes the next character, even a quote: $'\c'' is one string.
    bool control_escape_takes_quote = true;
};

GrammarRules grammar_rules(config::ShellDialect dialect, bool extended_glob);

// Execution recognizes extensions so the runtime validator can report them.
// The dialect still determines quoting and the meaning of ordinary words.
GrammarRules with_runtime_extensions(GrammarRules rules);

// The rules for the current dialect and extglob option.
GrammarRules current_grammar_rules();
struct ZshModifier {
    std::string_view separator;
    std::string_view count;
    size_t length = 0;
    char operation = 0;
    bool global = false;
    bool words = false;
    bool repeat = false;
};

ZshModifier zsh_modifier(std::string_view text);
// Read a parenthesized flag list. Leave the parameter name at the start of expr.
std::string_view zsh_parameter_flags(std::string_view& expr);
inline size_t zsh_split_prefix(std::string_view expr) {
    if (expr.size() < 2 || expr.front() != '=') {
        return 0;
    }
    return expr[1] == '=' ? 2 : 1;
}
bool is_zsh_glob_qualifier(std::string_view suffix);
size_t zsh_number_pattern_size(std::string_view text);
inline bool may_have_zsh_pattern(std::string_view text) {
    return config::dialect_policy().zsh_globbing &&
           text.find_first_of("<#^~") != std::string_view::npos;
}
bool has_zsh_ksh_glob_operator(std::string_view text);
bool has_zsh_unclosed_glob_bracket(std::string_view text);

// The reserved words of the grammar. Use this list for parsing, alias expansion, and type.
// The operators of a [[ ]] command.
bool is_condition_unary_operator(std::string_view word);
bool is_condition_binary_operator(std::string_view word);
bool is_reserved_word(std::string_view word, const GrammarRules& rules);

// A reserved word, or a keyword that starts a pipeline: time, and coproc in native mode.
bool is_keyword(std::string_view word, const GrammarRules& rules);

}  // namespace syntax

#endif
