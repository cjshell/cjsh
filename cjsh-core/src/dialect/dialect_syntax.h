/*
  dialect_syntax.h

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

#ifndef CJSH_CORE_SRC_DIALECT_DIALECT_SYNTAX_H
#define CJSH_CORE_SRC_DIALECT_DIALECT_SYNTAX_H

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace syntax {

struct GrammarRules;
struct List;
struct Pipeline;
struct Span;
struct WordPart;

struct ValidationIssue {
    std::string code;
    std::string message;
};

struct DialectValidation {
    void (&prepare_execution)(GrammarRules&);
    std::optional<ValidationIssue> (&list)(const List&, std::string_view);
    std::optional<ValidationIssue> (&pipeline)(const Pipeline&, std::string_view,
                                               bool check_builtins);
};

struct ParameterModifier {
    std::string_view separator;
    std::string_view count;
    size_t length = 0;
    char operation = 0;
    bool global = false;
    bool words = false;
    bool repeat = false;
};

struct ParameterPrefix {
    size_t size = 0;
    std::optional<bool> split;
    std::optional<bool> expand;
    std::optional<bool> glob;
};

// The result when the slash after a replacement pattern stands inside an expansion or a quote.
struct SplitPattern {
    std::string error;
    // Expand the parts before the error, and then these parts.
    bool expand = false;
    std::vector<const WordPart*> parts;
    // The pattern is its own source text, without expansions.
    bool literal = false;
};

struct ParameterSyntax {
    ParameterModifier (&modifier)(std::string_view);
    ParameterPrefix (&prefix)(std::string_view);
    std::string_view (&flags)(std::string_view&, bool*);
    SplitPattern (&split_pattern)(const WordPart&, std::string_view, Span);
    // The commands that a replacement runs if the slash before it divides a backquote.
    std::optional<std::vector<std::string>> (&split_commands)(const WordPart&, std::string_view,
                                                              size_t, bool);
};

struct GlobQualifiers {
    struct Filter {
        char type;
        bool invert;
        bool follow;
    };
    std::vector<Filter> filters;
    std::string_view modifiers;
    std::optional<bool> numeric;
    std::optional<bool> dots;
    std::optional<bool> nullglob;
    char order = 'n';
    bool reverse = false;
    long long first = 1;
    long long last = -1;
};

struct PatternSyntax {
    size_t (&number_size)(std::string_view);
    std::optional<GlobQualifiers> (&qualifiers)(std::string_view);
    bool (&may_match)(std::string_view);
    bool (&has_extglob)(std::string_view);
    bool (&unclosed_bracket)(std::string_view);
};

// The lexer uses its explicit grammar. Expansion uses the current profile.
ParameterPrefix parameter_prefix(std::string_view text);
std::string_view parameter_flags(std::string_view& text, bool* indirect = nullptr);
size_t number_pattern_size(std::string_view text);
std::optional<GlobQualifiers> glob_qualifiers(std::string_view text);
bool may_have_extended_pattern(std::string_view text);
bool has_extglob_operator(std::string_view text);
bool has_unclosed_glob_bracket(std::string_view text);

}  // namespace syntax

#endif  // CJSH_CORE_SRC_DIALECT_DIALECT_SYNTAX_H
