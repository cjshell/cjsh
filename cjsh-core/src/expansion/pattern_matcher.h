/*
  pattern_matcher.h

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

#ifndef CJSH_CORE_SRC_EXPANSION_PATTERN_MATCHER_H
#define CJSH_CORE_SRC_EXPANSION_PATTERN_MATCHER_H

#include <cstddef>
#include <optional>
#include <string>
#include <utility>
#include <vector>

class PatternMatcher {
   public:
    PatternMatcher() = default;
    ~PatternMatcher() = default;

    PatternMatcher(const PatternMatcher&) = delete;
    PatternMatcher& operator=(const PatternMatcher&) = delete;
    PatternMatcher(PatternMatcher&&) = default;
    PatternMatcher& operator=(PatternMatcher&&) = default;

    static bool negates_bracket(char first);
    static bool can_match_substitution(const std::string& pattern);
    static bool has_unclosed_group_or_bracket(const std::string& pattern);
    // True when parentheses alone make a group, as in Zsh.
    static bool supports_groups();
    // True when a match of PATTERN gives captures, as with (#m) and (#b) in Zsh.
    static bool records_match(const std::string& pattern);
    struct Captures {
        bool whole = false;
        std::vector<std::pair<size_t, size_t>> groups;
    };
    // The captures of a match from BEGIN to END. Anchors such as (#s) refer to the complete TEXT.
    static Captures match_captures(const std::string& text, size_t begin, size_t end,
                                   const std::string& pattern);
    bool matches_pattern(const std::string& text, const std::string& pattern,
                         bool top_level_alternatives = false, Captures* captures = nullptr) const;

    // One endpoint per starting byte, or string::npos when no substring matches.
    // Repeating/negated extended groups return nullopt for the general matcher;
    // ordinary globs and nested @() and ?() alternatives share suffix results.
    // In UTF-8 locales, ASCII literal/*/? patterns use character boundaries;
    // libc can also exclude a single bracket expression from ASCII text.
    // Other multibyte encodings, unsupported patterns, and byte retries use the general matcher.
    std::optional<std::vector<size_t>> match_end_positions(const std::string& text,
                                                           const std::string& pattern,
                                                           bool longest) const;
};

#endif  // CJSH_CORE_SRC_EXPANSION_PATTERN_MATCHER_H
