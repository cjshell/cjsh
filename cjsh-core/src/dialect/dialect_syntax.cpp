/*
  dialect_syntax.cpp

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

#include "dialect_syntax.h"

#include <cstddef>
#include <optional>
#include <string_view>

#include "shell_dialect.h"

namespace syntax {

ParameterPrefix parameter_prefix(std::string_view text) {
    const auto* parameters = config::active_profile().grammar.parameter_syntax;
    return parameters ? parameters->prefix(text) : ParameterPrefix{};
}

std::string_view parameter_flags(std::string_view& text, bool* indirect) {
    const auto* parameters = config::active_profile().grammar.parameter_syntax;
    return parameters ? parameters->flags(text, indirect) : std::string_view{};
}

size_t number_pattern_size(std::string_view text) {
    const auto* patterns = config::active_profile().grammar.pattern_syntax;
    return patterns ? patterns->number_size(text) : 0;
}

std::optional<GlobQualifiers> glob_qualifiers(std::string_view text) {
    const auto* patterns = config::active_profile().grammar.pattern_syntax;
    return patterns ? patterns->qualifiers(text) : std::nullopt;
}

bool may_have_extended_pattern(std::string_view text) {
    const auto* patterns = config::active_profile().grammar.pattern_syntax;
    return patterns && patterns->may_match(text);
}

bool has_extglob_operator(std::string_view text) {
    const auto* patterns = config::active_profile().grammar.pattern_syntax;
    return patterns && patterns->has_extglob(text);
}

bool has_unclosed_glob_bracket(std::string_view text) {
    const auto* patterns = config::active_profile().grammar.pattern_syntax;
    return patterns && patterns->unclosed_bracket(text);
}

}  // namespace syntax
