/*
  dash_expansion.cpp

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

#include "dash_dialect.h"
#include "dialect_profile.h"
#include "parser_utils.h"
#include "pattern_matcher.h"
#include "syntax_tree.h"

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// In ${name:}word} the colon consumes the first brace. The second brace ends
// expansion of the entire word, including an unquoted suffix after that brace.
size_t config::dash_word_ending_operator(std::string_view name, std::string_view rest) {
    return rest.substr(0, 2) == ":}" && !name.empty() && name.front() != '#' &&
                   posix_parameter_name_end(name) == name.size()
               ? 2
               : 0;
}

namespace {
using config::PositionalPattern;

// Dash counts a quote byte before these characters in a quoted parameter.
bool marked(unsigned char ch, bool quoted) {
    return (ch >= 0x81 && ch <= 0x88) ||
           (quoted &&
            std::string_view("!*?[=~:/-]\\").find(static_cast<char>(ch)) != std::string_view::npos);
}

// A reverse match measures a distance in the complete list. Each boundary takes one byte.
// ## keeps the tail at that distance. % removes it. Ignore a cut beyond the first field.
void cut_from_end(std::vector<std::string>& values, size_t distance, bool keep_tail) {
    for (size_t i = values.size(); i > 0; --i) {
        auto& field = values[i - 1];
        if (distance <= field.size()) {
            if (keep_tail) {
                field.erase(0, field.size() - distance);
                values.erase(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(i - 1));
            } else {
                field.resize(field.size() - distance);
                values.resize(i);
            }
            return;
        }
        distance -= field.size() + 1;
    }
}

// If the first field has quote bytes, Dash matches its literal text first.
// A longer search can reach the pattern. Account for both quotes of each quoted word.
size_t pattern_distance(const PositionalPattern& match, size_t first) {
    const auto& parts = match.parameter.parts();
    const auto quotes = std::count_if(parts.begin(), parts.end(), [](const auto& part) {
        return part.kind == syntax::WordPartKind::SingleQuoted ||
               part.kind == syntax::WordPartKind::DoubleQuoted;
    });
    return first + 1 + 2 * static_cast<size_t>(quotes);
}

void trim_reverse(std::vector<std::string>& values, const PositionalPattern& match, bool prefix) {
    const auto escaped = [&](unsigned char ch) { return marked(ch, match.quoted); };
    const auto& first = values.front();
    const bool literal_first = std::any_of(first.begin(), first.end(), escaped);
    if (prefix) {
        if (const auto rest = match.trim(first)) {
            size_t distance = rest->size();
            if (!literal_first && distance != 0) {
                for (size_t i = 1; i < values.size(); ++i) {
                    const auto& value = values[i];
                    distance +=
                        1 + value.size() +
                        static_cast<size_t>(std::count_if(value.begin(), value.end(), escaped));
                }
            }
            cut_from_end(values, distance, true);
        } else if (literal_first) {
            size_t distance = pattern_distance(match, first.size());
            size_t limit = values.size() - 1;
            for (const auto& value : values) {
                limit += value.size();
            }
            if (match.pattern.find_first_of("*?[\\") == std::string::npos) {
                if (match.pattern.compare(0, first.size(), first) == 0) {
                    cut_from_end(values, distance + match.pattern.size() - first.size(), true);
                }
                return;
            }
            std::string pattern = match.pattern;
            while (!pattern.empty() && distance < limit) {
                pattern.pop_back();
                ++distance;
                if (match.matcher.matches_pattern(first, pattern)) {
                    cut_from_end(values, distance, true);
                    break;
                }
            }
        }
        return;
    }

    size_t distance = 0;
    if (literal_first) {
        if (const auto rest = match.trim(first)) {
            cut_from_end(values, first.size() - rest->size(), false);
            return;
        }
        distance = pattern_distance(match, first.size());
        if (const auto rest = match.trim(match.pattern)) {
            cut_from_end(values, distance + match.pattern.size() - rest->size(), false);
            return;
        }
        distance += match.pattern.size() + 1;
    }
    for (auto it = values.rbegin(); it != values.rend(); ++it) {
        std::string encoded;
        for (const char ch : *it) {
            if (escaped(ch)) {
                encoded += '\x81';
            }
            encoded += ch;
        }
        if (const auto rest = match.trim(encoded)) {
            cut_from_end(values, distance + encoded.size() - rest->size(), false);
            return;
        }
        distance += encoded.size() + 1;
    }
}
}  // namespace

// Dash scans a list with a NUL between fields. # and %% examine the first field.
// The other operators search from the end when the list has several fields.
void config::trim_dash_positional(std::vector<std::string>& values,
                                  const PositionalPattern& match) {
    if (values.empty()) {
        values.emplace_back();
    }
    if (values.size() > 1 && match.prefix == match.longest) {
        trim_reverse(values, match, match.prefix);
    } else if (auto rest = match.trim(values.front())) {
        if (!match.prefix) {
            values.resize(1);
        }
        values.front() = std::move(*rest);
    }
}
