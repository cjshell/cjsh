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
#include "dialect/modules/zsh/shell/zsh_history.h"
#include "dialect/modules/zsh/shell/zsh_text.h"
#include "dialect/modules/zsh/zsh_dialect.h"
#include "dialect_expansion.h"
#include "dialect_syntax.h"
#include "expansion_engine.h"
#include "grammar_rules.h"
#include "interpreter.h"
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

std::string apply_zsh_modifier(std::string value, const syntax::ParameterModifier& modifier,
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
            if (modifier.words || !value.empty()) {
                value = cjsh_env::quote_backslash_value(value);
            }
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
            auto& state = shell->dialect_state;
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
        return cjsh_env::quote_ansi_value(value, cjsh_env::AnsiQuoteStyle::Octal);
    }
    if (flag == "q+" && zsh_text::needs_escapes(value)) {
        return "$'" + zsh_text::visible(value, true) + "'";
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
    if (flag != "q-" && flag != "q+") {
        throw InterpreterError("invalid quoting flag", InterpreterError::Kind::Parameter);
    }
    if (value.empty()) {
        return "''";
    }
    constexpr std::string_view special = " \t\n\"\\|&;()<>{}*[?]^$`#";
    const bool quote_all = flag == "q+" && (value.find_first_of(special) != std::string::npos ||
                                            value.find_first_of("'~=") != std::string::npos);
    std::string result;
    size_t start = 0;
    while (start < value.size()) {
        const size_t end = value.find('\'', start);
        const auto segment = value.substr(start, end - start);
        if (!segment.empty()) {
            const bool quote = quote_all || segment.find_first_of(special) != std::string::npos ||
                               segment.find('\0') != std::string::npos ||
                               (start == 0 && (segment.front() == '~' || segment.front() == '=')) ||
                               (shell->get_shell_option(ShellOption::Extglob) &&
                                segment.find('~') != std::string::npos);
            result += quote ? cjsh_env::quote_shell_value(segment) : segment;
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

}  // namespace

static std::string expand_key(std::string_view source_key, std::string expanded_key) {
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

static std::string_view search_flags(std::string_view key) {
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

static std::vector<std::string> search_values(const VariableManager& variables,
                                              const PatternMatcher& matcher,
                                              const ArrayFields& array, std::string_view key,
                                              std::optional<size_t>* position,
                                              const std::vector<std::string>* nested,
                                              bool nested_array) {
    const auto flags = search_flags(key);
    const bool index = flags.front() == 'i' || flags.front() == 'I';
    const bool reverse = flags.front() == 'I' || flags.front() == 'R';
    const bool associative = !nested && variables.is_associative_array(array.name);
    const bool literal = flags.size() == 2;
    const std::string pattern(key.substr(flags.size() + 2));
    const size_t base = shell->get_shell_option(ShellOption::KshArrays) ? 0 : 1;
    if (!associative && !nested_array && (nested || !variables.is_indexed_array(array.name))) {
        const auto scalar = nested == nullptr ? variables.get_variable_if_set(array.name)
                            : nested->empty() ? std::nullopt
                                              : std::optional(nested->front());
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
    std::vector<std::pair<std::string, std::string>> entries;
    if (!nested) {
        entries = variables.get_array_entries(array.name);
    } else {
        entries.reserve(nested->size());
        for (const auto& value : *nested) {
            entries.emplace_back("", value);
        }
    }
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

static bool is_modifier(std::string_view operation) {
    return operation.size() > 1 && operation.front() == ':' &&
           (is_valid_identifier_start(operation[1]) || operation[1] == '&');
}

}  // namespace cjsh::tree_detail

namespace {

// Consume the word flags of one endpoint. A plain parenthesized expression is arithmetic.
std::optional<std::string> zsh_word_separator(std::string_view& expr) {
    if (expr.empty() || expr.front() != '(') {
        return std::nullopt;
    }
    std::string separator;
    bool words = false;
    bool escapes = false;
    size_t pos = 1;
    while (pos < expr.size() && expr[pos] != ')') {
        const char flag = expr[pos++];
        if (flag == 'w') {
            words = true;
        } else if (flag == 'p') {
            escapes = !escapes;
        } else if (flag == 'f') {
            words = true;
            separator = "\n";
        } else if (flag == 's' && pos < expr.size()) {
            const auto end = expr.find(expr[pos], pos + 1);
            if (end == std::string_view::npos) {
                return std::nullopt;
            }
            const auto arg = expr.substr(pos + 1, end - pos - 1);
            separator = escapes ? decode_ansi_c_escapes(arg, false) : std::string(arg);
            pos = end + 1;
        } else {
            return std::nullopt;
        }
    }
    if (pos + 1 >= expr.size()) {
        return std::nullopt;
    }
    expr.remove_prefix(pos + 1);
    return words ? std::optional<std::string>(std::move(separator)) : std::nullopt;
}

std::pair<long long, long long> zsh_word_range(std::string_view value, const std::string& separator,
                                               long long index) {
    const auto ifs = cjsh_env::get_ifs_delimiters();
    std::vector<std::string_view> words;
    size_t pos = 0;
    while (pos < value.size()) {
        const auto end =
            separator.empty() ? value.find_first_of(ifs, pos) : value.find(separator, pos);
        if (pos != end) {
            words.push_back(value.substr(pos, end - pos));
        }
        if (end == std::string_view::npos) {
            break;
        }
        pos = end + (separator.empty() ? 1 : separator.size());
    }
    if (!separator.empty() && pos == value.size()) {
        words.push_back(value.substr(pos));
    }
    if (words.empty()) {
        return {0, -1};
    }
    const auto count = static_cast<long long>(words.size());
    const auto offset =
        index < 0 ? std::max(count + index, 0LL) : std::clamp(index, 1LL, count) - 1;
    const auto word = words[static_cast<size_t>(offset)];
    const auto start = static_cast<long long>(string_utils::character_count(
        value.substr(0, static_cast<size_t>(word.data() - value.data()))));
    return {start, start + static_cast<long long>(string_utils::character_count(word)) - 1};
}

std::optional<long long> write_index(const VariableManager& variables,
                                     const PatternMatcher& matcher, std::string_view name,
                                     std::string_view key, long long size) {
    const auto flags = cjsh::tree_detail::search_flags(key);
    if (flags.empty()) {
        return std::nullopt;
    }
    std::optional<size_t> position;
    (void)cjsh::tree_detail::search_values(variables, matcher,
                                           {std::string(name), false, false, {}, false}, key,
                                           &position, nullptr, false);
    if (position) {
        return static_cast<long long>(*position);
    }
    if (flags.front() == 'R') {
        throw InterpreterError("invalid subscript range", InterpreterError::Kind::InputAbort);
    }
    if (flags.front() == 'I') {
        return 0;
    }
    return size + (config::uses_one_based_arrays() ? 1 : 0);
}

}  // namespace

config::SubscriptRange config::zsh_subscript(ShellScriptInterpreter& interpreter,
                                             const PatternMatcher& matcher, std::string_view expr,
                                             long long size, std::string_view target,
                                             std::optional<std::string_view> scalar) {
    const bool assignment = !target.empty();
    if (assignment && (expr == "@" || expr == "*")) {
        return {{0, size - 1}};
    }
    const auto evaluate = [&](std::string_view part) {
        if (!assignment) {
            return interpreter.evaluate_subscript(part);
        }
        if (const auto match =
                write_index(interpreter.get_variable_manager(), matcher, target, part, size)) {
            return *match;
        }
        return interpreter.evaluate_value_subscript(part);
    };
    const auto first_separator = scalar ? zsh_word_separator(expr) : std::nullopt;
    const auto comma = expr.find(',');
    const auto start = evaluate(expr.substr(0, comma));
    auto last_part = comma == std::string_view::npos ? std::string_view{} : expr.substr(comma + 1);
    const auto last_separator = scalar ? zsh_word_separator(last_part) : std::nullopt;
    const auto end = comma == std::string_view::npos ? start : evaluate(last_part);
    const bool zero_based = shell->get_shell_option(ShellOption::KshArrays);
    const bool present = zero_based || first_separator || start != 0 || end != 0;
    if (!zero_based && start == 0 && end == 0) {
        if (assignment && expr.substr(0, 2) == "(I") {
            return {{scalar ? size - 1 : -1, -1}, start, present};
        }
        if (shell->get_shell_option(ShellOption::KshZeroSubscript)) {
            return {{0, 0}, start, present};
        }
        if (assignment) {
            throw InterpreterError("invalid subscript range", InterpreterError::Kind::InputAbort);
        }
    }
    const auto index = [&](long long n) { return n < 0 ? size + n : n - (zero_based ? 0 : 1); };
    const bool zero_start =
        start == 0 && (end != 0 || (!scalar && comma != std::string_view::npos && size > 0));
    auto first = zero_start ? 0 : index(start);
    if (first_separator) {
        const auto word = zsh_word_range(*scalar, *first_separator, start);
        if (comma == std::string_view::npos) {
            return {word, start, !first_separator->empty() || word.second >= word.first};
        }
        first = word.first;
    }
    const auto last =
        last_separator ? zsh_word_range(*scalar, *last_separator, end).second : index(end);
    return {{first, last}, start, present};
}

std::vector<std::string> ZshHistory::words() const {
    std::vector<std::string> words;
    for (const auto& event : events()) {
        if (event.number == current_number()) {
            continue;
        }
        if (event.words) {
            words.insert(words.end(), event.words->begin(), event.words->end());
        } else {
            cjsh::tree_detail::lex_zsh_parameter(event.text, "n", words);
        }
    }
    std::reverse(words.begin(), words.end());
    return words;
}

static std::string modify_parameter(std::string value, std::string_view modifiers,
                                    ExpansionEngine::ModifierSource source) {
    using cjsh::tree_detail::apply_zsh_modifier;
    while (!modifiers.empty()) {
        const auto modifier = config::zsh_parameter_syntax.modifier(modifiers);
        if (!modifier.length) {
            if (source == ExpansionEngine::ModifierSource::Glob) {
                break;
            }
            throw InterpreterError("invalid Zsh modifier", InterpreterError::Kind::Parameter);
        }
        modifiers.remove_prefix(modifier.length);
        const auto argument = modifiers;
        const auto count =
            modifier.count.empty()
                ? 1LL
                : ::shell->get_interpreter()->evaluate_arithmetic_expression(modifier.count);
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
                // An empty value has no words. A final separator leaves a last empty word.
                auto last = apply(value.substr(pos));
                if (!value.empty()) {
                    result += last;
                }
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

namespace cjsh::tree_detail {

static void set_flags(ArrayFields& array, std::string_view flags, bool associative) {
    bool escapes = false;
    for (size_t i = 0; i < flags.size(); ++i) {
        const char ch = flags[i];
        if (ch == 's' || ch == 'j' || ch == 'Z' || ch == 'I') {
            const auto end = flags.find(flags[i + 1], i + 2);
            const auto argument = flags.substr(i + 2, end - i - 2);
            i = end;
            if (ch == 'I') {
                array.occurrence = argument;
                continue;
            }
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
        } else if (ch == '%') {
            ++array.prompt_percent;
        } else if (ch == 'w' || ch == 'W') {
            array.words = ch;
        } else if (ch == 'z') {
            array.lex = std::string_view{};
        } else if (ch == 'P') {
            array.indirect_flags = flags;
        } else if (ch == 'V') {
            array.visible = true;
        } else if (ch == 'Q') {
            array.unquote = true;
        } else if (ch == 'f') {
            array.split_enabled = true;
            array.split_separator = "\n";
        } else if (ch == '@') {
            array.preserve_empty = true;
        } else if (std::string_view("MRSBEN").find(ch) != std::string_view::npos) {
            array.match.flags.push_back(ch);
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
    array.flagged = !flags.empty();
    array.join_quoted = array.star && !array.preserve_empty && array.flagged;
    if (array.preserve_empty || array.split_enabled || array.lex) {
        array.star = false;
    }
}

static size_t word_count(const ArrayFields& array, const std::vector<std::string>& values) {
    const auto ifs = cjsh_env::get_ifs_delimiters();
    size_t count = 0;
    for (const auto& value : values) {
        if (!array.split_enabled && array.words != 'W') {
            count += split_expansion(value, ifs).size();
        } else if (array.split_enabled && array.split_separator.empty()) {
            count += string_utils::character_count(value);
        } else if (array.split_enabled || !value.empty()) {
            size_t begin = 0;
            for (;;) {
                const auto end = array.split_enabled ? value.find(array.split_separator, begin)
                                                     : value.find_first_of(ifs, begin);
                if (array.words == 'W' || begin != end) {
                    ++count;
                }
                if (end == std::string::npos) {
                    break;
                }
                begin = end + (array.split_enabled ? array.split_separator.size() : 1);
            }
        }
    }
    return count;
}

static void apply_flags(const ArrayFields& array, std::vector<std::string>& values, bool quoted) {
    if (array.join || (quoted && array.join_quoted)) {
        std::string ifs_storage;
        const std::string_view separator =
            array.join
                ? *array.join
                : string_utils::first_character(cjsh_env::get_ifs_delimiters_view(ifs_storage));
        values.assign(1, string_utils::join_strings(values, separator));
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
                if (length != 0 ||
                    (quoted && (array.preserve_empty || begin == 0 || end == std::string::npos))) {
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
    if (array.prompt_percent != 0) {
        for (auto& value : values) {
            value = prompt::decode_zsh_prompt(std::move(value), array.prompt_percent > 1);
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
    if (array.unquote) {
        for (auto& value : values) {
            value = unquote_zsh_parameter(value);
        }
    }
    if (!array.quote.empty()) {
        for (auto& value : values) {
            value = quote_zsh_parameter(value, array.quote);
        }
    }
    if (array.visible) {
        for (auto& value : values) {
            value = zsh_text::visible(value);
        }
    }
    if (array.lex) {
        std::vector<std::string> words;
        for (const auto& value : values) {
            lex_zsh_parameter(value, *array.lex, words);
        }
        values = std::move(words);
    }
    // In quotes, Zsh sorts and removes duplicates only from separate fields.
    if (quoted && array.star) {
        return;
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
            return array.reverse_sort ? ExpansionEngine::glob_sort_less(
                                            right, left, array.numeric_sort, array.ignore_case)
                                      : ExpansionEngine::glob_sort_less(
                                            left, right, array.numeric_sort, array.ignore_case);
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

constexpr DialectExpansion config::zsh_expansion{cjsh::tree_detail::expand_key,
                                                 cjsh::tree_detail::search_flags,
                                                 cjsh::tree_detail::search_values,
                                                 cjsh::tree_detail::is_modifier,
                                                 modify_parameter,
                                                 cjsh::tree_detail::word_count,
                                                 cjsh::tree_detail::set_flags,
                                                 cjsh::tree_detail::apply_flags};
