/*
  agent_text.cpp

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

#include "agent_text.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string>
#include <string_view>

#include "string_utils.h"

namespace agent_text {

struct Language {
    // Each list has a space before and after every word.
    std::string_view names;
    std::string_view comment;
    std::string_view open;
    std::string_view close;
    std::string_view quotes;
    // These quotes can enclose more than one line.
    std::string_view blocks;
    std::string_view keywords;
    enum Rule : std::uint8_t {
        None = 0,
        Variables = 1,
        Caseless = 2,
        TripleQuotes = 4,
        Directives = 8,
        // A comment marker needs a blank before it. A backslash is literal in single quotes.
        Shell = 16,
        // A single quote can also start a name, such as a Rust lifetime.
        CharacterQuotes = 32,
        Tags = 64,
    };
    unsigned rules;
};

namespace {
constexpr Language languages[] = {
    {" c h cpp c++ cc cxx hpp hh objc objective-c ino glsl hlsl cuda ", "//", "/*", "*/", "\"'", "",
     " alignas alignof and asm auto bool break case catch char class co_await co_return co_yield "
     "concept const const_cast consteval constexpr constinit continue decltype default delete do "
     "double dynamic_cast else enum explicit export extern false final float for friend goto if "
     "inline int long mutable namespace new noexcept not nullptr NULL operator or override "
     "private protected public register reinterpret_cast requires restrict return short signed "
     "sizeof static static_assert static_cast struct switch template this thread_local throw "
     "true try typedef typeid typename union unsigned using virtual void volatile while ",
     Language::Directives},
    {" java kotlin kt kts scala groovy gradle cs csharp c# dart swift proto protobuf ", "//", "/*",
     "*/", "\"'", "",
     " abstract actor any as assert async await base bool boolean break byte case catch char "
     "checked class companion const continue data decimal default defer def do double else enum "
     "event extends extension false fileprivate final finally float for foreach fun func get "
     "guard if implements import in init int interface internal is let lateinit lazy lock long "
     "message mutating namespace native new nil null object open operator out override package "
     "private protected protocol public readonly record ref repeated required return sealed self "
     "service set short static string struct super suspend switch synchronized this throw throws "
     "trait true try typealias typeof using val var virtual void volatile when where while with "
     "yield ",
     Language::TripleQuotes},
    {" js javascript mjs cjs jsx ts typescript mts cts tsx ", "//", "/*", "*/", "\"'`", "`",
     " abstract any as async await boolean break case catch class const constructor continue "
     "debugger declare default delete do else enum export extends false finally for from function "
     "get if implements import in infer instanceof interface is keyof let namespace never new "
     "null number object of private protected public readonly return satisfies set static string "
     "super switch symbol this throw true try type typeof undefined unknown var void while with "
     "yield ",
     Language::None},
    {" go golang ", "//", "/*", "*/", "\"'`", "`",
     " any bool break byte case chan const continue default defer else error fallthrough false "
     "float32 float64 for func go goto if import int int32 int64 interface iota map nil package "
     "range return rune select string struct switch true type uint uint32 uint64 var ",
     Language::None},
    {" rust rs ", "//", "/*", "*/", "\"'", "\"",
     " as async await bool box break char const continue crate dyn else enum extern f32 f64 false "
     "fn for i16 i32 i64 i8 if impl in isize let loop match mod move mut pub ref return Self self "
     "static str struct super trait true type u16 u32 u64 u8 unsafe use usize where while ",
     Language::CharacterQuotes},
    {" zig ", "//", "", "", "\"'", "",
     " and anytype bool break catch comptime const continue defer else enum error export extern "
     "false fn for if inline null or orelse pub return struct switch test true try undefined "
     "union unreachable usingnamespace var void while ",
     Language::None},
    {" php ", "//", "/*", "*/", "\"'", "\"'",
     " abstract array as break case catch class const continue declare default do echo else elseif "
     "enum extends false final finally fn for foreach function if implements include instanceof "
     "interface match namespace new null private protected public readonly require require_once "
     "return self static string switch this throw trait true try use var void while yield ",
     Language::Variables},
    {" py python python3 pyi pycon starlark bazel ", "#", "", "", "\"'", "",
     " and as assert async await break case class continue def del elif else except False finally "
     "for from global if import in is lambda match None nonlocal not or pass raise return self "
     "True try while with yield ",
     Language::TripleQuotes},
    {" rb ruby ex elixir cr crystal ", "#", "", "", "\"'", "\"",
     " alias and begin break case class def defmodule defp do else elsif end ensure false fn for "
     "if in module next nil not or redo require rescue retry return self super then true undef "
     "unless until use when while yield ",
     Language::None},
    {" sh bash zsh shell console shell-session shellscript cjsh ksh dash fish ", "#", "", "", "\"'",
     "\"'",
     " alias break case cd continue do done echo elif else end esac eval exec exit export fi for "
     "function if in local printf read readonly return select set shift source test then trap "
     "unset until while ",
     Language::Variables | Language::Shell},
    {" yaml yml toml ini conf cfg properties dotenv env dockerfile docker make makefile cmake nix "
     "hcl terraform tf ",
     "#", "", "", "\"'", "",
     " ADD ARG CMD COPY else elseif endforeach endfunction endif ENTRYPOINT ENV EXPOSE false FROM "
     "foreach function if in inherit let null off on resource rec RUN set then true USER variable "
     "VOLUME with WORKDIR yes no ",
     Language::Variables | Language::Shell},
    {" json jsonc json5 jsonl ndjson ", "//", "/*", "*/", "\"'", "", " false null true ",
     Language::None},
    {" sql mysql postgres postgresql psql sqlite plsql tsql ", "--", "/*", "*/", "'\"", "'",
     " add all alter and as asc begin between by cascade case check column commit constraint "
     "create cross database default delete desc distinct drop else end exists false foreign from "
     "full function grant group having if in index inner insert into is join key left like limit "
     "not null offset on or order outer over partition primary references returning right "
     "rollback select set table then transaction true truncate union unique update using values "
     "view when where with ",
     Language::Caseless},
    {" lua ", "--", "--[[", "]]", "\"'", "",
     " and break do else elseif end false for function goto if in local nil not or repeat return "
     "then true until while ",
     Language::None},
    {" haskell hs elm ada vhdl ", "--", "", "", "\"'", "",
     " and begin case class data deriving do else elsif end False function if import in infixl "
     "infixr instance is let module newtype not of or procedure return then True type where while ",
     Language::CharacterQuotes},
    {" css scss sass less ", "", "/*", "*/", "\"'", "",
     " auto block flex grid important inherit initial inline none unset ", Language::None},
    {" html xml svg xhtml vue svelte plist xaml ", "", "<!--", "-->", "\"'", "", "",
     Language::Tags},
    {" perl pl r julia jl tcl awk ", "#", "", "", "\"'", "",
     " and begin break do else elseif elsif end FALSE for foreach function if in last library "
     "local module my next not NULL or our package print return struct sub then TRUE unless until "
     "use using while ",
     Language::Variables},
    {" lisp clojure clj scheme racket elisp emacs-lisp asm nasm ", ";", "", "", "\"", "\"",
     " cond def defmacro defn defun defvar do fn if lambda let let* loop nil ns progn quote recur "
     "require set! setq t when ",
     Language::None},
    {" diff patch ", "", "", "", "", "", "", Language::None},
};

constexpr std::string_view keyword_style = "cjsh-keyword";
constexpr std::string_view string_style = "cjsh-string";
constexpr std::string_view comment_style = "cjsh-comment";
constexpr std::string_view number_style = "cjsh-number";
constexpr std::string_view variable_style = "cjsh-variable";

bool contains_word(std::string_view list, std::string_view word) {
    for (size_t at = list.find(word); at != std::string_view::npos; at = list.find(word, at + 1)) {
        if (at > 0 && list[at - 1] == ' ' && list[at + word.size()] == ' ') {
            return true;
        }
    }
    return false;
}

bool starts_with(std::string_view text, std::string_view prefix) {
    return !prefix.empty() && text.substr(0, prefix.size()) == prefix;
}

bool is_name(char c) {
    return c == '_' || (c & 0x80) != 0 || std::isalnum(static_cast<unsigned char>(c)) != 0;
}

bool is_digit(char c) {
    return c >= '0' && c <= '9';
}

size_t name_end(std::string_view code, size_t at) {
    while (at < code.size() && is_name(code[at])) {
        ++at;
    }
    return at;
}

std::string_view diff_style(std::string_view line) {
    if (starts_with(line, "+++") || starts_with(line, "---") || starts_with(line, "diff ") ||
        starts_with(line, "index ")) {
        return "cjsh-agent-strong";
    }
    return starts_with(line, "@@")  ? "cjsh-agent-marker"
           : starts_with(line, "+") ? "cjsh-agent-success"
           : starts_with(line, "-") ? "cjsh-agent-failure"
                                    : "";
}

// Return the size of a variable reference, such as $name, ${name} or $1.
size_t variable_size(std::string_view code) {
    if (code.size() < 2) {
        return 0;
    }
    if (code[1] == '{') {
        const size_t end = code.find('}');
        return end == std::string_view::npos ? 0 : end + 1;
    }
    if (std::string_view("?!#@*$-").find(code[1]) != std::string_view::npos) {
        return 2;
    }
    const size_t end = name_end(code, 1);
    return end > 1 ? end : 0;
}

// Return the size of a character literal, or zero for a quote that starts a name.
size_t character_size(std::string_view code) {
    size_t at = 1;
    if (at < code.size() && code[at] == '\\') {
        const size_t end = code.find('\'', at + 2);
        return end == std::string_view::npos || end > 12 ? 0 : end + 1;
    }
    do {
        ++at;
    } while (at < code.size() && (code[at] & 0xc0) == 0x80);
    return at < code.size() && code[at] == '\'' ? at + 1 : 0;
}
}  // namespace

std::string escape(std::string_view text) {
    std::string result;
    result.reserve(text.size());
    for (char c : text) {
        if (c == '[' || c == '\\') {
            result.push_back('\\');
        }
        result.push_back(c);
    }
    return result;
}

std::string styled(std::string_view style, std::string_view text) {
    if (style.empty() || text.empty()) {
        return escape(text);
    }
    std::string result = "[";
    result.append(style).append("]").append(escape(text)).append("[/]");
    return result;
}

Highlighter::Highlighter(std::string_view name) {
    const auto lower = string_utils::to_lower_copy(std::string(name));
    const auto* match =
        std::find_if(std::begin(languages), std::end(languages), [&](const Language& language) {
            return !lower.empty() && lower.find(' ') == std::string::npos &&
                   contains_word(language.names, lower);
        });
    language_ = match == std::end(languages) ? nullptr : match;
}

// Consume the rest of a string or comment, up to its closing marker.
std::string Highlighter::finish_region(std::string_view& code) {
    size_t at = 0;
    while (at < code.size() && !starts_with(code.substr(at), closing_)) {
        at += escapes_ && code[at] == '\\' ? 2 : 1;
    }
    const auto style = style_;
    if (at < code.size()) {
        at += closing_.size();
        closing_ = {};
    }
    const auto region = code.substr(0, at);
    code.remove_prefix(region.size());
    return styled(style, region);
}

std::string Highlighter::line(std::string_view code) {
    if (language_ == nullptr) {
        return escape(code);
    }
    const auto& rules = *language_;
    if (rules.names == " diff patch ") {
        return styled(diff_style(code), code);
    }
    std::string result;
    char start = ' ';
    if (!closing_.empty()) {
        result = finish_region(code);
        start = '"';
    }
    size_t plain = 0;
    size_t at = 0;
    auto emit = [&](std::string_view style, size_t size) {
        result += escape(code.substr(plain, at - plain));
        result += styled(style, code.substr(at, size));
        at += size;
        plain = at;
    };
    auto region = [&](std::string_view closing, std::string_view style, bool escapes,
                      size_t opening) {
        result += escape(code.substr(plain, at - plain));
        result += styled(style, code.substr(at, opening));
        code.remove_prefix(at + opening);
        closing_ = closing;
        style_ = style;
        escapes_ = escapes;
        result += finish_region(code);
        plain = at = 0;
        start = '"';
    };
    while (at < code.size()) {
        const auto rest = code.substr(at);
        const char c = rest.front();
        const bool shell = (rules.rules & Language::Shell) != 0;
        const char previous = at > 0 ? code[at - 1] : start;
        if (starts_with(rest, rules.open)) {
            region(rules.close, comment_style, false, rules.open.size());
        } else if (starts_with(rest, rules.comment) &&
                   (!shell || previous == ' ' || previous == '\t')) {
            emit(comment_style, rest.size());
        } else if ((rules.rules & Language::TripleQuotes) != 0 && (c == '"' || c == '\'') &&
                   starts_with(rest, c == '"' ? "\"\"\"" : "\'\'\'")) {
            region(c == '"' ? "\"\"\"" : "\'\'\'", string_style, true, 3);
        } else if (rules.quotes.find(c) != std::string_view::npos) {
            const bool single = c == '\'';
            const size_t literal = single ? character_size(rest) : 0;
            const auto quote = rules.quotes.substr(rules.quotes.find(c), 1);
            if (single && (rules.rules & Language::CharacterQuotes) != 0) {
                if (literal == 0) {
                    ++at;
                } else {
                    emit(string_style, literal);
                }
            } else if (rules.blocks.find(c) != std::string_view::npos ||
                       rest.find(c, 1) != std::string_view::npos) {
                region(quote, string_style, !shell || !single, 1);
                if (rules.blocks.find(c) == std::string_view::npos) {
                    closing_ = {};
                }
            } else {
                // An apostrophe in a comment or in text does not start a string.
                ++at;
            }
        } else if (c == '$' && (rules.rules & Language::Variables) != 0 &&
                   variable_size(rest) > 0) {
            emit(variable_style, variable_size(rest));
        } else if (c == '#' && (rules.rules & Language::Directives) != 0) {
            emit(keyword_style, name_end(rest, 1));
        } else if (c == '<' && (rules.rules & Language::Tags) != 0) {
            const size_t name = rest.size() > 1 && rest[1] == '/' ? 2 : 1;
            size_t end = name;
            while (end < rest.size() && (is_name(rest[end]) || rest[end] == '-')) {
                ++end;
            }
            emit(keyword_style, end);
        } else if (is_digit(c)) {
            size_t end = 1;
            while (end < rest.size() && (is_name(rest[end]) || rest[end] == '.')) {
                ++end;
            }
            emit(number_style, end);
        } else if (is_name(c)) {
            const size_t end = name_end(rest, 0);
            const auto name = rest.substr(0, end);
            const bool keyword =
                (rules.rules & Language::Caseless) != 0
                    ? contains_word(rules.keywords, string_utils::to_lower_copy(std::string(name)))
                    : contains_word(rules.keywords, name);
            if (keyword) {
                emit(keyword_style, end);
            } else {
                at += end;
            }
        } else {
            ++at;
        }
    }
    return result + escape(code.substr(plain));
}
}  // namespace agent_text
