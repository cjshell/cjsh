/*
  tree_executor_internal.h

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

#ifndef CJSH_CORE_SRC_INTERPRETER_TREE_EXECUTOR_INTERNAL_H
#define CJSH_CORE_SRC_INTERPRETER_TREE_EXECUTOR_INTERNAL_H

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "grammar_rules.h"
#include "interpreter.h"
#include "parameter_expansion_evaluator.h"
#include "parser.h"
#include "parser_utils.h"
#include "pattern_matcher.h"
#include "shell_dialect.h"
#include "syntax_tree.h"
#include "variable_manager.h"

// A native ${name[@]}, ${name[*]}, ${!name[@]}, ${!name[*]}, ${!prefix@}, or ${!prefix*}:
// one value for each element, key, or matching variable name.
struct ShellScriptInterpreter::ArrayFields {
    ArrayFields(std::string parameter, bool use_keys, bool as_star, std::string_view op,
                bool prefix)
        : name(std::move(parameter)),
          operation(op),
          keys(use_keys),
          star(as_star),
          prefix_names(prefix) {
    }

    std::string name;
    std::string_view operation;
    std::string_view quote;
    std::string split_separator;
    std::optional<std::string_view> lex;
    std::optional<std::string> join;
    bool keys;
    bool star;
    bool prefix_names;
    bool unique = false;
    char case_transform = '\0';
    bool split_enabled = false;
    bool sort = false;
    bool reverse_sort = false;
    bool numeric_sort = false;
    bool ignore_case = false;
    bool index_order = false;
    ZshMatchOptions match;
    std::string_view occurrence;
    bool key_values = false;
    bool preserve_empty = false;
    bool nested = false;
    bool measure = false;
    char words = '\0';
    bool indirect_value = false;
    bool parameter_type = false;
    bool implicit_element = false;
    bool unquote = false;
    bool visible = false;
    bool flagged = false;
    bool join_quoted = false;
};

namespace cjsh::tree_detail {

struct PosixTreeIssue {
    std::string code;
    std::string message;
};

std::optional<PosixTreeIssue> posix_tree_issue(const syntax::List& list, std::string_view source,
                                               bool check_execution);
std::optional<PosixTreeIssue> posix_pipeline_issue(const syntax::Pipeline& pipeline,
                                                   std::string_view source, bool check_execution,
                                                   bool check_builtins = true);

std::string here_document_body(std::string_view source, const syntax::HereDocument& document);
CommandRedirectionType tree_redirection_type(const syntax::Redirection& redirect);
std::string arithmetic_text(std::string_view source, size_t begin, size_t end);
std::string substitution_output(std::string value);

inline bool part_has_process_substitution(const syntax::WordPart& part) {
    return part.kind == syntax::WordPartKind::ProcessSubstitution ||
           std::any_of(part.parts().begin(), part.parts().end(), part_has_process_substitution);
}

inline bool word_has_process_substitution(const syntax::Word& word) {
    return std::any_of(word.parts.begin(), word.parts.end(), part_has_process_substitution);
}

inline bool parse_fast_signed_decimal(std::string_view text, long long& out) {
    const size_t len = text.size();
    if (len == 0) {
        return false;
    }
    size_t pos = 0;
    bool negative = false;
    if (text[0] == '-') {
        negative = true;
        pos = 1;
        if (pos == len) {
            return false;
        }
    }
    const size_t digits = len - pos;
    if (digits > 18) {
        return false;
    }
    long long value = 0;
    for (size_t i = pos; i < len; ++i) {
        const char ch = text[i];
        if (ch < '0' || ch > '9') {
            return false;
        }
        value = value * 10 + (ch - '0');
    }
    out = negative ? -value : value;
    return true;
}

// True for a word that is one <( ) or >( ).
inline bool process_substitution(const syntax::Word& word) {
    return word.parts.size() == 1 &&
           word.parts.front().kind == syntax::WordPartKind::ProcessSubstitution;
}

// The text that an Escape part gives. A line continuation gives nothing. A backslash at the
// end of the input gives a backslash, as in Bash.
inline std::string_view escape_value(std::string_view text) {
    if (text.size() < 2) {
        return text;
    }
    return text[1] == '\n' ? std::string_view() : text.substr(1);
}

inline bool extract_plain_param_name(const syntax::WordPart& part, std::string_view source,
                                     std::string_view& out_name) {
    if (part.kind != syntax::WordPartKind::Parameter || !part.generated_text().empty()) {
        return false;
    }
    const std::string_view raw = source.substr(part.span.begin, part.span.end - part.span.begin);
    if (raw.size() < 2 || raw[0] != '$') {
        return false;
    }
    std::string_view inner;
    if (raw[1] == '{') {
        if (raw.size() < 4 || raw.back() != '}') {
            return false;
        }
        inner = raw.substr(2, raw.size() - 3);
    } else {
        inner = raw.substr(1);
    }
    if (!is_valid_identifier(inner)) {
        return false;
    }
    out_name = inner;
    return true;
}

// Built-in dynamic variables that are always set even under set -u.
inline bool is_dynamic_parameter(std::string_view name) {
    if (name == "PPID" || name == "LINENO" || name == "OPTIND") {
        return true;
    }
    const auto policy = config::dialect_policy();
    if (!policy.extended_dynamic_vars) {
        return false;
    }
    if (name == "RANDOM") {
        return policy.dynamic_random;
    }

    if (policy.zsh_dynamic_vars) {
        return name == "ZSH_SUBSHELL" || name == "SECONDS" || name == "HISTCMD" || name == "UID" ||
               name == "EUID" || name == "GID" || name == "EGID" || name == "OSTYPE" ||
               name == "MACHTYPE";
    }
    if (name == "BASHPID" || name == "BASH_SUBSHELL" || name == "SHELLOPTS" || name == "BASHOPTS" ||
        name == "BASH_COMMAND" || name == "BASH_VERSINFO") {
        return policy.bash_dynamic_vars;
    }
    return name == "SRANDOM" || name == "SECONDS" || name == "EPOCHSECONDS" ||
           name == "EPOCHREALTIME" || name == "HISTCMD" || name == "DIRSTACK" || name == "UID" ||
           name == "EUID" || name == "OSTYPE" || name == "HOSTTYPE" || name == "MACHTYPE";
}

struct TildePrefix {
    std::string text;
    size_t suffix_part = 0;
    size_t suffix_offset = 0;
};

std::optional<TildePrefix> tilde_prefix(const syntax::Word& word, std::string_view source);
syntax::Word word_after_tilde_prefix(const syntax::Word& word, const TildePrefix& prefix);
std::optional<std::string> tilde_home(std::string_view prefix, bool slash_follows = false);
std::optional<std::string> tilde_home(const TildePrefix& prefix, std::string_view source);
void check_parameter_set(std::string_view name);

inline bool scalar_special_parameter(std::string_view name) {
    return name == "*" || name == "$" || name == "!" || name == "-";
}

// True for the name of a parameter that a plain $name or ${name} reads directly.
inline bool is_plain_parameter(std::string_view name) {
    if (name.empty()) {
        return false;
    }
    if (std::all_of(name.begin(), name.end(),
                    [](char ch) { return std::isdigit(static_cast<unsigned char>(ch)) != 0; })) {
        return true;
    }
    if (name == "?" || name == "#" || scalar_special_parameter(name)) {
        return true;
    }
    return is_valid_identifier(name);
}

inline size_t parameter_open_brace(std::string_view text) {
    size_t pos = 1;
    while (pos + 1 < text.size() && text[pos] == '\\' && text[pos + 1] == '\n') {
        pos += 2;
    }
    return pos < text.size() && text[pos] == '{' ? pos : std::string_view::npos;
}

inline std::string_view parameter_name(std::string_view text) {
    const size_t brace = parameter_open_brace(text);
    return brace != std::string_view::npos && text.size() > brace + 1
               ? text.substr(brace + 1, text.size() - brace - 2)
               : text.substr(1);
}

inline std::optional<char> zsh_associative_quote(std::string_view source_key) {
    if (source_key.size() >= 2 && ((source_key.front() == '\'' && source_key.back() == '\'') ||
                                   (source_key.front() == '"' && source_key.back() == '"'))) {
        return source_key.front();
    }
    return std::nullopt;
}

inline bool word_part_has_expansion(const syntax::WordPart& part) {
    switch (part.kind) {
        case syntax::WordPartKind::Parameter:
        case syntax::WordPartKind::Arithmetic:
        case syntax::WordPartKind::CommandSubstitution:
        case syntax::WordPartKind::Backquote:
        case syntax::WordPartKind::ProcessSubstitution:
            return true;
        default:
            return std::any_of(part.parts().begin(), part.parts().end(), word_part_has_expansion);
    }
}

inline void append_word_range(syntax::Word& out, const syntax::Word& word, size_t begin,
                              size_t end) {
    for (const auto& part : word.parts) {
        const size_t first = std::max(begin, part.span.begin);
        const size_t last = std::min(end, part.span.end);
        if (first < last) {
            out.parts.push_back(part);
            out.parts.back().span = {first, last};
        }
    }
}

// The number of newlines in source between begin and end.
inline size_t count_lines(std::string_view source, size_t begin, size_t end) {
    size_t count = 0;
    const char* ptr = source.data() + begin;
    const char* const stop = source.data() + end;
    while (ptr < stop) {
        const void* nl = std::memchr(ptr, '\n', static_cast<size_t>(stop - ptr));
        if (nl == nullptr) {
            break;
        }
        ++count;
        ptr = static_cast<const char*>(nl) + 1;
    }
    return count;
}

struct JoinedParameterSource {
    std::string text;
    std::vector<size_t> raw_offsets;
    size_t raw_offset(size_t logical_offset) const {
        return logical_offset < raw_offsets.size() ? raw_offsets[logical_offset]
                                                   : raw_offsets.back();
    }
};

syntax::ZshParameterPrefix zsh_expansion_prefix(std::string_view name);
std::vector<std::string> split_expansion(std::string_view text, std::string_view ifs);
std::optional<JoinedParameterSource> joined_parameter_source(std::string_view text);
bool posix_parameter_supported(std::string_view expression);

using ArrayFields = ShellScriptInterpreter::ArrayFields;

std::optional<ArrayFields> nameref_array_fields(const VariableManager& variables,
                                                std::string_view name);
std::optional<ArrayFields> posix_positional_test_fields(std::string_view text);
bool is_array_slice(std::string_view operation);
std::vector<std::string> array_values(const VariableManager& variables, const ArrayFields& array);

inline constexpr std::string_view kZshPatternCharacters = "*?[]()|\\#~^<>";

std::string expand_zsh_associative_key(std::string_view source_key, std::string expanded_key);
std::string_view zsh_search_flags(std::string_view key);
std::vector<std::string> zsh_search(const VariableManager& variables, const PatternMatcher& matcher,
                                    const ArrayFields& array, std::string_view key,
                                    std::optional<size_t>* position = nullptr);
bool is_zsh_modifier(std::string_view operation);
std::optional<std::string> zsh_equals_expansion(std::string_view value, bool delimited = false);
size_t zsh_word_count(const ArrayFields& array, const std::vector<std::string>& values);
void set_zsh_array_flags(ArrayFields& array, std::string_view flags, bool associative);
void apply_zsh_array_flags(const ArrayFields& array, std::vector<std::string>& values, bool quoted);

// Zsh treats &! and &| as the same background operator.
inline std::string_view background_terminator(const syntax::ListItem& item,
                                              std::string_view source) {
    if (item.span.end <= item.and_or.span.end) {
        return {};
    }
    if (item.disowned) {
        return "&|";
    }
    std::string_view rest =
        source.substr(item.and_or.span.end, item.span.end - item.and_or.span.end);
    if (rest.find('&') == std::string_view::npos) {
        return {};
    }
    for (const std::string_view op : {"&^!", "&^", "&"}) {
        if (rest.find(op) != std::string_view::npos) {
            return op;
        }
    }
    return {};
}

}  // namespace cjsh::tree_detail

#endif
