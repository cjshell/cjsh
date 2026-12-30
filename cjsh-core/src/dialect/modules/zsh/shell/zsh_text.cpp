/*
  zsh_text.cpp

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

#include "zsh_text.h"
#include "dialect_profile.h"

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <cwctype>
#include <string>
#include <string_view>

#include "shell.h"

namespace zsh_text {
namespace {

bool zsh_printable(wint_t ch) {
#ifdef __APPLE__
    // System Zsh uses the Unicode 9 width classes for format controls.
    if (ch == 0xad || ch == 0x70f || (ch >= 0x180b && ch <= 0x180e) ||
        (ch >= 0x200b && ch <= 0x200f) || (ch >= 0x2028 && ch <= 0x202e) ||
        (ch >= 0x206a && ch <= 0x206f) || ch == 0xfeff || (ch >= 0xfff9 && ch <= 0xfffb)) {
        return false;
    }
    if (ch >= 0xa0 && std::iswcntrl(ch) != 0) {
        return true;
    }
#endif
    return std::iswprint(ch) != 0;
}

}  // namespace

Character next(std::string_view text, bool multibyte) {
    const auto byte = static_cast<unsigned char>(text.front());
    if (byte < 0x80) {
        return {byte, 1, byte >= 0x20 && byte != 0x7f};
    }
    if (multibyte && MB_CUR_MAX > 1) {
        wchar_t wc = 0;
        std::mbstate_t state{};
        const auto length = std::mbrtowc(&wc, text.data(), text.size(), &state);
        if (length > 0 && length <= text.size()) {
            const auto value = static_cast<wint_t>(wc);
            return {value, length, zsh_printable(value)};
        }
    }
#ifdef __APPLE__
    // System Zsh treats printable Latin-1 bytes as text in a single-byte locale.
    const bool printable = multibyte && MB_CUR_MAX == 1 && byte >= 0xa0 && byte != 0xad;
#else
    const bool printable = std::isprint(byte) != 0;
#endif
    return {byte, 1, printable};
}

bool needs_escapes(std::string_view text) {
    const bool raw = shell->get_shell_option(ShellOption::PrintEightBit);
    while (!text.empty()) {
        const auto ch = next(text, !raw);
        if (!ch.printable && (!raw || ch.value < 0x80)) {
            return true;
        }
        text.remove_prefix(ch.length);
    }
    return false;
}

std::string visible(std::string_view text, bool quoted) {
    const bool raw = shell->get_shell_option(ShellOption::PrintEightBit);
    std::string out;
    out.reserve(text.size());
    while (!text.empty()) {
        const auto ch = next(text, !raw);
        if (ch.printable || (raw && ch.value >= 0x80)) {
            if (quoted && (ch.value == '\\' || ch.value == '\'')) {
                out += '\\';
            }
            out.append(text, 0, ch.length);
        } else if (ch.value >= 0x100) {
            char escape[11];
            (void)std::snprintf(escape, sizeof(escape), ch.value < 0x10000 ? "\\u%04x" : "\\U%08x",
                                static_cast<unsigned>(ch.value));
            out += escape;
        } else {
            auto byte = static_cast<unsigned char>(ch.value);
            if (byte >= 0x80) {
                out += "\\M-";
                byte &= 0x7f;
            }
            if (byte == '\t' || byte == '\n') {
                out += byte == '\t' ? "\\t" : "\\n";
            } else if (byte < 0x20 || byte == 0x7f) {
                out += quoted ? "\\C-" : "^";
                out += static_cast<char>(byte ^ 0x40);
            } else {
                out += static_cast<char>(byte);
            }
        }
        text.remove_prefix(ch.length);
    }
    return out;
}

}  // namespace zsh_text

config::CharacterWidth config::zsh_character_width(std::string_view text) {
    const auto ch = zsh_text::next(text, shell && shell->get_shell_option(ShellOption::Multibyte));
    return {ch.length, ch.printable};
}
