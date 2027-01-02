/*
  zsh_syntax.cpp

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

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "dialect/modules/zsh/zsh_dialect.h"
#include "dialect_syntax.h"
#include "parser_utils.h"
#include "pattern_matcher.h"
#include "shell_dialect.h"
#include "syntax_tree.h"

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

std::string_view read_parameter_flags(std::string_view& expr, bool* indirect, size_t* incomplete) {
    if (expr.size() < 2 || expr.front() != '(') {
        return {};
    }
    size_t end = 1;
    bool found_indirect = false;
    while (end < expr.size() && expr[end] != ')') {
        const char ch = expr[end++];
        if (ch == 'P') {
            found_indirect = true;
        } else if (ch == 'j' || ch == 's' || ch == 'Z' || ch == 'I') {
            const auto close =
                end == expr.size() ? std::string_view::npos : expr.find(expr[end], end + 1);
            if (close == std::string_view::npos) {
                if (incomplete) {
                    *incomplete = end;
                }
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

std::string_view zsh_parameter_flags(std::string_view& expr, bool* indirect) {
    return read_parameter_flags(expr, indirect, nullptr);
}

size_t parameter_name_size(std::string_view text) {
    if (!text.empty() && std::string_view("@*#?$!-").find(text.front()) != std::string_view::npos) {
        return 1;
    }
    const bool number = !text.empty() && text.front() >= '0' && text.front() <= '9';
    size_t size = 0;
    while (size < text.size() && (number ? text[size] >= '0' && text[size] <= '9'
                                         : is_valid_identifier_char(text[size]))) {
        ++size;
    }
    return size;
}

// Return the size of the complete subscripts at the start of TEXT, or npos for an open one.
size_t subscripts_size(std::string_view text) {
    size_t size = 0;
    while (size < text.size() && text[size] == '[') {
        size_t depth = 0;
        do {
            depth += text[size] == '[' ? 1 : 0;
            depth -= text[size] == ']' ? 1 : 0;
            ++size;
        } while (depth != 0 && size < text.size());
        if (depth != 0) {
            return std::string_view::npos;
        }
    }
    return size;
}

// Zsh reads the pattern before it expands it. A split command or arithmetic expansion is an error
// in that step, so no part of the pattern runs. A split quote makes the pattern plain text.
// Zsh finds a split parameter only when it expands the parts from left to right.
syntax::SplitPattern zsh_split_pattern(const syntax::WordPart& part, std::string_view source,
                                       syntax::Span pattern) {
    using Kind = syntax::WordPartKind;
    const auto end = pattern.end;
    const bool anchor = source[pattern.begin] == '#' || source[pattern.begin] == '%';
    const auto text =
        source.substr(pattern.begin + (anchor ? 1 : 0), end - pattern.begin - (anchor ? 1 : 0));
    // The message shows the source text. Zsh removes only the backslash before a slash.
    const auto bad_pattern = [text] {
        std::string error = "bad pattern: ";
        for (size_t i = 0; i < text.size(); ++i) {
            i += text[i] == '\\' && i + 1 < text.size() && text[i + 1] == '/' ? 1 : 0;
            error += text[i];
        }
        return syntax::SplitPattern{std::move(error), false, {}, false};
    };
    const bool open = PatternMatcher::has_unclosed_group_or_bracket(std::string(text));
    const syntax::WordPart* parameter = nullptr;
    bool quoted = false;
    for (const auto* split = &part; split != nullptr;) {
        switch (split->kind) {
            case Kind::Backquote:
                // The replacement reports the open backquote.
                return open ? bad_pattern() : syntax::SplitPattern{{}, false, {}, true};
            case Kind::CommandSubstitution:
            case Kind::ProcessSubstitution:
            case Kind::Arithmetic:
                // SH_GLOB makes the open parenthesis an ordinary character.
                return open || PatternMatcher::supports_groups()
                           ? bad_pattern()
                           : syntax::SplitPattern{{}, false, {}, true};
            case Kind::SingleQuoted:
            case Kind::DoubleQuoted:
            case Kind::DollarSingleQuoted:
                quoted = true;
                break;
            case Kind::Parameter:
                parameter = parameter != nullptr ? parameter : split;
                break;
            default:
                break;
        }
        const auto& parts = split->parts();
        const auto nested = std::find_if(parts.begin(), parts.end(), [end](const auto& item) {
            return item.span.begin < end && end < item.span.end;
        });
        split = nested == parts.end() ? nullptr : &*nested;
    }
    if (quoted && open) {
        return bad_pattern();
    }
    if (quoted || parameter == nullptr) {
        // The pattern matcher reports an open group.
        return {{}, false, {}, quoted};
    }

    while (true) {
        const auto prefix = source.substr(parameter->span.begin, end - parameter->span.begin);
        const size_t start = prefix.size() > 1 && prefix[1] == '{' ? 2 : 1;
        auto rest = prefix.substr(start);
        size_t incomplete = 0;
        (void)read_parameter_flags(rest, nullptr, &incomplete);
        if (incomplete != 0) {
            return {"error in flags near position " + std::to_string(start + incomplete + 1) +
                        " in '" + std::string(prefix) + "'",
                    true,
                    {},
                    false};
        }
        rest.remove_prefix(zsh_parameter_prefix(rest).size);
        if (rest.size() > 1 && (rest.front() == '#' || rest.front() == '+') &&
            (rest[1] == '$' || is_valid_identifier_start(rest[1]))) {
            rest.remove_prefix(1);
        }
        const auto& parts = parameter->parts();
        // Only ${...}, $(...), and their quoted forms can stand in place of a name.
        const auto nested = rest.substr(!rest.empty() && rest.front() == '"' ? 1 : 0, 2);
        const auto target = std::find_if(parts.begin(), parts.end(), [&](const auto& item) {
            return (nested == "${" || nested == "$(") && item.span.begin == end - rest.size();
        });
        if (target != parts.end() && target->span.end > end) {
            parameter = &*target;
            continue;
        }
        if (target != parts.end()) {
            rest = source.substr(target->span.end, end - target->span.end);
        } else {
            rest.remove_prefix(parameter_name_size(rest));
        }
        const auto subscripts = subscripts_size(rest);
        const bool open = subscripts == std::string_view::npos;
        // Zsh expands the target and its complete subscripts before it reads the operator.
        const size_t operation = end - (open ? rest.size() : rest.size() - subscripts);
        syntax::SplitPattern result;
        result.expand = true;
        for (const auto& item : parts) {
            if (item.span.end <= operation) {
                result.parts.push_back(&item);
            }
        }
        if (open) {
            result.error = "invalid subscript";
        } else if (operation == end ||
                   std::string_view(":-=+?#%").find(source[operation]) == std::string_view::npos) {
            result.error = "bad substitution";
        } else {
            result.error = "closing brace expected";
        }
        return result;
    }
}

struct Backquote {
    size_t pos;
    bool quoted;
};

// Collect the positions of the backquotes in PART that can start or end a command.
void collect_backquotes(const syntax::WordPart& part, std::string_view source, bool quoted,
                        std::vector<Backquote>& found) {
    using Kind = syntax::WordPartKind;
    switch (part.kind) {
        case Kind::Backquote:
            found.push_back({part.span.begin, quoted});
            found.push_back({part.span.end - 1, quoted});
            return;
        case Kind::SingleQuoted:
            // Inside double quotes, a single quote is an ordinary character.
            for (size_t i = part.span.begin; quoted && i < part.span.end; ++i) {
                if (source[i] == '`') {
                    found.push_back({i, quoted});
                }
                i += source[i] == '\\' ? 1 : 0;
            }
            return;
        case Kind::CommandSubstitution:
        case Kind::ProcessSubstitution:
        case Kind::Arithmetic:
            return;
        default:
            for (const auto& child : part.parts()) {
                collect_backquotes(child, source, quoted || part.kind == Kind::DoubleQuoted, found);
            }
    }
}

// The closing backquote of a divided pair starts a command that the next backquote ends. Each later
// pair moves in the same way. The count of backquotes is odd, so the last one has no end.
std::optional<std::vector<std::string>> zsh_split_commands(const syntax::WordPart& parameter,
                                                           std::string_view source, size_t begin,
                                                           bool quoted) {
    std::vector<Backquote> marks;
    for (const auto& child : parameter.parts()) {
        collect_backquotes(child, source, quoted, marks);
    }
    const auto first = std::find_if(marks.begin(), marks.end(),
                                    [begin](const auto& mark) { return mark.pos >= begin; });
    if ((first - marks.begin()) % 2 == 0) {
        return std::nullopt;
    }
    std::vector<std::string> commands;
    for (auto open = first; open != marks.end(); ++open) {
        const auto close = std::find_if(open + 1, marks.end(), [open](const auto& mark) {
            return mark.quoted == open->quoted;
        });
        if (close == marks.end()) {
            break;
        }
        std::string command = "`";
        for (size_t i = open->pos + 1; i < close->pos; ++i) {
            if (source[i] == '\\' && i + 1 < close->pos) {
                command += open->quoted && source[i + 1] == '"' ? "" : "\\";
                ++i;
            } else if (source[i] == '`') {
                command += '\\';
            }
            command += source[i];
        }
        commands.push_back(command + '`');
        open = close;
    }
    return commands;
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

constexpr syntax::ParameterSyntax config::zsh_parameter_syntax{
    zsh_modifier, zsh_parameter_prefix, zsh_parameter_flags, zsh_split_pattern, zsh_split_commands};

constexpr syntax::PatternSyntax config::zsh_pattern_syntax{
    zsh_number_pattern_size, zsh_glob_qualifiers, may_have_zsh_pattern, has_zsh_ksh_glob_operator,
    has_zsh_unclosed_glob_bracket};
