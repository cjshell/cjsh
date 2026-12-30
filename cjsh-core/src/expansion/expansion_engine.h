/*
  expansion_engine.h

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

#ifndef CJSH_CORE_SRC_EXPANSION_EXPANSION_ENGINE_H
#define CJSH_CORE_SRC_EXPANSION_EXPANSION_ENGINE_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

class Shell;

class ExpansionEngine {
   public:
    static constexpr size_t MAX_EXPANSION_SIZE = 10000000;
    static constexpr size_t MAX_BRACE_NESTING_DEPTH = 128;
    static constexpr size_t MAX_BRACE_PRODUCT_SIZE = MAX_EXPANSION_SIZE * 2;

    explicit ExpansionEngine(Shell* shell = nullptr);

    std::optional<size_t> brace_range_size(std::string_view text) const;

    static bool glob_sort_less(std::string_view left, std::string_view right, bool numeric,
                               bool ignore_case);
    enum class ModifierSource : std::uint8_t {
        Parameter,
        Glob
    };
    static std::string apply_modifiers(std::string value, std::string_view modifiers,
                                       ModifierSource source = ModifierSource::Parameter);
    std::vector<std::string> expand_braces(const std::string& pattern);
    std::vector<std::string> expand_wildcards(const std::string& pattern);

   private:
    Shell* shell;

    std::vector<std::string> expand_braces_impl(const std::string& pattern, size_t depth,
                                                size_t max_results, bool& exceeded);

    template <typename T>
    void expand_range(T start, T end, std::vector<std::string>& result, long long stride = 1,
                      size_t numeric_width = 0);
};

#endif  // CJSH_CORE_SRC_EXPANSION_EXPANSION_ENGINE_H
