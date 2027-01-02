/*
  test_pattern_endpoints.cpp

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
#include <clocale>
#include <cstddef>
#include <cstdio>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "pattern_matcher.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"
#include "string_utils.h"
#include "test_support.h"

std::unique_ptr<Shell> shell;

bool check_multibyte_endpoints(PatternMatcher& matcher, test_support::Counts& counts) {
    const std::string saved_locale = std::setlocale(LC_ALL, nullptr);
    bool have_locale = false;
    for (const char* locale : {"C.UTF-8", "en_US.UTF-8", "UTF-8"}) {
        if (std::setlocale(LC_ALL, locale) != nullptr) {
            have_locale = true;
            break;
        }
    }
    if (!have_locale) {
        (void)std::printf("SKIP: multibyte endpoint checks require a UTF-8 locale\n");
        ++counts.skipped;
        return true;
    }
    const std::vector<std::string> patterns = {"",      "*",    "?",    "??",  "?*",   "*?",
                                               "a*",    "*z",   "a?b",  "*/*", "\\?",  "\\*",
                                               "a\\*b", "*\\?", "*\\[", "[",   "\\\\", "a?*?"};
    const std::vector<std::string> texts = {"",       "a",       u8"é",       u8"aé", u8"éa",
                                            u8"é😀z", u8"αβ/文", u8"e\u0301", "*",    "?",
                                            "[",      "a*b",     "a?b",       "a\\b"};
    for (bool extglob : {false, true}) {
        config::extglob_enabled = extglob;
        for (const auto& pattern : patterns) {
            for (const auto& text : texts) {
                const auto offsets = string_utils::character_offsets(text);
                for (bool longest : {false, true}) {
                    const auto endpoints = matcher.match_end_positions(text, pattern, longest);
                    if (!counts.check(endpoints && endpoints->size() == text.size() + 1)) {
                        (void)std::fprintf(stderr, "missing multibyte endpoints: %s\n",
                                           pattern.c_str());
                        return false;
                    }
                    for (size_t begin = 0; begin <= text.size(); ++begin) {
                        size_t expected = std::string::npos;
                        if (std::binary_search(offsets.begin(), offsets.end(), begin)) {
                            for (size_t end : offsets) {
                                if (end >= begin && matcher.matches_pattern(
                                                        text.substr(begin, end - begin), pattern)) {
                                    expected = end;
                                    if (!longest) {
                                        break;
                                    }
                                }
                            }
                        }
                        if (!counts.check((*endpoints)[begin] == expected)) {
                            (void)std::fprintf(stderr,
                                               "multibyte endpoint mismatch: text=%s pattern=%s "
                                               "start=%zu longest=%d expected=%zu got=%zu\n",
                                               text.c_str(), pattern.c_str(), begin, longest,
                                               expected, (*endpoints)[begin]);
                            return false;
                        }
                    }
                }
            }
        }
    }
    const auto missing_digits = matcher.match_end_positions("letters", "[0-9]", true);
    const auto digit = matcher.match_end_positions("letter7", "[0-9]", true);
    if (!counts.check(missing_digits == std::vector<size_t>(8, std::string::npos)) ||
        !counts.check(!digit || (digit->size() == 8 && (*digit)[6] == 7))) {
        return false;
    }
    const struct {
        const char* text;
        const char* pattern;
        bool expected;
    } characters[] = {
        {u8"é", "?", true},
        {u8"é", "??", false},
        {u8"é", "[[:alpha:]]", true},
        {u8"é", "[a-z]", false},
        {u8"é", u8"[à-ü]", true},
        {u8"é", u8"[!é]", false},
        {u8"é", u8"[!e]", true},
        {u8"éa", u8"é*", true},
        {u8"αβγ", u8"α*γ", true},
        {u8"αβγ", u8"αβ*βγ", false},
        {u8"éø", u8"é*ø", true},
        {u8"aé", "a*\xA9", false},
        {"a*bb", "a\\**b", true},
        {"a?b", "a*\\?b", true},
        {u8"μ", "@(?)", true},
        {u8"μ", "!(?)", false},
        {u8"μμ", "+(?)", true},
        {u8"μ", "!(a)", true},
        {u8"aμb", u8"a@(μ|x)b", true},
        {u8"é", "[[:word:]]", true},
        {u8"é", "[[:ascii:]]", false},
        {"_", "[[:word:]]", true},
        {"-", "[[.hyphen.]]", true},
        {"a", "[[.nosuch.]a]", true},
        {"b", "[a\\-c]", false},
        {"-", "[a\\-c]", true},
        {"]", "[a\\]]", true},
        {"[", "[[:alpha]", true},
        {"5", "[![:nosuch:]]", true},
        {"b", "[c-ab]", true},
    };
    config::extglob_enabled = true;
    for (const auto& entry : characters) {
        const std::string text = entry.text;
        const auto endpoints = matcher.match_end_positions(text, entry.pattern, true);
        if (!counts.check(matcher.matches_pattern(text, entry.pattern) == entry.expected) ||
            !counts.check(!endpoints || ((*endpoints)[0] == text.size()) == entry.expected)) {
            (void)std::fprintf(stderr, "character mismatch: text=%s pattern=%s\n", entry.text,
                               entry.pattern);
            return false;
        }
    }
    config::extglob_enabled = false;
    if (!counts.check(matcher.matches_pattern("125", "*[05]")) ||
        !counts.check(!matcher.matches_pattern("124", "*[05]")) ||
        !counts.check(
            matcher.matches_pattern("report_2026A", "[a-z]*_[0-9][0-9][0-9][0-9][A-Z]")) ||
        !counts.check(matcher.matches_pattern(u8"αβγ", u8"*γ")) ||
        !counts.check(matcher.matches_pattern(u8"αβγ", u8"α*")) ||
        !counts.check(matcher.matches_pattern(u8"αβγ", u8"αβγ")) ||
        !counts.check(matcher.matches_pattern(u8"αβγ", "*"))) {
        (void)std::fprintf(stderr, "multibyte pattern fast-path mismatch\n");
        return false;
    }
    // Each byte that is not a character counts as one character.
    if (!counts.check(matcher.matches_pattern("\xC3", "?")) ||
        !counts.check(matcher.matches_pattern("\xFFz", "??")) ||
        !counts.check(!matcher.matches_pattern("\xFF", "\xFE")) ||
        !counts.check(!matcher.matches_pattern("\xFF", "[\xFE]"))) {
        (void)std::fprintf(stderr, "invalid multibyte input mismatch\n");
        return false;
    }
    // The first byte of a character can give a group the same endpoint two times.
    config::extglob_enabled = true;
    std::string accents;
    for (int i = 0; i < 100; ++i) {
        accents += u8"é";
    }
    if (!counts.check(matcher.matches_pattern(accents, "*(*(*(@(*?(\xC3)?))))")) ||
        !counts.check(!matcher.matches_pattern(accents, "*(*(*(@(*?(\xC3)?))))a"))) {
        (void)std::fprintf(stderr, "repeated endpoint mismatch\n");
        return false;
    }
    config::extglob_enabled = false;
    (void)std::setlocale(LC_ALL, saved_locale.c_str());
    // The cache must not keep the characters of the previous locale.
    (void)std::setlocale(LC_ALL, "C");
    const bool bytes = counts.check(matcher.matches_pattern(u8"é", "??")) &&
                       counts.check(!matcher.matches_pattern(u8"é", "?"));
    (void)std::setlocale(LC_ALL, saved_locale.c_str());
    return bytes;
}

// A Zsh substitution finds the captures of each match, so the offset of a match must not add work.
bool check_capture_growth(test_support::Counts& counts) {
    const auto zsh =
        std::find_if(std::begin(config::dialects), std::end(config::dialects),
                     [](const auto& dialect) { return dialect.id == config::ShellDialect::Zsh; });
    if (zsh == std::end(config::dialects)) {
        (void)std::printf("SKIP: capture checks require the Zsh dialect\n");
        ++counts.skipped;
        return true;
    }
    const auto saved_dialect = config::shell_dialect();
    config::set_shell_dialect(zsh->id);
    cjsh_env::reset_shell_state();
    shell = std::make_unique<Shell>();
    shell->set_shell_option(ShellOption::Extglob, true);
    const std::string near(100, 'a');
    const std::string far(1000000, 'a');
    const std::string pattern = "(#b)((a))";
    bool captured = true;
    const double ratio = test_support::paired_growth(near, far, [&](std::string_view view) {
        const auto& text = view.size() == near.size() ? near : far;
        const size_t begin = text.size() - 1;
        const auto captures =
            PatternMatcher::match_captures(text, begin, text.size(), pattern).groups;
        captured = captured && captures.size() == 2 &&
                   captures.back() == std::make_pair(begin, text.size());
    });
    shell.reset();
    config::set_shell_dialect(saved_dialect);
    if (!counts.check(captured) || !counts.check(ratio < 16)) {
        (void)std::fprintf(stderr, "late captures take %.1f times as long (limit 16)\n", ratio);
        return false;
    }
    return true;
}

int run_test(test_support::Counts& counts) {
    PatternMatcher matcher;
    config::extglob_enabled = false;
    const std::string sample = "aababb";
    const std::string glob = "a*b";
    const size_t missing = std::string::npos;
    const auto shortest = matcher.match_end_positions(sample, glob, false);
    const auto longest = matcher.match_end_positions(sample, glob, true);
    if (!counts.check(test_support::expect(
            shortest == std::vector<size_t>{3, 3, missing, 5, missing, missing, missing},
            "the shortest glob match ends at the first b after a"))) {
        return 1;
    }
    if (!counts.check(test_support::expect(
            longest == std::vector<size_t>{6, 6, missing, 6, missing, missing, missing},
            "the longest glob match ends at the final b"))) {
        return 1;
    }
    volatile size_t result_size = 0;
    test_support::report_function_time("PatternMatcher::match_end_positions", "cached_glob", [&] {
        const auto endpoints = matcher.match_end_positions(sample, glob, true);
        result_size = endpoints ? endpoints->size() : 0;
    });
    (void)result_size;
    counts.check(test_support::expect(matcher.matches_pattern(sample, glob),
                                      "the glob matches the full sample"));
    volatile bool matched = false;
    test_support::report_function_time("PatternMatcher::matches_pattern", "full_glob_match",
                                       [&] { matched = matcher.matches_pattern(sample, glob); });
    (void)matched;

    const std::string class_sample = "report_2026a.txt";
    const std::string class_glob = "[a-z]*_[0-9][0-9][0-9][0-9]?.txt";
    counts.check(test_support::expect(matcher.matches_pattern(class_sample, class_glob),
                                      "character class glob matches structured filename"));
    volatile bool class_matched = false;
    test_support::report_function_time(
        "PatternMatcher::matches_pattern", "character_class_glob",
        [&] { class_matched = matcher.matches_pattern(class_sample, class_glob); });

    // Exercise negated, literal-dash, and fallback character classes plus 64-slot cache.
    const std::string negated_sample = "report_2026A";
    const std::string negated_glob = "[!0-9]*[!a-z]";
    counts.check(test_support::expect(matcher.matches_pattern(negated_sample, negated_glob) &&
                                          !matcher.matches_pattern("9report_2026A", negated_glob) &&
                                          !matcher.matches_pattern("report_2026a", negated_glob),
                                      "negated character class bitmap matches expected bounds"));
    counts.check(test_support::expect(
        matcher.matches_pattern("a", "[a-]") && matcher.matches_pattern("-", "[a-]") &&
            matcher.matches_pattern("-", "[-a]") && matcher.matches_pattern("]", "[]a]") &&
            matcher.matches_pattern("b", "[!]]") && !matcher.matches_pattern("]", "[!]]"),
        "character class edge literals match correctly"));
    counts.check(test_support::expect(matcher.matches_pattern("a", "[[:alpha:]]") &&
                                          !matcher.matches_pattern("5", "[[:alpha:]]") &&
                                          matcher.matches_pattern("a", "[\\a]"),
                                      "POSIX classes and escapes match in a bracket"));
    for (int d = 0; d < 10; ++d) {
        const std::string pat = "*[" + std::to_string(d) + "]";
        const std::string hit = "num_" + std::to_string(d);
        const std::string miss = "num_" + std::to_string((d + 1) % 10);
        counts.check(matcher.matches_pattern(hit, pat) && !matcher.matches_pattern(miss, pat));
    }
    test_support::report_function_time(
        "PatternMatcher::matches_pattern", "negated_class_glob",
        [&] { class_matched = matcher.matches_pattern(negated_sample, negated_glob); });
    (void)class_matched;

    // Multi-wildcard mismatch must not exhibit exponential backtracking.
    const std::string long_a(2000, 'a');
    counts.check(test_support::expect(!matcher.matches_pattern(long_a, "*a*a*a*a*a*b"),
                                      "multi-wildcard mismatch finishes without backtracking"));

    const std::string tail(1000, 'a');
    counts.check(matcher.matches_pattern(long_a, "a*" + tail));
    counts.check(!matcher.matches_pattern(long_a, "a*" + tail + "b"));
    counts.check(!matcher.matches_pattern(long_a, "a*" + long_a));

    // Compare every starting position against exhaustive full-pattern matching.
    // The reference exercises the existing general matcher, not the endpoint DP.
    const std::vector<std::string> patterns = {"",
                                               "a",
                                               "*",
                                               "?",
                                               "a*b",
                                               "[ab]*",
                                               "[!a]",
                                               "[[:alpha:]]",
                                               "@(a|b)",
                                               "@(a|ab)",
                                               "@(ab|a)b",
                                               "@(a*|b)a",
                                               "@(a|)b",
                                               "@(a|b)*",
                                               "*@(ab|b)",
                                               "?(a|b)",
                                               "?(ab|a)b",
                                               "a?(a|b)*b",
                                               "?()",
                                               "@()",
                                               "@(a|?(b))a",
                                               "?(@(a|ab)|b)?(a)",
                                               "@(a*|?b)*a",
                                               "@(a|b)@(a|b)",
                                               "@([ab]|[!b])",
                                               "@(\\*|a)",
                                               "'@(a|b)'",
                                               "a\\*b"};
    std::vector<std::string> texts = {"", "*", "a*b", "c", "aba c", "@(a|b)"};
    for (size_t length = 1; length <= 6; ++length) {
        for (size_t bits = 0; bits < (size_t{1} << length); ++bits) {
            std::string text(length, 'a');
            for (size_t pos = 0; pos < length; ++pos) {
                if ((bits & (size_t{1} << pos)) != 0) {
                    text[pos] = 'b';
                }
            }
            texts.push_back(std::move(text));
        }
    }

    for (bool enabled : {false, true}) {
        config::extglob_enabled = enabled;
        for (const auto& pattern : patterns) {
            for (const auto& text : texts) {
                for (bool longest : {false, true}) {
                    const auto endpoints = matcher.match_end_positions(text, pattern, longest);
                    if (!counts.check(endpoints && endpoints->size() == text.size() + 1)) {
                        (void)std::fprintf(stderr, "missing endpoints: %s\n", pattern.c_str());
                        return 1;
                    }
                    for (size_t begin = 0; begin <= text.size(); ++begin) {
                        const size_t expected = test_support::reference_endpoint(
                            matcher, text, pattern, begin, longest);
                        if (!counts.check((*endpoints)[begin] == expected)) {
                            (void)std::fprintf(stderr,
                                               "endpoint mismatch: text=%s pattern=%s start=%zu "
                                               "longest=%d extglob=%d expected=%zu got=%zu\n",
                                               text.c_str(), pattern.c_str(), begin, longest,
                                               enabled, expected, (*endpoints)[begin]);
                            return 1;
                        }
                    }
                }
            }
        }
    }

    config::extglob_enabled = true;
    if (!counts.check(matcher.matches_pattern("@(foo", "@(foo")) ||
        !counts.check(!matcher.matches_pattern("foo", "@(foo"))) {
        (void)std::fprintf(stderr, "unclosed extglob was not treated as literal text\n");
        return 1;
    }
    const struct {
        const char* text;
        const char* pattern;
        bool expected;
    } nested_groups[] = {
        // The pattern of issue 419.
        {"C|||||k@((|(YYY(Y+#((YYY(Y+#(", "*+(***+(**(**))||||)", true},
        {"aabb", "+(a|*(b))", true},
        {"abcbbd", "*(a|+(b?(c)))d", true},
        {"abcbbc", "*(a|+(b?(c)))d", false},
        {"a", "!(!(a))", true},
        {"b", "!(!(a))", false},
        {"bab", "+(!(a)b)", true},
        {"ab", "+(!(a)b)", false},
    };
    for (const auto& entry : nested_groups) {
        if (!counts.check(matcher.matches_pattern(entry.text, entry.pattern) == entry.expected)) {
            (void)std::fprintf(stderr, "nested group mismatch: pattern=%s\n", entry.pattern);
            return 1;
        }
    }
    // Long text has endpoints in more than one word of a stored result.
    const std::string long_ab = [] {
        std::string text;
        for (int i = 0; i < 50; ++i) {
            text += "aab";
        }
        return text;
    }();
    if (!counts.check(matcher.matches_pattern(long_ab + "c", "*+(*+(a|*(b)))c")) ||
        !counts.check(!matcher.matches_pattern(long_ab + "c", "*+(*+(a|*(b)))d")) ||
        !counts.check(matcher.matches_pattern(long_ab + "c", "+(+(a)+(b))c")) ||
        !counts.check(!matcher.matches_pattern(long_ab + "ac", "+(+(a)+(b))c")) ||
        !counts.check(matcher.matches_pattern(long_ab + "c", "*(!(*b)|b)c")) ||
        !counts.check(!matcher.matches_pattern(long_ab + "c", "+(!(!(c)))"))) {
        (void)std::fprintf(stderr, "nested groups do not match a long text correctly\n");
        return 1;
    }
    // Each level of nested groups adds work. It must not multiply the work.
    const std::string repeated_a(12, 'a');
    for (const std::string open : {"+(*", "!(*", "*(?*", "@(*"}) {
        const auto nested = [&open](size_t depth) {
            std::string pattern = "*";
            for (size_t level = 0; level < depth; ++level) {
                pattern += open;
            }
            return pattern + "x" + std::string(depth, ')');
        };
        const double ratio =
            test_support::paired_growth(nested(2), nested(6), [&](std::string_view pattern) {
                (void)matcher.matches_pattern(repeated_a, std::string(pattern));
            });
        if (!counts.check(ratio < 16)) {
            (void)std::fprintf(stderr, "6 levels of %s take %.1f times as long as 2 (limit 16)\n",
                               open.c_str(), ratio);
            return 1;
        }
    }
    // A match that stops at the start of a long text must not prepare storage for all of it.
    const std::string million_a(1000000, 'a');
    const double storage = test_support::paired_growth(
        "+(|b|c|d)", "+(|@(b)|@(c)|@(d))", [&](std::string_view pattern) {
            (void)matcher.matches_pattern(million_a, std::string(pattern));
        });
    if (!counts.check(storage < 16)) {
        (void)std::fprintf(stderr, "inner groups take %.1f times as long on long text (limit 16)\n",
                           storage);
        return 1;
    }
    for (const auto& pattern : {"+(a|b)", "*(a)", "!(a)", "@(a|+(b))", "?(!(a))"}) {
        for (bool longest : {false, true}) {
            if (!counts.check(!matcher.match_end_positions("aab", pattern, longest))) {
                (void)std::fprintf(stderr, "unsupported group did not fall back: %s\n", pattern);
                return 1;
            }
        }
    }
    // Toggling the parser option must invalidate the compiled pattern cache.
    config::extglob_enabled = false;
    const auto literal = matcher.match_end_positions("@(a|b)", "@(a|b)", true);
    if (!counts.check(literal && (*literal)[0] == 6)) {
        return 1;
    }
    if (!check_multibyte_endpoints(matcher, counts)) {
        return 1;
    }
    return check_capture_growth(counts) ? 0 : 1;
}

int main() {
    test_support::Counts counts;
    const int status = run_test(counts);
    counts.report();
    return status;
}
