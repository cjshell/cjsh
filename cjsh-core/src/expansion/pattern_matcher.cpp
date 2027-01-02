/*
  pattern_matcher.cpp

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

#include "pattern_matcher.h"
#include "dialect_syntax.h"

#include <fnmatch.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cwchar>
#include <cwctype>
#include <functional>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"
#include "string_utils.h"

namespace {

bool zsh_groups_enabled() {
    return config::dialect_policy().expansion.extended_patterns &&
           (!shell || !shell->get_shell_option(ShellOption::ShGlob));
}

enum class PatternNodeKind : std::uint8_t {
    Literal,
    AnyCharacter,
    AnyString,
    CharacterClass,
    ExtendedGroup
};

// One item of a bracket expression.
struct ClassItem {
    wchar_t low = 0;  // the first and the last character of a range
    wchar_t high = 0;
    wctype_t type = 0;           // a character class such as [:alpha:]
    std::string system_pattern;  // an equivalence class, which the system matcher evaluates
};

struct PatternNode {
    PatternNodeKind kind = PatternNodeKind::Literal;
    char value = '\0';  // the literal byte, or the operator of a group
    char case_mode = 0;
    std::string character;  // a literal character of more than one byte
    std::string bracket;    // the source text of a bracket expression
    bool negated = false;   // a bracket expression that starts with ! or ^
    std::vector<ClassItem> items;
    std::array<std::uint64_t, 2> ascii_bitmap{};
    std::vector<std::vector<PatternNode>> alternatives;
    size_t capture = 0;
};

bool zsh_extended_glob() {
    return config::dialect_policy().expansion.extended_patterns && shell &&
           shell->get_shell_option(ShellOption::Extglob);
}

// The offset of the character after the one at POS.
size_t character_end(std::string_view text, size_t pos) {
    if (static_cast<unsigned char>(text[pos]) < 128 ||
        config::dialect_policy().expansion.byte_strings) {
        return pos + 1;
    }
    std::mbstate_t state{};
    return pos + string_utils::character_length(text.substr(pos), state);
}

wchar_t wide_character(std::string_view character) {
    if (static_cast<unsigned char>(character[0]) < 128) {
        return static_cast<wchar_t>(character[0]);
    }
    // Keep non-ASCII bytes distinct from decoded characters and locale classes.
    constexpr wchar_t kFirstInvalid = 0x110000;
    const auto byte =
        static_cast<wchar_t>(kFirstInvalid + static_cast<unsigned char>(character[0]));
    if (config::dialect_policy().expansion.byte_strings) {
        return byte;
    }
    std::mbstate_t state{};
    wchar_t wide = 0;
    const size_t length = std::mbrtowc(&wide, character.data(), character.size(), &state);
    if (length == static_cast<size_t>(-1) || length == static_cast<size_t>(-2)) {
        return byte;
    }
    return wide;
}

bool has_ascii_ranges() {
    return config::dialect_policy().expansion.byte_strings || shell == nullptr ||
           shell->get_shell_option(ShellOption::Globasciiranges);
}

bool in_range(wchar_t character, const ClassItem& item) {
    // Only [:ascii:] starts at 0. It has no collation order.
    if (item.low == 0 || item.low == item.high || has_ascii_ranges()) {
        return item.low <= character && character <= item.high;
    }
    const auto collate = [](wchar_t left, wchar_t right) {
        const wchar_t first[2] = {left, L'\0'};
        const wchar_t second[2] = {right, L'\0'};
        return std::wcscoll(first, second);
    };
    return collate(item.low, character) <= 0 && collate(character, item.high) <= 0;
}

bool class_items_match(std::string_view character, const PatternNode& node) {
    const wchar_t wide = wide_character(character);
    const bool found = std::any_of(node.items.begin(), node.items.end(), [&](const auto& item) {
        if (!item.system_pattern.empty()) {
            return fnmatch(item.system_pattern.c_str(), std::string(character).c_str(), 0) == 0;
        }
        return item.type != 0 ? std::iswctype(static_cast<wint_t>(wide), item.type) != 0
                              : in_range(wide, item);
    });
    return found != node.negated;
}

// The character that a POSIX collating symbol such as [.hyphen.] names, or 0.
char collating_symbol(std::string_view name) {
    static constexpr std::pair<std::string_view, char> kNames[] = {
        {"SOH", '\001'},
        {"STX", '\002'},
        {"ETX", '\003'},
        {"EOT", '\004'},
        {"ENQ", '\005'},
        {"ACK", '\006'},
        {"alert", '\007'},
        {"BS", '\010'},
        {"backspace", '\010'},
        {"HT", '\011'},
        {"tab", '\011'},
        {"LF", '\012'},
        {"newline", '\012'},
        {"VT", '\013'},
        {"vertical-tab", '\013'},
        {"FF", '\014'},
        {"form-feed", '\014'},
        {"CR", '\015'},
        {"carriage-return", '\015'},
        {"SO", '\016'},
        {"SI", '\017'},
        {"DLE", '\020'},
        {"DC1", '\021'},
        {"DC2", '\022'},
        {"DC3", '\023'},
        {"DC4", '\024'},
        {"NAK", '\025'},
        {"SYN", '\026'},
        {"ETB", '\027'},
        {"CAN", '\030'},
        {"EM", '\031'},
        {"SUB", '\032'},
        {"ESC", '\033'},
        {"IS4", '\034'},
        {"FS", '\034'},
        {"IS3", '\035'},
        {"GS", '\035'},
        {"IS2", '\036'},
        {"RS", '\036'},
        {"IS1", '\037'},
        {"US", '\037'},
        {"space", ' '},
        {"exclamation-mark", '!'},
        {"quotation-mark", '"'},
        {"number-sign", '#'},
        {"dollar-sign", '$'},
        {"percent-sign", '%'},
        {"ampersand", '&'},
        {"apostrophe", '\''},
        {"left-parenthesis", '('},
        {"right-parenthesis", ')'},
        {"asterisk", '*'},
        {"plus-sign", '+'},
        {"comma", ','},
        {"hyphen", '-'},
        {"hyphen-minus", '-'},
        {"minus", '-'},
        {"dash", '-'},
        {"period", '.'},
        {"full-stop", '.'},
        {"slash", '/'},
        {"solidus", '/'},
        {"zero", '0'},
        {"one", '1'},
        {"two", '2'},
        {"three", '3'},
        {"four", '4'},
        {"five", '5'},
        {"six", '6'},
        {"seven", '7'},
        {"eight", '8'},
        {"nine", '9'},
        {"colon", ':'},
        {"semicolon", ';'},
        {"less-than-sign", '<'},
        {"equals-sign", '='},
        {"greater-than-sign", '>'},
        {"question-mark", '?'},
        {"commercial-at", '@'},
        {"left-square-bracket", '['},
        {"backslash", '\\'},
        {"reverse-solidus", '\\'},
        {"right-square-bracket", ']'},
        {"circumflex", '^'},
        {"circumflex-accent", '^'},
        {"underscore", '_'},
        {"grave-accent", '`'},
        {"left-brace", '{'},
        {"left-curly-bracket", '{'},
        {"vertical-line", '|'},
        {"right-brace", '}'},
        {"right-curly-bracket", '}'},
        {"tilde", '~'},
        {"DEL", '\177'},
    };
    const auto* const found = std::find_if(std::begin(kNames), std::end(kNames),
                                           [&](const auto& entry) { return entry.first == name; });
    return found == std::end(kNames) ? '\0' : found->second;
}

void append_unique(std::vector<size_t>& values, size_t value) {
    if (std::find(values.begin(), values.end(), value) == values.end()) {
        values.push_back(value);
    }
}

class GlobPatternParser {
   public:
    explicit GlobPatternParser(const std::string& pattern, bool top_level_alternatives)
        : pattern_(pattern),
          top_level_alternatives_(top_level_alternatives),
          unclosed_groups_(pattern.size(), false) {
    }

    std::vector<std::vector<PatternNode>> parse() {
        return parse_alternatives(0, false);
    }

    size_t capture_count() const {
        return captures_;
    }

    bool capture_whole() const {
        return whole_;
    }

    bool has_unclosed_group_or_bracket() const {
        return unclosed_;
    }

   private:
    const std::string& pattern_;
    bool top_level_alternatives_ = false;
    size_t position_ = 0;
    bool capturing_ = false;
    char case_mode_ = 0;
    bool whole_ = false;
    bool unclosed_ = false;
    size_t captures_ = 0;
    const bool extended_ = zsh_extended_glob();
    const bool groups_ = zsh_groups_enabled();
    // A group that has no closing ')' stays unclosed, so the parser does not parse it again.
    std::vector<bool> unclosed_groups_;

    static bool is_extglob_operator(char ch) {
        return ch == '?' || ch == '*' || ch == '+' || ch == '@' || ch == '!';
    }

    bool starts_exclusion() const {
        return extended_ && position_ + 1 < pattern_.size() && pattern_[position_] == '~' &&
               pattern_[position_ + 1] != '~' && pattern_[position_ + 1] != ')' &&
               pattern_[position_ + 1] != '|';
    }

    std::vector<std::vector<PatternNode>> parse_alternatives(unsigned depth, bool stop_at_close,
                                                             bool subpattern = false) {
        if (depth > 64) {
            return {};
        }
        const auto initial_case = case_mode_;
        const auto initial_capture = capturing_;
        std::vector<std::vector<PatternNode>> alternatives;
        alternatives.emplace_back();

        while (position_ < pattern_.size()) {
            char ch = pattern_[position_];
            if ((ch == '|' && (stop_at_close || top_level_alternatives_)) ||
                (stop_at_close && ch == ')')) {
                if (ch == '|' && !subpattern) {
                    case_mode_ = initial_case;
                    capturing_ = initial_capture;
                    ++position_;
                    alternatives.emplace_back();
                    continue;
                }
                break;
            }

            PatternNode node;
            if (extended_ && ch == '(' && groups_ && position_ + 3 < pattern_.size() &&
                pattern_[position_ + 1] == '#') {
                const auto end = pattern_.find_first_not_of("bBmMiIl", position_ + 2);
                if (end != std::string::npos && end > position_ + 2 && pattern_[end] == ')') {
                    for (size_t i = position_ + 2; i < end; ++i) {
                        const char flag = pattern_[i];
                        if (flag == 'b' || flag == 'B') {
                            capturing_ = flag == 'b';
                        } else if (flag == 'm' || flag == 'M') {
                            whole_ = flag == 'm';
                        } else {
                            case_mode_ = flag == 'I' ? 0 : flag;
                        }
                    }
                    position_ = end + 1;
                    continue;
                }
                const auto anchor = pattern_[position_ + 2];
                if ((anchor == 's' || anchor == 'e') && pattern_[position_ + 3] == ')') {
                    node.kind = PatternNodeKind::ExtendedGroup;
                    node.value = anchor;
                    position_ += 4;
                    alternatives.back().push_back(std::move(node));
                    continue;
                }
            }
            if (starts_exclusion()) {
                if (subpattern) {
                    break;
                }
                if (!alternatives.back().empty()) {
                    node.kind = PatternNodeKind::ExtendedGroup;
                    node.value = '~';
                    node.alternatives.push_back(std::move(alternatives.back()));
                    alternatives.back().clear();
                    do {
                        ++position_;
                        auto excluded = parse_alternatives(depth, stop_at_close, true);
                        if (excluded.empty()) {
                            return {};
                        }
                        node.alternatives.push_back(std::move(excluded.front()));
                    } while (starts_exclusion());
                    alternatives.back().push_back(std::move(node));
                    continue;
                }
            }
            if (extended_ && ch == '^') {
                const auto start = position_;
                while (position_ < pattern_.size() && pattern_[position_] == '^') {
                    ++position_;
                }
                node.kind = PatternNodeKind::ExtendedGroup;
                node.value = (position_ - start) % 2 != 0 ? '!' : '@';
                node.alternatives = parse_alternatives(depth + 1, stop_at_close, true);
                if (node.alternatives.empty()) {
                    return {};
                }
                alternatives.back().push_back(std::move(node));
                continue;
            }
            const auto range =
                ch == '<' && groups_
                    ? syntax::number_pattern_size(std::string_view(pattern_).substr(position_))
                    : 0;
            if (range) {
                node.kind = PatternNodeKind::ExtendedGroup;
                node.value = '<';
                node.bracket = pattern_.substr(position_ + 1, range - 2);
                position_ += range;
            } else if (ch == '\\' && position_ + 1 < pattern_.size()) {
                ++position_;
                read_literal(node);
            } else if ((config::extglob_enabled && is_extglob_operator(ch) &&
                        position_ + 1 < pattern_.size() && pattern_[position_ + 1] == '(' &&
                        !unclosed_groups_[position_]) ||
                       (ch == '(' && groups_ && !unclosed_groups_[position_])) {
                const size_t group_start = position_;
                node.kind = PatternNodeKind::ExtendedGroup;
                const bool bare_zsh_group = ch == '(';
                node.value = bare_zsh_group ? '@' : ch;
                if (bare_zsh_group && capturing_) {
                    node.capture = ++captures_;
                }
                position_ += bare_zsh_group ? 1 : 2;
                node.alternatives = parse_alternatives(depth + 1, true);
                if (node.alternatives.empty()) {
                    return {};
                }
                if (position_ < pattern_.size() && pattern_[position_] == ')') {
                    ++position_;
                } else {
                    unclosed_groups_[group_start] = true;
                    unclosed_ = unclosed_ || groups_;
                    node.kind = PatternNodeKind::Literal;
                    node.value = ch;
                    node.alternatives.clear();
                    position_ = group_start + 1;
                }
            } else if (ch == '*') {
                node.kind = PatternNodeKind::AnyString;
                ++position_;
            } else if (ch == '?') {
                node.kind = PatternNodeKind::AnyCharacter;
                ++position_;
            } else if (ch == '[') {
                const size_t bracket_start = position_;
                if (!read_bracket(node)) {
                    position_ = bracket_start;
                    node = {};
                    if (!read_empty_bracket(node)) {
                        unclosed_ = true;
                        read_literal(node);
                    }
                }
            } else {
                read_literal(node);
            }
            if (extended_ && position_ < pattern_.size() && pattern_[position_] == '#') {
                ++position_;
                const bool positive = position_ < pattern_.size() && pattern_[position_] == '#';
                position_ += positive ? 1 : 0;
                PatternNode repeat;
                repeat.kind = PatternNodeKind::ExtendedGroup;
                repeat.value = positive ? '+' : '*';
                repeat.alternatives.emplace_back().push_back(std::move(node));
                node = std::move(repeat);
            }
            alternatives.back().push_back(std::move(node));
        }

        case_mode_ = initial_case;
        capturing_ = initial_capture;
        return alternatives;
    }

    void read_literal(PatternNode& node) {
        const size_t end = character_end(pattern_, position_);
        node.kind = PatternNodeKind::Literal;
        node.value = pattern_[position_];
        node.case_mode = case_mode_;
        if (end > position_ + 1) {
            node.character = pattern_.substr(position_, end - position_);
        }
        position_ = end;
    }

    // Read [.name.], [:name:], or [=name=] at the position. Return the name, or nothing.
    std::optional<std::string> read_bracket_name(char marker) {
        if (pattern_.compare(position_, 2, {'[', marker}) != 0) {
            return std::nullopt;
        }
        const size_t close = pattern_.find({marker, ']'}, position_ + 2);
        if (close == std::string::npos) {
            return std::nullopt;
        }
        std::string name = pattern_.substr(position_ + 2, close - position_ - 2);
        if (config::dialect_policy().expansion.portable_bracket_classes) {
            static constexpr std::string_view classes[] = {"alnum", "alpha", "blank", "cntrl",
                                                           "digit", "graph", "lower", "print",
                                                           "punct", "space", "upper", "xdigit"};
            if (marker != ':' ||
                std::find(std::begin(classes), std::end(classes), name) == std::end(classes)) {
                // The parser reads the opening bracket as a literal.
                return std::nullopt;
            }
        }
        position_ = close + 2;
        return name;
    }

    // Read one end of a range. Return nothing for a collating symbol that names no character.
    std::optional<wchar_t> read_bracket_character() {
        if (const auto name = read_bracket_name('.')) {
            if (!name->empty() && character_end(*name, 0) == name->size()) {
                return wide_character(*name);
            }
            const char symbol = collating_symbol(*name);
            return symbol == '\0' ? std::nullopt : std::optional<wchar_t>(symbol);
        }
        if (pattern_[position_] == '\\' && position_ + 1 < pattern_.size()) {
            ++position_;
        }
        const size_t begin = position_;
        position_ = character_end(pattern_, begin);
        return wide_character(std::string_view(pattern_).substr(begin, position_ - begin));
    }

    // Read the bracket expression at the position. Return false if it has no end.
    bool read_bracket(PatternNode& node) {
        const size_t begin = position_++;
        node.kind = PatternNodeKind::CharacterClass;
        node.negated =
            position_ < pattern_.size() && PatternMatcher::negates_bracket(pattern_[position_]);
        position_ += node.negated ? 1 : 0;
        for (const size_t first = position_;;) {
            if (position_ >= pattern_.size()) {
                return false;
            }
            if (pattern_[position_] == ']' && position_ != first) {
                break;
            }
            ClassItem item;
            if (const auto name = read_bracket_name(':')) {
                if (*name == "ascii") {
                    item.high = 127;
                } else {
                    item.type = std::wctype(*name == "word" ? "alnum" : name->c_str());
                    if (item.type == 0) {
                        continue;
                    }
                }
                node.items.push_back(item);
                if (*name == "word") {
                    node.items.push_back({L'_', L'_', 0, {}});
                }
                continue;
            }
            if (const auto name = read_bracket_name('=')) {
                item.system_pattern = "[[=" + *name + "=]]";
                node.items.push_back(std::move(item));
                continue;
            }
            const auto low = read_bracket_character();
            auto high = low;
            if (position_ + 1 < pattern_.size() && pattern_[position_] == '-' &&
                pattern_[position_ + 1] != ']') {
                ++position_;
                high = read_bracket_character();
            }
            if (low && high) {
                item.low = *low;
                item.high = *high;
                node.items.push_back(std::move(item));
            }
        }
        ++position_;
        node.bracket = pattern_.substr(begin, position_ - begin);
        for (char ch = 1; ch < 127; ++ch) {
            set_ascii_match(node, ch);
        }
        set_ascii_match(node, 127);
        return true;
    }

    // In Zsh, [] matches nothing and [^] matches each character when no later ] can end them.
    bool read_empty_bracket(PatternNode& node) {
        size_t close = position_ + 1;
        const bool negated =
            close < pattern_.size() && PatternMatcher::negates_bracket(pattern_[close]);
        close += negated ? 1 : 0;
        if (!config::active_profile().expansion || close >= pattern_.size() ||
            pattern_[close] != ']') {
            return false;
        }
        for (size_t i = close + 1; i < pattern_.size(); ++i) {
            if (pattern_[i] == ']') {
                return false;
            }
            i += pattern_[i] == '\\' ? 1 : 0;
        }
        node.kind = negated ? PatternNodeKind::AnyCharacter : PatternNodeKind::CharacterClass;
        node.bracket = pattern_.substr(position_, close + 1 - position_);
        position_ = close + 1;
        return true;
    }

    static void set_ascii_match(PatternNode& node, char ch) {
        if (class_items_match({&ch, 1}, node)) {
            const auto bit = static_cast<unsigned char>(ch);
            node.ascii_bitmap[bit >> 6U] |= std::uint64_t{1} << (bit & 63U);
        }
    }
};

// Match one character. Return the offset after it, or npos.
size_t match_character(const PatternNode& node, const std::string& text, size_t pos) {
    if (pos >= text.size()) {
        return std::string::npos;
    }
    const auto byte = static_cast<unsigned char>(text[pos]);
    switch (node.kind) {
        case PatternNodeKind::Literal:
            if (node.case_mode) {
                const auto end = character_end(text, pos);
                const auto actual = wide_character(std::string_view(text).substr(pos, end - pos));
                const auto expected =
                    node.character.empty()
                        ? static_cast<wchar_t>(static_cast<unsigned char>(node.value))
                        : wide_character(node.character);
                const bool fold = node.case_mode == 'i' || std::iswlower(expected);
                return (actual == expected ||
                        (fold && std::towlower(actual) == std::towlower(expected)))
                           ? end
                           : std::string::npos;
            }
            if (!node.character.empty()) {
                return text.compare(pos, node.character.size(), node.character) == 0
                           ? pos + node.character.size()
                           : std::string::npos;
            }
            return text[pos] == node.value ? pos + 1 : std::string::npos;
        case PatternNodeKind::AnyCharacter:
            return character_end(text, pos);
        case PatternNodeKind::CharacterClass: {
            if (byte < 128) {
                const auto bits = node.ascii_bitmap[byte >> 6U];
                return (bits & (std::uint64_t{1} << (byte & 63U))) != 0 ? pos + 1
                                                                        : std::string::npos;
            }
            const size_t end = character_end(text, pos);
            return class_items_match(std::string_view(text).substr(pos, end - pos), node)
                       ? end
                       : std::string::npos;
        }
        default:
            return std::string::npos;
    }
}

bool matches_simple_sequence(const std::vector<PatternNode>& sequence, const std::string& text) {
    size_t node_index = 0;
    size_t text_index = 0;
    size_t star_index = sequence.size();
    size_t star_text_index = 0;

    // Ordinary globs need only a full match, not every possible endpoint. On a
    // mismatch, extend the most recent star by one character and retry its suffix.
    while (text_index < text.size()) {
        if (node_index < sequence.size()) {
            const auto& node = sequence[node_index];
            if (node.kind == PatternNodeKind::AnyString) {
                star_index = node_index++;
                star_text_index = text_index;
                continue;
            }
            const size_t end = match_character(node, text, text_index);
            if (end != std::string::npos) {
                ++node_index;
                text_index = end;
                continue;
            }
        }
        if (star_index == sequence.size()) {
            return false;
        }
        node_index = star_index + 1;
        star_text_index = character_end(text, star_text_index);
        text_index = star_text_index;
    }
    while (node_index < sequence.size() &&
           sequence[node_index].kind == PatternNodeKind::AnyString) {
        ++node_index;
    }
    return node_index == sequence.size();
}

// The endpoints of the groups that one match already evaluated. Without them, each level of
// nested groups multiplies the work, because many paths reach the same group at the same offset.
class EndpointMemo {
   public:
    explicit EndpointMemo(size_t text_size) : text_size_(text_size) {
    }

    // KEY is the address of a group or of its alternatives in the compiled pattern.
    // Store a result only when a second path needs it. Thus a match computes each result at
    // most twice, and a group that one path reaches uses one bit for each offset.
    template <typename Compute>
    std::vector<size_t> get(const void* key, size_t begin, const Compute& compute) {
        const PageKey page_key{key, begin / kWordBits};
        const size_t slot = begin % kWordBits;
        {
            auto& page = pages_[page_key];
            if (page.records != 0 && words_[page.records + slot] != 0) {
                return load(words_[page.records + slot], begin);
            }
            const auto bit = std::uint64_t{1} << slot;
            if ((page.visited & bit) == 0) {
                page.visited |= bit;
                return compute();
            }
        }
        auto result = compute();
        const size_t record = store(result, begin);
        auto& records = pages_[page_key].records;
        if (records == 0) {
            records = words_.size();
            words_.resize(records + kWordBits, 0);
        }
        words_[records + slot] = record;
        return result;
    }

   private:
    // The state of one group for 64 offsets. Only the pages that a match reaches exist, so a
    // match never does work for the rest of a long text.
    struct Page {
        std::uint64_t visited = 0;
        size_t records = 0;  // the position in words_ of one record position for each offset, or 0
    };
    using PageKey = std::pair<const void*, size_t>;
    struct PageHash {
        size_t operator()(const PageKey& key) const {
            return std::hash<const void*>{}(key.first) * 31U + key.second;
        }
    };
    static constexpr size_t kWordBits = 64;

    size_t bit_words(size_t begin) const {
        return (text_size_ - begin) / kWordBits + 1;
    }

    // A record has the number of endpoints, and then the endpoints. If one bit for each
    // offset from BEGIN needs fewer words, the record has these bits instead.
    size_t store(const std::vector<size_t>& endpoints, size_t begin) {
        // No record starts at 0. Allocate here, so a match without groups allocates nothing.
        if (words_.empty()) {
            words_.push_back(0);
        }
        const size_t record = words_.size();
        words_.push_back(endpoints.size());
        if (endpoints.size() <= bit_words(begin)) {
            words_.insert(words_.end(), endpoints.begin(), endpoints.end());
            return record;
        }
        words_.resize(record + 1 + bit_words(begin), 0);
        for (const size_t endpoint : endpoints) {
            const size_t bit = endpoint - begin;
            words_[record + 1 + bit / kWordBits] |= std::uint64_t{1} << (bit % kWordBits);
        }
        return record;
    }

    std::vector<size_t> load(size_t record, size_t begin) const {
        std::vector<size_t> endpoints(words_[record]);
        const std::uint64_t* words = &words_[record] + 1;
        if (endpoints.size() <= bit_words(begin)) {
            std::copy_n(words, endpoints.size(), endpoints.begin());
            return endpoints;
        }
        size_t* next = endpoints.data();
        for (size_t index = 0; index < bit_words(begin); ++index) {
            const size_t base = begin + index * kWordBits;
            std::uint64_t word = words[index];
            if (word == ~std::uint64_t{0}) {
                // A star gives long runs of endpoints, so copy a full word quickly.
                for (size_t bit = 0; bit < kWordBits; ++bit) {
                    next[bit] = base + bit;
                }
                next += kWordBits;
                continue;
            }
            for (size_t offset = base; word != 0; word >>= 1U, ++offset) {
                if ((word & 1U) != 0) {
                    *next++ = offset;
                }
            }
        }
        // Invalid characters can give the same endpoint more than once. The bits keep one.
        endpoints.resize(static_cast<size_t>(next - endpoints.data()));
        return endpoints;
    }

    size_t text_size_;
    std::unordered_map<PageKey, Page, PageHash> pages_;
    std::vector<std::uint64_t> words_;
};

std::vector<size_t> match_sequence(const std::vector<PatternNode>& sequence, size_t node_index,
                                   const std::string& text, size_t text_index, EndpointMemo& memo);

std::vector<size_t> match_alternatives(const std::vector<std::vector<PatternNode>>& alternatives,
                                       const std::string& text, size_t text_index,
                                       EndpointMemo& memo) {
    if (alternatives.size() == 1) {
        return match_sequence(alternatives.front(), 0, text, text_index, memo);
    }
    std::vector<size_t> endpoints;
    std::vector<bool> seen(text.size() + 1, false);
    for (const auto& alternative : alternatives) {
        for (size_t endpoint : match_sequence(alternative, 0, text, text_index, memo)) {
            if (!seen[endpoint]) {
                seen[endpoint] = true;
                endpoints.push_back(endpoint);
            }
        }
    }
    return endpoints;
}

std::vector<size_t> repeat_group(const PatternNode& node, const std::string& text,
                                 const std::vector<size_t>& initial, EndpointMemo& memo) {
    std::vector<size_t> endpoints = initial;
    std::vector<bool> seen(text.size() + 1, false);
    for (size_t endpoint : endpoints) {
        seen[endpoint] = true;
    }
    // Visit each reachable offset once, including for overlapping or empty alternatives.
    // This worklist grows while matching, so iterators would be invalidated.
    // NOLINTNEXTLINE(modernize-loop-convert)
    for (size_t cursor = 0; cursor < endpoints.size(); ++cursor) {
        size_t begin = endpoints[cursor];
        const auto next = memo.get(&node.alternatives, begin, [&] {
            return match_alternatives(node.alternatives, text, begin, memo);
        });
        for (size_t endpoint : next) {
            if (!seen[endpoint]) {
                seen[endpoint] = true;
                endpoints.push_back(endpoint);
            }
        }
    }
    return endpoints;
}

// Compare normalized decimal strings so a range has no machine-integer limit.
std::vector<size_t> match_number(std::string_view bounds, std::string_view text, size_t start) {
    const auto normalize = [](std::string_view number) {
        while (number.size() > 1 && number.front() == '0') {
            number.remove_prefix(1);
        }
        return number;
    };
    const auto less = [](std::string_view left, std::string_view right) {
        return left.size() == right.size() ? left < right : left.size() < right.size();
    };
    const auto dash = bounds.find('-');
    const auto lower = normalize(bounds.substr(0, dash));
    const auto upper = normalize(bounds.substr(dash + 1));
    std::vector<size_t> result;
    size_t first = start;
    for (size_t i = start; i < text.size() && text[i] >= '0' && text[i] <= '9'; ++i) {
        if (first < i && text[first] == '0') {
            ++first;
        }
        const auto value = text.substr(first, i + 1 - first);
        if (!upper.empty() && less(upper, value)) {
            break;
        }
        if (!less(value, lower)) {
            result.push_back(i + 1);
        }
    }
    return result;
}

std::vector<size_t> match_group_once(const PatternNode& node, const std::string& text,
                                     size_t text_index, EndpointMemo& memo) {
    if (node.value == 's' || node.value == 'e') {
        return text_index == (node.value == 's' ? 0 : text.size()) ? std::vector<size_t>{text_index}
                                                                   : std::vector<size_t>{};
    }
    if (node.value == '~') {
        auto accepted = match_sequence(node.alternatives.front(), 0, text, text_index, memo);
        std::vector<bool> skip(text.size() + 1, false);
        for (size_t i = 1; i < node.alternatives.size(); ++i) {
            for (const auto offset :
                 match_sequence(node.alternatives[i], 0, text, text_index, memo)) {
                skip[offset] = true;
            }
        }
        accepted.erase(
            std::remove_if(accepted.begin(), accepted.end(), [&](size_t pos) { return skip[pos]; }),
            accepted.end());
        return accepted;
    }
    if (node.value == '<') {
        return match_number(node.bracket, text, text_index);
    }
    if (node.value == '*') {
        return repeat_group(node, text, {text_index}, memo);
    }
    std::vector<size_t> direct = match_alternatives(node.alternatives, text, text_index, memo);
    if (node.value == '@') {
        return direct;
    }
    if (node.value == '?') {
        append_unique(direct, text_index);
        return direct;
    }
    if (node.value == '+') {
        return repeat_group(node, text, direct, memo);
    }
    if (node.value == '!') {
        std::vector<bool> excluded(text.size() + 1, false);
        for (size_t endpoint : direct) {
            excluded[endpoint] = true;
        }
        std::vector<size_t> endpoints;
        for (size_t endpoint = text_index;; endpoint = character_end(text, endpoint)) {
            if (!excluded[endpoint]) {
                endpoints.push_back(endpoint);
            }
            if (endpoint == text.size()) {
                break;
            }
        }
        return endpoints;
    }
    return {};
}

std::vector<size_t> match_group(const PatternNode& node, const std::string& text, size_t text_index,
                                EndpointMemo& memo) {
    return memo.get(&node, text_index,
                    [&] { return match_group_once(node, text, text_index, memo); });
}

std::vector<size_t> match_sequence(const std::vector<PatternNode>& sequence, size_t node_index,
                                   const std::string& text, size_t text_index, EndpointMemo& memo) {
    // All paths reaching the same offset at a node have the same remaining work.
    // Advance a unique frontier instead of recursively exploring every star split.
    // Memory is bounded by input length; recursion is only needed for nested groups.
    std::vector<size_t> positions{text_index};
    std::vector<size_t> next;
    std::vector<bool> seen;
    for (; node_index < sequence.size() && !positions.empty(); ++node_index) {
        const auto& node = sequence[node_index];
        if (node.kind == PatternNodeKind::AnyString) {
            const size_t begin = *std::min_element(positions.begin(), positions.end());
            positions.clear();
            for (size_t pos = begin; pos < text.size(); pos = character_end(text, pos)) {
                positions.push_back(pos);
            }
            positions.push_back(text.size());
            continue;
        }
        if (node.kind == PatternNodeKind::ExtendedGroup && positions.size() == 1) {
            positions = match_group(node, text, positions.front(), memo);
            continue;
        }
        next.clear();
        if (node.kind == PatternNodeKind::ExtendedGroup) {
            seen.assign(text.size() + 1, false);
            for (size_t pos : positions) {
                for (size_t endpoint : match_group(node, text, pos, memo)) {
                    if (!seen[endpoint]) {
                        seen[endpoint] = true;
                        next.push_back(endpoint);
                    }
                }
            }
        } else {
            // Literal, '?' and character-class transitions are one-to-one, so
            // unique input offsets remain unique without a membership table.
            for (size_t pos : positions) {
                const size_t end = match_character(node, text, pos);
                if (end != std::string::npos) {
                    next.push_back(end);
                }
            }
        }
        positions.swap(next);
    }
    return positions;
}

bool reaches(const std::vector<PatternNode>& nodes, size_t first, const std::string& text,
             size_t begin, size_t end, EndpointMemo& memo) {
    if (first == nodes.size()) {
        return begin == end;
    }
    const auto positions = match_sequence(nodes, first, text, begin, memo);
    return std::find(positions.begin(), positions.end(), end) != positions.end();
}

// Trace only successful patterns that request captures. Prefer the longest match for
// each node that still lets the rest of the sequence reach the required endpoint.
void capture_sequence(const std::vector<PatternNode>& nodes, const std::string& text, size_t pos,
                      size_t end, PatternMatcher::Captures& captures, EndpointMemo& memo) {
    for (size_t i = 0; i < nodes.size(); ++i) {
        const auto& node = nodes[i];
        if (node.kind == PatternNodeKind::AnyString) {
            size_t last = pos;
            for (size_t next = pos; next < end; next = character_end(text, next)) {
                if (reaches(nodes, i + 1, text, next, end, memo)) {
                    last = next;
                }
            }
            pos = reaches(nodes, i + 1, text, end, end, memo) ? end : last;
            continue;
        }
        if (node.kind != PatternNodeKind::ExtendedGroup) {
            pos = match_character(node, text, pos);
            continue;
        }
        auto positions = match_group(node, text, pos, memo);
        std::sort(positions.rbegin(), positions.rend());
        const auto last = std::find_if(positions.begin(), positions.end(), [&](size_t next) {
            return next <= end && reaches(nodes, i + 1, text, next, end, memo);
        });
        if (last == positions.end()) {
            return;
        }
        if (node.capture != 0) {
            captures.groups[node.capture - 1] = {pos, *last};
        }
        if (node.value == '*' || node.value == '+') {
            // Zsh keeps the captures from the last iteration of a repeated group.
            for (const auto begin : positions) {
                if (begin < *last) {
                    const auto ends = match_alternatives(node.alternatives, text, begin, memo);
                    if (std::find(ends.begin(), ends.end(), *last) != ends.end()) {
                        pos = begin;
                        break;
                    }
                }
            }
        }
        for (const auto& alternative : node.alternatives) {
            if (reaches(alternative, 0, text, pos, *last, memo)) {
                capture_sequence(alternative, text, pos, *last, captures, memo);
                break;
            }
        }
        pos = *last;
    }
}

enum class SimplePatternKind : std::uint8_t {
    General,
    MatchAny,
    ExactLiteral,
    SingleStar,
};

struct CompiledAlternative {
    std::vector<PatternNode> nodes;
    std::string simple_literal;
    size_t prefix_size = 0;
    SimplePatternKind simple_kind = SimplePatternKind::General;
    bool has_extended_group = false;
};

struct CompiledPattern {
    std::string pattern;
    bool extglob_enabled = false;
    bool zsh_groups = false;
    bool zsh_extended = false;
    size_t captures = 0;
    bool capture_whole = false;
    bool unclosed = false;
    bool top_level_alternatives = false;
    bool ascii_ranges = false;
    bool caret_negates = true;
    bool portable_bracket_classes = false;
    bool byte_strings = false;
    size_t character_limit = 0;
    bool has_endpoints = false;
    std::vector<CompiledAlternative> alternatives;
};

// Return true if the endpoint search accepts the groups of the sequence.
bool is_supported_endpoint_sequence(const std::vector<PatternNode>& sequence) {
    return std::all_of(sequence.begin(), sequence.end(), [](const PatternNode& node) {
        return node.kind != PatternNodeKind::ExtendedGroup || node.value == 's' ||
               node.value == 'e' ||
               ((node.value == '@' || node.value == '?') &&
                std::all_of(node.alternatives.begin(), node.alternatives.end(),
                            is_supported_endpoint_sequence));
    });
}

CompiledAlternative compile_alternative(std::vector<PatternNode> nodes) {
    CompiledAlternative alt;
    alt.nodes = std::move(nodes);
    const auto is_literal = [](const PatternNode& node) {
        return node.kind == PatternNodeKind::Literal && !node.case_mode;
    };
    const auto append_literal = [&](const PatternNode& node) {
        if (node.character.empty()) {
            alt.simple_literal.push_back(node.value);
        } else {
            alt.simple_literal += node.character;
        }
    };
    alt.has_extended_group = std::any_of(
        alt.nodes.begin(), alt.nodes.end(),
        [](const PatternNode& node) { return node.kind == PatternNodeKind::ExtendedGroup; });
    const auto first = alt.nodes.begin();
    const auto last = alt.nodes.end();
    const auto star = std::find_if_not(first, last, is_literal);
    if (star == last) {
        alt.simple_kind = SimplePatternKind::ExactLiteral;
        std::for_each(first, last, append_literal);
    } else if (star->kind == PatternNodeKind::AnyString &&
               std::all_of(star + 1, last, is_literal)) {
        std::for_each(first, star, append_literal);
        alt.prefix_size = alt.simple_literal.size();
        std::for_each(star + 1, last, append_literal);
        alt.simple_kind = alt.simple_literal.empty() ? SimplePatternKind::MatchAny
                                                     : SimplePatternKind::SingleStar;
    }
    return alt;
}

const CompiledPattern& compiled_pattern_for(const std::string& pattern,
                                            bool top_level_alternatives) {
    // Case arms and repeated expansions reuse a small working set of patterns.
    // Keep a 64-entry direct-mapped cache per thread with all parse options in the key.
    constexpr size_t kCacheSize = 64;
    thread_local std::array<std::optional<CompiledPattern>, kCacheSize> cache;
    const size_t len = pattern.size();
    const bool extglob_enabled = config::extglob_enabled;
    const bool zsh_groups = zsh_groups_enabled();
    size_t h = len * 131U + static_cast<size_t>(extglob_enabled) * 17U +
               static_cast<size_t>(zsh_groups) * 19U +
               static_cast<size_t>(top_level_alternatives) * 31U;
    if (len > 0) {
        const char* const d = pattern.data();
        h = h * 31U + static_cast<unsigned char>(d[0]);
        h = h * 31U + static_cast<unsigned char>(d[len - 1]);
        h = h * 31U + static_cast<unsigned char>(d[len >> 1U]);
        if (len > 3) {
            h = h * 31U + static_cast<unsigned char>(d[len >> 2U]);
            h = h * 31U + static_cast<unsigned char>(d[len - 2]);
        }
    }
    // The locale and the range option select what a bracket expression matches.
    const auto& expansion = config::dialect_policy().expansion;
    const size_t character_limit = expansion.byte_strings ? 1 : MB_CUR_MAX;
    const bool ascii_ranges = has_ascii_ranges();
    auto& slot = cache[h & (kCacheSize - 1)];
    if (!slot || slot->pattern != pattern || slot->extglob_enabled != extglob_enabled ||
        slot->zsh_groups != zsh_groups || slot->zsh_extended != zsh_extended_glob() ||
        slot->top_level_alternatives != top_level_alternatives ||
        slot->caret_negates != expansion.caret_negates ||
        slot->portable_bracket_classes != expansion.portable_bracket_classes ||
        slot->byte_strings != expansion.byte_strings || slot->character_limit != character_limit ||
        slot->ascii_ranges != ascii_ranges) {
        GlobPatternParser parser(pattern, top_level_alternatives);
        auto parsed = parser.parse();
        CompiledPattern compiled;
        compiled.pattern = pattern;
        compiled.extglob_enabled = extglob_enabled;
        compiled.zsh_groups = zsh_groups;
        compiled.zsh_extended = zsh_extended_glob();
        compiled.captures = parser.capture_count();
        compiled.capture_whole = parser.capture_whole();
        compiled.unclosed = parser.has_unclosed_group_or_bracket();
        compiled.top_level_alternatives = top_level_alternatives;
        compiled.ascii_ranges = ascii_ranges;
        compiled.caret_negates = expansion.caret_negates;
        compiled.portable_bracket_classes = expansion.portable_bracket_classes;
        compiled.byte_strings = expansion.byte_strings;
        compiled.character_limit = character_limit;
        compiled.has_endpoints =
            std::all_of(parsed.begin(), parsed.end(), is_supported_endpoint_sequence);
        compiled.alternatives.reserve(parsed.size());
        for (auto& sequence : parsed) {
            compiled.alternatives.push_back(compile_alternative(std::move(sequence)));
        }
        slot = std::move(compiled);
    }
    return *slot;
}

}  // namespace

bool PatternMatcher::negates_bracket(char first) {
    return first == '!' || (first == '^' && config::dialect_policy().expansion.caret_negates);
}

bool PatternMatcher::has_unclosed_group_or_bracket(const std::string& pattern) {
    return pattern.find_first_of("([") != std::string::npos &&
           compiled_pattern_for(pattern, false).unclosed;
}

bool PatternMatcher::supports_groups() {
    return zsh_groups_enabled();
}

bool PatternMatcher::records_match(const std::string& pattern) {
    if (!config::dialect_policy().expansion.extended_patterns ||
        pattern.find("(#") == std::string::npos) {
        return false;
    }
    const auto& compiled = compiled_pattern_for(pattern, false);
    return compiled.capture_whole || compiled.captures != 0;
}

PatternMatcher::Captures PatternMatcher::match_captures(const std::string& text, size_t begin,
                                                        size_t end, const std::string& pattern) {
    const auto& compiled = compiled_pattern_for(pattern, false);
    Captures captures;
    captures.whole = compiled.capture_whole;
    captures.groups.assign(compiled.captures, {std::string::npos, std::string::npos});
    EndpointMemo memo(text.size());
    for (const auto& alternative : compiled.alternatives) {
        const auto ends = match_sequence(alternative.nodes, 0, text, begin, memo);
        if (compiled.captures != 0 && std::find(ends.begin(), ends.end(), end) != ends.end()) {
            capture_sequence(alternative.nodes, text, begin, end, captures, memo);
            break;
        }
    }
    return captures;
}

bool PatternMatcher::can_match_substitution(const std::string& pattern) {
    if (config::active_profile().expansion ||
        (pattern.find("[!]") == std::string::npos && pattern.find("[^]") == std::string::npos)) {
        return true;
    }
    // Bash counts the first ] after negation as the class end when it computes a fixed width.
    // The matcher consumes the full class, so a fixed-width substitution cannot match it.
    const auto& compiled = compiled_pattern_for(pattern, false);
    for (const auto& alt : compiled.alternatives) {
        bool width_mismatch = false;
        for (const auto& node : alt.nodes) {
            if (node.kind == PatternNodeKind::AnyString ||
                node.kind == PatternNodeKind::ExtendedGroup) {
                return true;
            }
            if (node.kind == PatternNodeKind::CharacterClass && node.negated &&
                (node.bracket.compare(0, 3, "[!]") == 0 ||
                 node.bracket.compare(0, 3, "[^]") == 0)) {
                width_mismatch = true;
            }
        }
        if (!width_mismatch) {
            return true;
        }
    }
    return false;
}

bool PatternMatcher::matches_pattern(const std::string& text, const std::string& pattern,
                                     bool top_level_alternatives, Captures* captures) const {
    const auto& compiled = compiled_pattern_for(pattern, top_level_alternatives);
    EndpointMemo memo(text.size());
    for (const auto& alternative : compiled.alternatives) {
        if (!alternative.has_extended_group && !compiled.capture_whole) {
            switch (alternative.simple_kind) {
                case SimplePatternKind::MatchAny:
                    return true;
                case SimplePatternKind::ExactLiteral:
                    if (text == alternative.simple_literal) {
                        return true;
                    }
                    continue;
                case SimplePatternKind::SingleStar: {
                    const auto& literal = alternative.simple_literal;
                    const size_t prefix = alternative.prefix_size;
                    const size_t suffix = literal.size() - prefix;
                    if (text.size() < literal.size() ||
                        (prefix != 0 && text.compare(0, prefix, literal, 0, prefix) != 0) ||
                        (suffix != 0 && text.compare(text.size() - suffix, suffix, literal, prefix,
                                                     suffix) != 0)) {
                        continue;
                    }
                    if (prefix == 0 || suffix == 0 || compiled.character_limit == 1) {
                        return true;
                    }
                    // A star between literals must end at a character boundary.
                    const size_t end = text.size() - suffix;
                    size_t pos = prefix;
                    while (pos < end) {
                        pos = character_end(text, pos);
                    }
                    if (pos == end) {
                        return true;
                    }
                    continue;
                }
                case SimplePatternKind::General:
                    if (matches_simple_sequence(alternative.nodes, text)) {
                        return true;
                    }
                    continue;
            }
        }
        auto endpoints = match_sequence(alternative.nodes, 0, text, 0, memo);
        if (std::find(endpoints.begin(), endpoints.end(), text.size()) != endpoints.end()) {
            if (captures) {
                *captures = match_captures(text, 0, text.size(), pattern);
            }
            return true;
        }
    }
    return false;
}

std::optional<std::vector<size_t>> PatternMatcher::match_end_positions(const std::string& text,
                                                                       const std::string& pattern,
                                                                       bool longest) const {
    const auto& compiled = compiled_pattern_for(pattern, false);
    if (!compiled.has_endpoints) {
        if (!compiled.zsh_extended || (pattern.find("(#s)") == std::string::npos &&
                                       pattern.find("(#e)") == std::string::npos)) {
            return std::nullopt;
        }
        // Anchors refer to the original value, including inside repetitions and exclusions.
        std::vector<size_t> ends(text.size() + 1, std::string::npos);
        EndpointMemo memo(text.size());
        for (size_t start = 0;; start = character_end(text, start)) {
            for (const auto& alternative : compiled.alternatives) {
                for (size_t end : match_sequence(alternative.nodes, 0, text, start, memo)) {
                    if (ends[start] == std::string::npos ||
                        (longest ? end > ends[start] : end < ends[start])) {
                        ends[start] = end;
                    }
                }
            }
            if (start == text.size()) {
                return ends;
            }
        }
    }

    const size_t no_match = std::string::npos;
    // The offset after each character. It stays empty for text that has only ASCII bytes.
    std::vector<size_t> next_character;
    if (compiled.character_limit > 1 &&
        std::any_of(text.begin(), text.end(), [](unsigned char ch) { return ch >= 128; })) {
        next_character.assign(text.size() + 1, no_match);
        for (size_t pos = 0; pos < text.size(); pos = next_character[pos]) {
            next_character[pos] = character_end(text, pos);
        }
        next_character[text.size()] = text.size();
    }
    const auto choose = [longest](size_t left, size_t right) {
        if (left == no_match) {
            return right;
        }
        if (right == no_match) {
            return left;
        }
        return longest ? std::max(left, right) : std::min(left, right);
    };
    const auto sequence_endpoints = [&](const auto& self, const std::vector<PatternNode>& sequence,
                                        std::vector<size_t> next) -> std::vector<size_t> {
        std::vector<size_t> current(text.size() + 1);
        // Work backwards, sharing suffix results instead of matching every
        // substring. A group's branches inherit the continuation after the group,
        // so choose the best final endpoint, not the longest/shortest branch.
        for (auto node = sequence.rbegin(); node != sequence.rend(); ++node) {
            if (node->kind == PatternNodeKind::ExtendedGroup) {
                if (node->value == 's' || node->value == 'e') {
                    const size_t boundary = node->value == 's' ? 0 : text.size();
                    std::fill(current.begin(), current.end(), no_match);
                    current[boundary] = next[boundary];
                    next.swap(current);
                    continue;
                }
                if (node->value == '?') {
                    current = next;
                } else {
                    std::fill(current.begin(), current.end(), no_match);
                }
                for (const auto& alternative : node->alternatives) {
                    const auto branch = self(self, alternative, next);
                    for (size_t pos = 0; pos <= text.size(); ++pos) {
                        current[pos] = choose(current[pos], branch[pos]);
                    }
                }
                next.swap(current);
                continue;
            }
            current[text.size()] =
                node->kind == PatternNodeKind::AnyString ? next[text.size()] : no_match;
            const auto match_at = [&](size_t pos, size_t following) {
                if (node->kind == PatternNodeKind::AnyString) {
                    current[pos] = choose(next[pos], current[following]);
                } else {
                    const size_t end = match_character(*node, text, pos);
                    current[pos] = end == no_match ? no_match : next[end];
                }
            };
            if (next_character.empty()) {
                for (size_t pos = text.size(); pos > 0;) {
                    --pos;
                    match_at(pos, pos + 1);
                }
            } else {
                for (size_t pos = text.size(); pos > 0;) {
                    --pos;
                    const size_t following = next_character[pos];
                    if (following == no_match) {
                        current[pos] = no_match;
                    } else {
                        match_at(pos, following);
                    }
                }
            }
            next.swap(current);
        }
        return next;
    };

    if (compiled.alternatives.size() == 1) {
        std::vector<size_t> continuation(text.size() + 1);
        for (size_t pos = 0; pos <= text.size(); ++pos) {
            continuation[pos] = pos;
        }
        if (!next_character.empty()) {
            for (size_t pos = 0; pos <= text.size(); ++pos) {
                if (next_character[pos] == no_match) {
                    continuation[pos] = no_match;
                }
            }
        }
        return sequence_endpoints(sequence_endpoints, compiled.alternatives[0].nodes,
                                  std::move(continuation));
    }

    std::vector<size_t> endpoints(text.size() + 1, no_match);
    for (const auto& alternative : compiled.alternatives) {
        // An empty pattern ends at its starting byte.
        std::vector<size_t> continuation(text.size() + 1);
        for (size_t pos = 0; pos <= text.size(); ++pos) {
            continuation[pos] = pos;
        }
        if (!next_character.empty()) {
            for (size_t pos = 0; pos <= text.size(); ++pos) {
                if (next_character[pos] == no_match) {
                    continuation[pos] = no_match;
                }
            }
        }
        const auto next =
            sequence_endpoints(sequence_endpoints, alternative.nodes, std::move(continuation));
        for (size_t pos = 0; pos <= text.size(); ++pos) {
            endpoints[pos] = choose(endpoints[pos], next[pos]);
        }
    }
    return endpoints;
}
