/*
  syntax_parser_internal.h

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

#ifndef CJSH_CORE_SRC_PARSING_SYNTAX_PARSER_INTERNAL_H
#define CJSH_CORE_SRC_PARSING_SYNTAX_PARSER_INTERNAL_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <string_view>

#include "parser_utils.h"
#include "syntax_tree.h"

namespace syntax::detail {

// Check for an interrupt after this many tokens or here-document lines.
inline constexpr size_t kInterruptInterval = 4096;

inline constexpr std::uint8_t kCharMetachar = 1U << 0U;
inline constexpr std::uint8_t kCharWordSpecial = 1U << 1U;

constexpr std::array<std::uint8_t, 256> make_char_flags() {
    std::array<std::uint8_t, 256> flags{};
    for (const char ch : {' ', '\t', '\n', ';', '&', '|', '<', '>', '(', ')'}) {
        flags[static_cast<unsigned char>(ch)] = kCharMetachar | kCharWordSpecial;
    }
    for (const char ch : {'\\', '\'', '"', '`', '$'}) {
        flags[static_cast<unsigned char>(ch)] |= kCharWordSpecial;
    }
    return flags;
}

inline constexpr std::array<std::uint8_t, 256> kCharFlags = make_char_flags();

inline bool is_metachar(char ch) {
    return (kCharFlags[static_cast<unsigned char>(ch)] & kCharMetachar) != 0;
}

inline bool is_word_special(char ch) {
    return (kCharFlags[static_cast<unsigned char>(ch)] & kCharWordSpecial) != 0;
}

inline bool is_digit(char ch) {
    return ch >= '0' && ch <= '9';
}

inline bool is_redirection_operator(std::string_view op) {
    if (op.empty()) {
        return false;
    }
    switch (op[0]) {
        case '<':
            return op.size() == 1 || op == "<&" || op == "<>" || op == "<<" || op == "<<-" ||
                   op == "<<<";
        case '>':
            return op.size() == 1 || op == ">>" || op == ">&" || op == ">|" || op == ">>|";
        case '&':
            return op == "&>" || op == "&>>" || op == "&>|" || op == "&>>|";
        default:
            return false;
    }
}

// The position of '=' in NAME=value. With allow_index, also NAME[subscript]=value. With
// allow_append, also NAME+=value.
inline std::optional<size_t> assignment_equals(std::string_view text, bool allow_index,
                                               bool zsh = false, bool allow_append = true) {
    const bool numeric = zsh && !text.empty() && is_digit(text.front());
    if (text.empty() || (!numeric && !is_valid_identifier_start(text[0]))) {
        return std::nullopt;
    }
    size_t i = 1;
    while (i < text.size() && (numeric ? is_digit(text[i]) : is_valid_identifier_char(text[i]))) {
        ++i;
    }
    if (!numeric && allow_index && i < text.size() && text[i] == '[') {
        int depth = 0;
        char quote = '\0';
        while (i < text.size()) {
            const char ch = text[i];
            if (ch == '\\' && quote != '\'' && i + 1 < text.size()) {
                i += 2;
                continue;
            }
            if (quote != '\0') {
                if (ch == quote) {
                    quote = '\0';
                }
                ++i;
                continue;
            }
            if (ch == '\'' || ch == '"') {
                quote = ch;
                ++i;
                continue;
            }
            if (ch == '[') {
                ++depth;
            } else if (ch == ']') {
                --depth;
                if (depth == 0) {
                    ++i;
                    break;
                }
            }
            ++i;
        }
        if (depth != 0) {
            return std::nullopt;
        }
    }
    if (allow_append && i < text.size() && text[i] == '+') {
        ++i;
    }
    if (i < text.size() && text[i] == '=') {
        return i;
    }
    return std::nullopt;
}

inline void append_items(List& target, List&& source) {
    target.items.insert(target.items.end(), std::make_move_iterator(source.items.begin()),
                        std::make_move_iterator(source.items.end()));
}

}  // namespace syntax::detail

#endif
