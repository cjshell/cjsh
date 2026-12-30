/*
  dialect_expansion.h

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

#ifndef CJSH_CORE_SRC_DIALECT_DIALECT_EXPANSION_H
#define CJSH_CORE_SRC_DIALECT_DIALECT_EXPANSION_H

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "expansion_engine.h"
#include "interpreter.h"

class VariableManager;
class PatternMatcher;

struct DialectExpansion {
    using Fields = ShellScriptInterpreter::ArrayFields;
    std::string (*key)(std::string_view source, std::string expanded);
    std::string_view (*search_flags)(std::string_view key);
    std::vector<std::string> (*search)(const VariableManager&, const PatternMatcher&, const Fields&,
                                       std::string_view key, std::optional<size_t>* position,
                                       const std::vector<std::string>* nested, bool nested_array);
    bool (*is_modifier)(std::string_view operation);
    std::string (*modify)(std::string value, std::string_view modifiers,
                          ExpansionEngine::ModifierSource);
    size_t (*word_count)(const Fields&, const std::vector<std::string>&);
    void (*set_flags)(Fields&, std::string_view flags, bool associative);
    void (*apply_flags)(const Fields&, std::vector<std::string>&, bool quoted);
};

#endif  // CJSH_CORE_SRC_DIALECT_DIALECT_EXPANSION_H
