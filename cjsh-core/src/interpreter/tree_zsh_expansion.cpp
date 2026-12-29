/*
  tree_zsh_expansion.cpp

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

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "cjsh_filesystem.h"
#include "grammar_rules.h"
#include "interpreter_error.h"
#include "parser_utils.h"
#include "pattern_matcher.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"
#include "string_utils.h"
#include "syntax_tree.h"
#include "tree_executor_internal.h"
#include "variable_manager.h"
#include "word_scanner.h"

namespace cjsh::tree_detail {

namespace {

std::string unquote_zsh_parameter(const std::string& value);

std::string zsh_absolute_path(const std::string& value, char modifier) {
    if (value.empty() && modifier != 'P') {
        return {};
    }
    namespace fs = std::filesystem;
    fs::path path(value);
    if (path.is_relative()) {
        path = fs::path(cjsh_filesystem::safe_current_directory()) / path;
    }
    if (modifier != 'P') {
        path = path.lexically_normal();
        if (!path.has_filename() && path != path.root_path()) {
            path = path.parent_path();
        }
        if (modifier == 'a') {
            return path.string();
        }
    }
    // Resolve only the existing prefix. :P preserves unresolved components in the suffix.
    std::error_code error;
    auto prefix = path;
    while (!prefix.empty()) {
        auto resolved = fs::canonical(prefix, error);
        if (!error) {
            auto suffix = path.string().substr(prefix.string().size());
            if (resolved == resolved.root_path() && !suffix.empty() && suffix.front() == '/') {
                return suffix;
            }
            return resolved.string() + suffix;
        }
        if (prefix == prefix.root_path()) {
            break;
        }
        prefix = prefix.parent_path();
    }
    return path.string();
}

std::string zsh_path_components(std::string value, char operation, size_t count) {
    if (operation == 'h' && count != 0) {
        size_t end = 0;
        if (!value.empty() && value.front() == '/' && --count == 0) {
            return "/";
        }
        while (count-- != 0) {
            const auto start = value.find_first_not_of('/', end);
            if (start == std::string::npos) {
                return value;
            }
            end = value.find('/', start);
            if (end == std::string::npos ||
                value.find_first_not_of('/', end) == std::string::npos) {
                return value;
            }
        }
        return value.substr(0, end);
    }
    const auto last = value.find_last_not_of('/');
    if (last == std::string::npos) {
        return operation == 't' ? "" : value.empty() ? "." : "/";
    }
    size_t pos = last;
    for (size_t i = 0; i < std::max<size_t>(1, count); ++i) {
        const auto slash = value.rfind('/', pos);
        if (slash == std::string::npos) {
            return operation == 'h' ? "." : value.substr(0, last + 1);
        }
        if (operation == 't' && i + 1 >= count) {
            return value.substr(slash + 1, last - slash);
        }
        pos = value.find_last_not_of('/', slash);
        if (pos == std::string::npos) {
            return operation == 'h' ? "/" : value.substr(0, last + 1);
        }
    }
    return value.substr(0, pos + 1);
}

std::string apply_zsh_modifier(std::string value, const syntax::ZshModifier& modifier,
                               std::string_view& modifiers) {
    const auto op = modifier.operation;
    const auto slash = value.rfind('/');
    const auto dot = value.rfind('.');
    const bool extension = dot != std::string::npos && (slash == std::string::npos || dot > slash);
    switch (op) {
        case 'h':
        case 't': {
            size_t count = 0;
            const auto digits =
                std::min(modifiers.size(), modifiers.find_first_not_of("0123456789"));
            if (digits != 0) {
                const auto result =
                    std::from_chars(modifiers.data(), modifiers.data() + digits, count);
                if (result.ec != std::errc{}) {
                    throw InterpreterError("invalid path component count",
                                           InterpreterError::Kind::Parameter);
                }
                modifiers.remove_prefix(digits);
            }
            value = zsh_path_components(std::move(value), op, count);
            break;
        }
        case 'a':
        case 'A':
        case 'P':
            value = zsh_absolute_path(value, op);
            break;
        case 'c':
            if (auto path = cjsh_filesystem::resolve_executable_readonly(value); !path.empty()) {
                value = std::move(path);
            }
            break;
        case 'q':
            value = cjsh_env::quote_backslash_value(value);
            break;
        case 'Q':
            value = unquote_zsh_parameter(value);
            break;
        case 'r':
            if (extension) {
                value.resize(dot);
            }
            break;
        case 'e':
            value = extension ? value.substr(dot + 1) : "";
            break;
        case 'u':
            value = string_utils::to_upper_copy(std::move(value));
            break;
        case 'l':
            value = string_utils::to_lower_copy(std::move(value));
            break;
        case 's':
        case '&': {
            auto& state = shell->zsh;
            if (op == 's') {
                if (modifiers.empty()) {
                    throw InterpreterError("missing substitution delimiter",
                                           InterpreterError::Kind::Parameter);
                }
                const auto delimiter = modifiers.front();
                modifiers.remove_prefix(1);
                const auto field = [&](bool required) {
                    std::string text;
                    while (!modifiers.empty()) {
                        char ch = modifiers.front();
                        modifiers.remove_prefix(1);
                        if (ch == delimiter) {
                            return text;
                        }
                        if (ch == '\\' && !modifiers.empty()) {
                            ch = modifiers.front();
                            modifiers.remove_prefix(1);
                        } else if (!required && ch == '&') {
                            text += state.substitution_pattern;
                            continue;
                        }
                        text += ch;
                    }
                    if (required) {
                        throw InterpreterError("missing substitution delimiter",
                                               InterpreterError::Kind::Parameter);
                    }
                    return text;
                };
                auto pattern = field(true);
                if (!pattern.empty()) {
                    state.substitution_pattern = std::move(pattern);
                } else if (state.substitution_pattern.empty()) {
                    throw InterpreterError("no previous substitution",
                                           InterpreterError::Kind::Parameter);
                }
                state.substitution_replacement = field(false);
            }
            const auto& from = state.substitution_pattern;
            const auto& to = state.substitution_replacement;
            if (!from.empty()) {
                size_t pos = 0;
                while ((pos = value.find(from, pos)) != std::string::npos) {
                    value.replace(pos, from.size(), to);
                    if (!modifier.global) {
                        break;
                    }
                    pos += to.size();
                }
            }
            break;
        }
        default:
            throw InterpreterError("invalid Zsh modifier", InterpreterError::Kind::Parameter);
    }
    return value;
}

std::string quote_zsh_parameter(const std::string& value, std::string_view flag) {
    if (flag == "b") {
        std::string result;
        for (const char ch : value) {
            if (kZshPatternCharacters.find(ch) != std::string_view::npos) {
                result += '\\';
            }
            result += ch;
        }
        return result;
    }
    if (flag == "qqqq") {
        return cjsh_env::quote_ansi_value(value, cjsh_env::AnsiQuoteStyle::Zsh);
    }
    if (flag == "q+") {
        if (cjsh_env::value_needs_ansi_quote(value)) {
            return cjsh_env::quote_ansi_value(value, cjsh_env::AnsiQuoteStyle::ZshReadable);
        }
        if (value.empty() ||
            value.find_first_of(" '\"\\|&;()<>{}*[?]^$`#~=") != std::string::npos) {
            return cjsh_env::quote_single_value(value);
        }
        return value;
    }
    if (flag == "q") {
        return cjsh_env::quote_backslash_value(value);
    }
    if (flag == "qq") {
        return cjsh_env::quote_shell_value(value);
    }
    if (flag == "qqq") {
        std::string result = "\"";
        for (char ch : value) {
            if (ch == '"' || ch == '\\' || ch == '$' || ch == '\x60') {
                result += '\\';
            }
            result += ch;
        }
        return result + '"';
    }
    if (flag != "q-") {
        throw InterpreterError("invalid quoting flag", InterpreterError::Kind::Parameter);
    }
    if (value.empty()) {
        return "''";
    }
    std::string result;
    size_t start = 0;
    while (start < value.size()) {
        const size_t end = value.find('\'', start);
        const auto segment = value.substr(start, end - start);
        if (!segment.empty()) {
            result += cjsh_env::quote_backslash_value(segment) == segment
                          ? segment
                          : cjsh_env::quote_shell_value(segment);
        }
        if (end == std::string::npos) {
            break;
        }
        result += "\\'";
        start = end + 1;
    }
    return result;
}

// The z and Q flags read shell syntax as data. Neither flag evaluates a substitution.
void lex_zsh_parameter(std::string_view value, std::string_view options,
                       std::vector<std::string>& words) {
    auto rules = syntax::current_grammar_rules();
    rules.comments = options.find_first_of("cC") != std::string_view::npos;
    const auto scan = syntax::scan_words(value, rules);
    const bool keep_comments = options.find('c') != std::string_view::npos;
    const bool keep_newlines = options.find('n') == std::string_view::npos;
    size_t region = 0;
    const auto comments_before = [&](size_t begin, size_t limit) {
        while (region < scan.regions.size() && scan.regions[region].span.begin < limit) {
            const auto& item = scan.regions[region++];
            if (item.kind == syntax::RegionKind::Comment && item.span.begin >= begin) {
                words.emplace_back(value.substr(item.span.begin, item.span.end - item.span.begin));
            }
        }
    };
    size_t end = 0;
    for (const auto& token : scan.tokens) {
        if (keep_comments) {
            comments_before(end, token.span.begin);
        }
        end = token.span.end;
        if (token.kind == syntax::ScanTokenKind::Newline) {
            if (keep_newlines) {
                words.emplace_back(";");
            }
        } else {
            words.emplace_back(value.substr(token.span.begin, end - token.span.begin));
        }
    }
    if (keep_comments) {
        comments_before(end, value.size());
    }
}

std::string unquote_zsh_parameter(const std::string& value) {
    auto rules = syntax::current_grammar_rules();
    rules.comments = false;
    const syntax::QuoteMap quotes(value, rules);
    std::string result;
    size_t pos = 0;
    for (const auto& region : quotes.scan().regions) {
        const auto [begin, end] = region.span;
        if (begin < pos) {
            continue;
        }
        if (!region.closed) {
            return value;
        }
        result.append(value, pos, begin - pos);
        switch (region.kind) {
            case syntax::RegionKind::DollarSingleQuoted:
                result += decode_ansi_c_escapes(
                    std::string_view(value).substr(begin + 2, end - begin - 3), true);
                break;
            case syntax::RegionKind::Escape:
            case syntax::RegionKind::SingleQuoted:
            case syntax::RegionKind::DoubleQuoted:
                for (size_t i = begin; i < end; ++i) {
                    if (!quotes.mark(i)) {
                        result += value[i];
                    }
                }
                break;
            default:
                result.append(value, begin, end - begin);
                break;
        }
        pos = end;
    }
    return result.append(value, pos);
}

// Compare digit runs by magnitude without converting them to a machine integer.
bool zsh_sort_less(std::string_view left, std::string_view right, const ArrayFields& array) {
    const auto number = [](std::string_view& value) {
        const auto digits = value.substr(0, value.find_first_not_of("0123456789"));
        value.remove_prefix(digits.size());
        return digits.substr(std::min(digits.size(), digits.find_first_not_of('0')));
    };
    while (!left.empty() && !right.empty()) {
        const auto a = static_cast<unsigned char>(left.front());
        const auto b = static_cast<unsigned char>(right.front());
        if (array.numeric_sort && std::isdigit(a) && std::isdigit(b)) {
            const auto left_text = left;
            const auto right_text = right;
            const auto lhs = number(left);
            const auto rhs = number(right);
            if (lhs.size() != rhs.size()) {
                return lhs.size() < rhs.size();
            }
            if (lhs != rhs) {
                return lhs < rhs;
            }
            if (left_text.size() - left.size() != right_text.size() - right.size()) {
                return left_text < right_text;
            }
            continue;
        }
        const int lhs = array.ignore_case ? std::tolower(a) : a;
        const int rhs = array.ignore_case ? std::tolower(b) : b;
        if (lhs != rhs) {
            return lhs < rhs;
        }
        left.remove_prefix(1);
        right.remove_prefix(1);
    }
    return left.empty() && !right.empty();
}

}  // namespace

std::string expand_zsh_associative_key(std::string_view source_key, std::string expanded_key) {
    if (const auto quote = zsh_associative_quote(source_key)) {
        return std::string(1, *quote) + expanded_key + *quote;
    }
    if (source_key.find('$') == std::string_view::npos &&
        source_key.find(static_cast<char>(0x60)) == std::string_view::npos &&
        source_key.find('\\') == std::string_view::npos) {
        return std::string(source_key);
    }
    return expanded_key;
}

std::string_view zsh_search_flags(std::string_view key) {
    if (key.size() < 3 || key.front() != '(') {
        return {};
    }
    const auto end = key.find(')');
    if (end != 2 && end != 3) {
        return {};
    }
    const auto flags = key.substr(1, end - 1);
    return std::string_view("iIrR").find(flags.front()) != std::string_view::npos &&
                   (flags.size() == 1 || flags.back() == 'e')
               ? flags
               : std::string_view{};
}

std::vector<std::string> zsh_search(const VariableManager& variables, const PatternMatcher& matcher,
                                    const ArrayFields& array, std::string_view key,
                                    std::optional<size_t>* position) {
    const auto flags = zsh_search_flags(key);
    const bool index = flags.front() == 'i' || flags.front() == 'I';
    const bool reverse = flags.front() == 'I' || flags.front() == 'R';
    const bool associative = variables.is_associative_array(array.name);
    const bool literal = flags.size() == 2;
    const std::string pattern(key.substr(flags.size() + 2));
    const size_t base = shell->get_shell_option(ShellOption::KshArrays) ? 0 : 1;
    if (!associative && !variables.is_indexed_array(array.name)) {
        const auto scalar = variables.get_variable_if_set(array.name);
        if (!scalar) {
            return {};
        }
        const auto offsets = string_utils::character_offsets(*scalar);
        const auto matches =
            literal ? std::nullopt : matcher.match_end_positions(*scalar, pattern, false);
        for (size_t n = 0; n < offsets.size(); ++n) {
            const size_t i = reverse ? offsets.size() - 1 - n : n;
            const size_t start = offsets[i];
            const bool hit = literal ? scalar->compare(start, pattern.size(), pattern) == 0
                             : matches
                                 ? (*matches)[start] != std::string::npos
                                 : matcher.matches_pattern(scalar->substr(start), pattern + "*");
            if (hit) {
                if (position != nullptr) {
                    *position = i + base;
                    return {};
                }
                if (index) {
                    return {std::to_string(i + base)};
                }
                return {i + 1 == offsets.size() ? ""
                                                : scalar->substr(start, offsets[i + 1] - start)};
            }
        }
        if (index) {
            return {std::to_string(reverse || scalar->empty() ? 0 : offsets.size() - 1 + base)};
        }
        return {};
    }
    const auto entries = variables.get_array_entries(array.name);
    std::vector<std::string> result;
    for (size_t n = 0; n < entries.size(); ++n) {
        const size_t i = reverse && !associative ? entries.size() - 1 - n : n;
        const auto& [name, value] = entries[i];
        const auto& candidate = associative && index ? name : value;
        if (literal ? candidate != pattern : !matcher.matches_pattern(candidate, pattern)) {
            continue;
        }
        if (!associative) {
            if (position != nullptr) {
                *position = i + base;
                return {};
            }
            return {index ? std::to_string(i + base) : value};
        }
        if (array.key_values) {
            result.push_back(name);
            result.push_back(value);
        } else {
            result.push_back(index || array.keys ? name : value);
        }
        if (!reverse) {
            break;
        }
    }
    if (index && !associative) {
        return {std::to_string(reverse ? 0 : entries.size() + base)};
    }
    return result;
}

bool is_zsh_modifier(std::string_view operation) {
    return operation.size() > 1 && operation.front() == ':' && config::is_zsh_mode() &&
           (is_valid_identifier_start(operation[1]) || operation[1] == '&');
}

std::string zsh_modifiers(std::string value, std::string_view modifiers) {
    while (!modifiers.empty()) {
        const auto modifier = syntax::zsh_modifier(modifiers);
        if (!modifier.length) {
            throw InterpreterError("invalid Zsh modifier", InterpreterError::Kind::Parameter);
        }
        modifiers.remove_prefix(modifier.length);
        const auto argument = modifiers;
        const auto count =
            modifier.count.empty()
                ? 1LL
                : shell->get_interpreter()->evaluate_arithmetic_expression(modifier.count);
        const auto apply = [&](std::string word) {
            for (long long i = 0; modifier.repeat || i < count; ++i) {
                modifiers = argument;
                if (modifier.repeat) {
                    auto next = apply_zsh_modifier(word, modifier, modifiers);
                    if (next == word) {
                        break;
                    }
                    word = std::move(next);
                } else {
                    word = apply_zsh_modifier(std::move(word), modifier, modifiers);
                }
            }
            return word;
        };
        if (!modifier.words) {
            value = apply(std::move(value));
            continue;
        }
        const auto separators = cjsh_env::get_ifs_delimiters();
        const bool use_ifs = modifier.separator.empty();
        std::string result;
        size_t pos = 0;
        for (;;) {
            const auto end = use_ifs ? value.find_first_of(separators, pos)
                                     : value.find(modifier.separator, pos);
            if (end == std::string::npos) {
                result += apply(value.substr(pos));
                break;
            }
            if (end != pos) {
                result += apply(value.substr(pos, end - pos));
            }
            const auto length = use_ifs ? 1 : modifier.separator.size();
            result.append(value, end, length);
            pos = end + length;
        }
        value = std::move(result);
    }
    return value;
}

void set_zsh_array_flags(ArrayFields& array, std::string_view flags, bool associative) {
    bool escapes = false;
    for (size_t i = 0; i < flags.size(); ++i) {
        const char ch = flags[i];
        if (ch == 's' || ch == 'j' || ch == 'Z') {
            const auto end = flags.find(flags[i + 1], i + 2);
            const auto argument = flags.substr(i + 2, end - i - 2);
            i = end;
            if (ch == 'Z') {
                if (argument.find_first_not_of("cnC") != std::string_view::npos) {
                    throw InterpreterError("invalid word splitting flag",
                                           InterpreterError::Kind::Parameter);
                }
                array.lex = argument;
                continue;
            }
            auto separator =
                escapes ? decode_ansi_c_escapes(argument, false) : std::string(argument);
            if (ch == 'j') {
                array.join = std::move(separator);
            } else {
                array.split_enabled = true;
                array.split_separator = std::move(separator);
            }
        } else if (ch == 'p') {
            escapes = !escapes;
        } else if (ch == 'z') {
            array.lex = std::string_view{};
        } else if (ch == 'Q') {
            array.unquote = true;
        } else if (ch == 'f') {
            array.split_enabled = true;
            array.split_separator = "\n";
        } else if (ch == '@') {
            array.preserve_empty = true;
        } else if (ch == 'M') {
            array.keep_matches = true;
        } else if (ch == 'b') {
            array.quote = "b";
        } else if (ch == 'q') {
            const auto begin = i;
            while (i + 1 < flags.size() &&
                   (flags[i + 1] == 'q' || flags[i + 1] == '-' || flags[i + 1] == '+')) {
                ++i;
            }
            array.quote = flags.substr(begin, i + 1 - begin);
        } else if (ch == 't') {
            array.parameter_type = true;
        } else if (ch == 'k' && associative) {
            array.key_values = flags.find('v') != std::string_view::npos;
            array.keys = !array.key_values;
        } else if (ch == 'u') {
            array.unique = true;
        } else if (ch == 'o' || ch == 'O') {
            array.sort = true;
            array.reverse_sort = ch == 'O';
        } else if (ch == 'n') {
            array.numeric_sort = true;
        } else if (ch == 'i') {
            array.ignore_case = true;
        } else if (ch == 'a') {
            array.index_order = true;
        } else if (ch == 'U' || ch == 'L' || ch == 'C') {
            array.case_transform = ch;
        }
    }
    if (array.preserve_empty || array.split_enabled || array.lex) {
        array.star = false;
    }
}

void apply_zsh_array_flags(const ArrayFields& array, std::vector<std::string>& values,
                           bool quoted) {
    if (array.lex) {
        std::vector<std::string> words;
        for (const auto& value : values) {
            lex_zsh_parameter(value, *array.lex, words);
        }
        values = std::move(words);
    }
    if (array.split_enabled) {
        std::vector<std::string> split;
        for (const auto& value : values) {
            if (array.split_separator.empty()) {
                const auto offsets = string_utils::character_offsets(value);
                for (size_t i = 0; i + 1 < offsets.size(); ++i) {
                    split.push_back(value.substr(offsets[i], offsets[i + 1] - offsets[i]));
                }
                continue;
            }
            size_t begin = 0;
            while (begin <= value.size()) {
                const size_t end = value.find(array.split_separator, begin);
                const size_t length = end == std::string::npos ? value.size() - begin : end - begin;
                if (length != 0 || (quoted && (array.preserve_empty ||
                                               (array.split_separator == "\n" &&
                                                (begin == 0 || end == std::string::npos))))) {
                    split.emplace_back(value.substr(begin, length));
                }
                if (end == std::string::npos) {
                    break;
                }
                begin = end + array.split_separator.size();
            }
        }
        values = std::move(split);
    }
    if (array.unquote) {
        for (auto& value : values) {
            value = unquote_zsh_parameter(value);
        }
    }
    if (!array.quote.empty()) {
        if (quoted && array.star) {
            values.assign(
                1, string_utils::join_strings(
                       values, string_utils::first_character(cjsh_env::get_ifs_delimiters())));
        }
        for (auto& value : values) {
            value = quote_zsh_parameter(value, array.quote);
        }
    }
    for (auto& value : values) {
        if (array.case_transform == 'U') {
            value = string_utils::to_upper_copy(std::move(value));
        } else if (array.case_transform == 'L') {
            value = string_utils::to_lower_copy(std::move(value));
        } else if (array.case_transform == 'C') {
            bool word_start = true;
            for (char& ch : value) {
                const auto byte = static_cast<unsigned char>(ch);
                if (std::isalpha(byte) != 0) {
                    ch = static_cast<char>(word_start ? std::toupper(byte) : std::tolower(byte));
                    word_start = false;
                } else {
                    word_start = std::isdigit(byte) == 0;
                }
            }
        }
    }
    if (array.unique) {
        std::vector<std::string> unique;
        unique.reserve(values.size());
        for (auto& value : values) {
            if (std::find(unique.begin(), unique.end(), value) == unique.end()) {
                unique.push_back(std::move(value));
            }
        }
        values = std::move(unique);
    }
    if (!array.index_order && (array.numeric_sort || array.ignore_case)) {
        std::stable_sort(values.begin(), values.end(), [&](const auto& left, const auto& right) {
            return array.reverse_sort ? zsh_sort_less(right, left, array)
                                      : zsh_sort_less(left, right, array);
        });
    } else if (array.sort) {
        if (!array.index_order) {
            std::sort(values.begin(), values.end());
        }
        if (array.reverse_sort) {
            std::reverse(values.begin(), values.end());
        }
    }
}

}  // namespace cjsh::tree_detail
