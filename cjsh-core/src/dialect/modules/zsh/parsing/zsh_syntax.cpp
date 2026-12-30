/*
  zsh_syntax.cpp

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

#include <charconv>
#include <cstddef>
#include <optional>
#include <string_view>
#include <system_error>

#include "dialect/modules/zsh/zsh_dialect.h"
#include "dialect_syntax.h"
#include "shell_dialect.h"

namespace {
using syntax::GlobQualifiers;
using syntax::ParameterModifier;
using syntax::ParameterPrefix;

// A double prefix cancels the corresponding option for one expansion.
constexpr ParameterPrefix zsh_parameter_prefix(std::string_view expr) {
    ParameterPrefix prefix;
    while (prefix.size + 1 < expr.size()) {
        const char ch = expr[prefix.size];
        if (ch != '=' && ch != '^' && ch != '~') {
            break;
        }
        const bool enable = expr[prefix.size + 1] != ch;
        (ch == '=' ? prefix.split : ch == '^' ? prefix.expand : prefix.glob) = enable;
        prefix.size += enable ? 1 : 2;
    }
    return prefix;
}

ParameterModifier zsh_modifier(std::string_view text) {
    ParameterModifier result;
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

std::string_view zsh_parameter_flags(std::string_view& expr, bool* indirect) {
    if (expr.size() < 3 || expr.front() != '(') {
        return {};
    }
    size_t end = 1;
    bool found_indirect = false;
    while (end < expr.size() && expr[end] != ')') {
        const char ch = expr[end++];
        if (ch == 'P') {
            found_indirect = true;
        } else if (ch == 'j' || ch == 's' || ch == 'Z' || ch == 'I') {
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
        } else if (std::string_view("t@kvuULCoOqfzQVpMRSBENbniawW%").find(ch) ==
                   std::string_view::npos) {
            return {};
        }
    }
    if (end == expr.size() || end == 1) {
        return {};
    }
    if (indirect) {
        *indirect = found_indirect;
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

std::optional<GlobQualifiers> zsh_glob_qualifiers(std::string_view suffix) {
    if (suffix.size() <= 2 || suffix.front() != '(' || suffix.back() != ')') {
        return std::nullopt;
    }
    suffix.remove_prefix(1);
    suffix.remove_suffix(1);
    GlobQualifiers result;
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

bool may_have_zsh_pattern(std::string_view text) {
    return config::dialect_policy().expansion.qualified_globs &&
           text.find_first_of("<#^~") != std::string_view::npos;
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
                   !zsh_glob_qualifiers(text.substr(i + 1))) {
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

}  // namespace

constexpr syntax::ParameterSyntax config::zsh_parameter_syntax{zsh_modifier, zsh_parameter_prefix,
                                                               zsh_parameter_flags};

constexpr syntax::PatternSyntax config::zsh_pattern_syntax{
    zsh_number_pattern_size, zsh_glob_qualifiers, may_have_zsh_pattern, has_zsh_ksh_glob_operator,
    has_zsh_unclosed_glob_bracket};
