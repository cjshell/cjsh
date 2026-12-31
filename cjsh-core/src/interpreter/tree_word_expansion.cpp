/*
  tree_word_expansion.cpp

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

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cwchar>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "builtin.h"
#include "declare_command.h"
#include "dialect_builtins.h"
#include "dialect_prefixes.h"
#include "dialect_syntax.h"
#include "error_out.h"
#include "expansion_engine.h"
#include "flags.h"
#include "grammar_rules.h"
#include "interpreter.h"
#include "interpreter_error.h"
#include "parameter_utils.h"
#include "parser.h"
#include "parser_utils.h"
#include "prompt.h"
#include "quote_info.h"
#include "readonly_command.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"
#include "string_utils.h"
#include "syntax_parser.h"
#include "syntax_tree.h"
#include "tree_executor_internal.h"
#include "variable_manager.h"

using namespace cjsh::tree_detail;

namespace {

constexpr char kQuoteMarker = '\x1F';  // the pattern quotes the next character

// Builds the fields of one word. pattern holds the text with the quote marker
// before each quoted character, for pathname expansion.
class FieldBuilder {
   public:
    enum class Braces : std::uint8_t {
        None,
        Expand,
        Escaped
    };
    struct Field {
        std::string text;
        std::string pattern;
        std::vector<ProcessSubstitution> substitutions;
        bool glob = false;  // an unquoted character can match file names
        Braces braces = Braces::None;
    };

    explicit FieldBuilder(std::string_view ifs) {
        if (std::any_of(ifs.begin(), ifs.end(), [](unsigned char ch) { return ch >= 0x80; }) &&
            MB_CUR_MAX > 1) {
            std::mbstate_t state{};
            while (!ifs.empty()) {
                const size_t length = string_utils::character_length(ifs, state);
                ifs_characters_.push_back(ifs.substr(0, length));
                ifs.remove_prefix(length);
            }
        } else {
            for (const unsigned char ch : ifs) {
                ifs_bytes_[ch] = true;
            }
        }
    }

    // Append a literal to a pattern without enabling any of its metacharacters.
    static void quote(std::string& pattern, std::string_view text) {
        for (const char ch : text) {
            pattern += kQuoteMarker;
            pattern += ch;
        }
    }

    void quoted(std::string_view text, bool escaped_open = false) {
        if (escaped_open && field_.braces == Braces::None) {
            field_.braces = Braces::Escaped;
        }
        started_ = true;
        pending_ = false;
        field_.text.append(text);
        quote(field_.pattern, text);
    }

    // Append unquoted text that belongs to one field.
    void literal(std::string_view text) {
        if (text.empty()) {
            return;
        }
        started_ = true;
        pending_ = false;
        field_.text.append(text);
        if (field_.braces == Braces::None && text.find('{') != std::string_view::npos) {
            field_.braces = Braces::Expand;
        }
        field_.glob = field_.glob || syntax::may_have_extended_pattern(text) ||
                      std::any_of(text.begin(), text.end(),
                                  [](char ch) { return ch == '*' || ch == '?' || ch == '['; });
        if (text.find(kQuoteMarker) == std::string_view::npos) {
            field_.pattern.append(text);
            return;
        }
        for (const char ch : text) {
            if (ch == kQuoteMarker) {
                // A literal marker must not quote the next character.
                field_.pattern += kQuoteMarker;
            }
            field_.pattern += ch;
        }
    }

    // The result of an unquoted expansion. IFS splits it into fields. Each
    // non-whitespace IFS character and the IFS whitespace next to it end one field.
    void expansion(std::string_view text, bool split_fields = true,
                   std::optional<bool> glob = std::nullopt) {
        const bool protect_globs = config::dialect_policy().expansion.qualified_globs &&
                                   !glob.value_or(shell->get_shell_option(ShellOption::GlobSubst));
        const auto append = [&](std::string_view value) {
            if (!value.empty()) {
                if (protect_globs) {
                    quoted(value);
                } else {
                    literal(value);
                }
            }
        };
        if (!split_fields) {
            append(text);
            return;
        }
        size_t begin = 0;
        const auto split = [&](size_t offset, size_t length) {
            append(text.substr(begin, offset - begin));
            delimiter(text.substr(offset, length));
            begin = offset + length;
        };
        if (ifs_characters_.empty()) {
            for (size_t i = 0; i < text.size(); ++i) {
                if (ifs_bytes_[static_cast<unsigned char>(text[i])]) {
                    split(i, 1);
                }
            }
        } else {
            std::mbstate_t state{};
            for (size_t i = 0; i < text.size();) {
                const size_t length = string_utils::character_length(text.substr(i), state);
                const auto ch = text.substr(i, length);
                if (std::find(ifs_characters_.begin(), ifs_characters_.end(), ch) !=
                    ifs_characters_.end()) {
                    split(i, length);
                }
                i += length;
            }
        }
        append(text.substr(begin));
    }

    void mark_started() {
        started_ = true;
    }

    void process_substitution(ProcessSubstitution substitution) {
        substitution.byte_offset = field_.text.size();
        quoted(substitution.spelling);
        field_.substitutions.push_back(std::move(substitution));
    }

    // The field has a pattern that the wildcard matcher reads, such as @(a|b).
    void mark_glob() {
        field_.glob = true;
    }

    void expand_split_alternatives(std::string_view text, std::string_view ifs, bool quoted_value,
                                   bool glob) {
        expand_alternatives(split_expansion(text, ifs), quoted_value, glob);
    }

    // Keep the unfinished alternatives together. The remaining parts of the word run once.
    void expand_alternatives(const std::vector<std::string>& values, bool quoted_value, bool glob) {
        auto previous = std::move(alternatives_);
        preserve_empty_ =
            preserve_empty_ || quoted_value || (!previous && started_ && field_.text.empty());
        if (!previous) {
            previous.emplace().emplace_back();
        }
        alternatives_.emplace();
        const Field suffix = std::move(field_);
        for (auto& prefix : *previous) {
            append_suffix(prefix, suffix);
            for (const auto& value : values) {
                field_ = prefix;
                if (quoted_value || !glob) {
                    quoted(value);
                } else {
                    literal(value);
                }
                alternatives_->push_back(std::move(field_));
            }
        }
        field_ = {};
        started_ = true;
        pending_ = false;
    }

    // End the field, as between the parameters of $@.
    void field_break() {
        if (started_) {
            finish();
        }
        pending_ = false;
    }

    std::vector<Field> done() {
        if (started_) {
            finish();
        }
        return std::move(fields_);
    }

   private:
    void delimiter(std::string_view ch) {
        if (ch == " " || ch == "\t" || ch == "\n") {
            if (started_) {
                finish();
                pending_ = true;
            }
        } else {
            if (started_ || !pending_) {
                finish();
            }
            // In Zsh a trailing non-whitespace IFS character starts an empty field.
            started_ = config::dialect_policy().expansion.retain_empty_fields;
            pending_ = false;
        }
    }

    static void append_suffix(Field& prefix, const Field& suffix) {
        for (auto substitution : suffix.substitutions) {
            substitution.byte_offset += prefix.text.size();
            prefix.substitutions.push_back(std::move(substitution));
        }
        prefix.text += suffix.text;
        prefix.pattern += suffix.pattern;
        prefix.glob = prefix.glob || suffix.glob;
        if (prefix.braces == Braces::None) {
            prefix.braces = suffix.braces;
        }
    }

    void finish() {
        if (alternatives_) {
            for (auto& prefix : *alternatives_) {
                append_suffix(prefix, field_);
                if (preserve_empty_ || !prefix.text.empty()) {
                    fields_.push_back(std::move(prefix));
                }
            }
            alternatives_.reset();
            preserve_empty_ = false;
        } else {
            fields_.push_back(std::move(field_));
        }
        field_ = {};
        started_ = false;
    }

    std::optional<std::vector<Field>> alternatives_;
    bool preserve_empty_ = false;
    std::array<bool, 256> ifs_bytes_{};
    std::vector<std::string_view> ifs_characters_;
    std::vector<Field> fields_;
    Field field_;
    bool started_ = false;  // the field exists, also when it is empty
    bool pending_ = false;  // IFS whitespace ended the last field
};

// The field pattern keeps the quote on each byte through splitting and brace expansion.
void expand_array_prefixes(std::string& pattern) {
    for (size_t pos = 0; pos < pattern.size();) {
        const bool command = pattern[pos] == '=';
        if (command || pattern[pos] == '~') {
            size_t end = pos + 1;
            while (end < pattern.size()) {
                const bool quoted = pattern[end] == kQuoteMarker && end + 1 < pattern.size();
                const auto ch = pattern[end + (quoted ? 1 : 0)];
                if (ch == ':' || (!command && ch == '/')) {
                    break;
                }
                end += quoted ? 2 : 1;
            }
            const auto prefix = remove_escape_markers(pattern.substr(pos, end - pos));
            const auto path = command
                                  ? zsh_equals_expansion(prefix, end != pattern.size())
                                  : tilde_home(prefix, end < pattern.size() && pattern[end] != ':');
            if (path) {
                std::string encoded;
                FieldBuilder::quote(encoded, *path);
                pattern.replace(pos, end - pos, encoded);
                pos += encoded.size();
            } else {
                pos = end;
            }
        }
        const auto colon = pattern.find(':', pos);
        if (colon == std::string::npos) {
            return;
        }
        pos = colon + 1;
    }
}

// True for a parameter that the field expansion reads by name.
bool is_field_parameter(std::string_view name) {
    return is_plain_parameter(name) || name == "@";
}

bool literal_brace_word(const syntax::Word& word, std::string_view source) {
    if (!config::dialect_policy().expansion.brace_expansion || word.parts.empty()) {
        return false;
    }
    const auto text = source.substr(word.span.begin, word.span.end - word.span.begin);
    if (text.empty() || text.find('~') != std::string_view::npos ||
        text.find(kQuoteMarker) != std::string_view::npos) {
        return false;
    }
    bool has_brace = false;
    for (const auto& part : word.parts) {
        if (!part.generated_text().empty()) {
            return false;
        }
        const auto part_text = source.substr(part.span.begin, part.span.end - part.span.begin);
        if (part.kind == syntax::WordPartKind::Literal) {
            has_brace = has_brace || part_text.find('{') != std::string_view::npos;
        } else if (part.kind == syntax::WordPartKind::Escape && part_text.size() == 2 &&
                   (part_text[1] == '{' || part_text[1] == '}')) {
            has_brace = true;
        } else {
            return false;
        }
    }
    return has_brace;
}

// Only unquoted literal parts supply brace delimiters. Each choice retains its parsed expansions.
struct BraceChoices {
    size_t open;
    size_t close;
    std::vector<size_t> commas;
};

struct BraceRange {
    size_t open;
    size_t close;
    std::vector<std::string> values;
};

std::optional<BraceChoices> mixed_brace_choices(const syntax::Word& word, std::string_view source) {
    if (!config::dialect_policy().expansion.brace_expansion || word.parts.empty() ||
        !shell->get_shell_option(ShellOption::BraceExpand) || literal_brace_word(word, source)) {
        return std::nullopt;
    }
    std::vector<BraceChoices> stack;
    std::optional<BraceChoices> selected;
    for (const auto& part : word.parts) {
        if (part.kind != syntax::WordPartKind::Literal || !part.generated_text().empty()) {
            continue;
        }
        for (size_t i = part.span.begin; i < part.span.end; ++i) {
            if (source[i] == '{') {
                stack.push_back(BraceChoices{i, 0, {}});
            } else if (!stack.empty()) {
                if (source[i] == ',') {
                    stack.back().commas.push_back(i);
                } else if (source[i] == '}') {
                    BraceChoices finished = std::move(stack.back());
                    stack.pop_back();
                    if (!finished.commas.empty() && (!selected || finished.open < selected->open)) {
                        finished.close = i;
                        selected = std::move(finished);
                    }
                    if (stack.empty() && selected) {
                        return selected;
                    }
                }
            }
        }
    }
    return selected;
}

// Return the ranges that open before limit, in order. Only the last one can have several values.
std::vector<BraceRange> mixed_brace_ranges(const syntax::Word& word, std::string_view source,
                                           size_t limit) {
    std::vector<BraceRange> ranges;
    if (!config::dialect_policy().expansion.brace_expansion || word.parts.empty() ||
        !shell->get_shell_option(ShellOption::BraceExpand) || literal_brace_word(word, source)) {
        return ranges;
    }
    ExpansionEngine engine(shell.get());
    std::vector<size_t> opens;
    for (const auto& part : word.parts) {
        if (part.kind != syntax::WordPartKind::Literal || !part.generated_text().empty()) {
            continue;
        }
        size_t literal_begin = part.span.begin;
        for (size_t i = part.span.begin; i < part.span.end; ++i) {
            if (source[i] == '{') {
                opens.push_back(i);
                continue;
            }
            if (source[i] != '}' || opens.empty()) {
                continue;
            }
            const size_t open = opens.back();
            opens.pop_back();
            const std::string_view text = source.substr(open, i - open + 1);
            if (open < literal_begin || text.find("..") == std::string_view::npos ||
                text.find(',') != std::string_view::npos) {
                continue;
            }
            auto values = engine.expand_braces(std::string(text));
            if (values.empty() || (values.size() == 1 && values.front() == text)) {
                continue;
            }
            if (open > limit) {
                return ranges;
            }
            ranges.push_back(BraceRange{open, i, std::move(values)});
            if (ranges.back().values.size() > 1) {
                return ranges;
            }
            // The value of this range cannot be part of another range.
            literal_begin = i + 1;
        }
    }
    return ranges;
}

// Replace each range with its only value. Each range is inside one literal part.
syntax::Word replace_single_ranges(const syntax::Word& word, std::vector<BraceRange> ranges) {
    syntax::Word result;
    result.span = word.span;
    result.parts.reserve(word.parts.size() + (2 * ranges.size()));
    auto range = ranges.begin();
    for (const auto& part : word.parts) {
        size_t begin = part.span.begin;
        for (; range != ranges.end() && range->open >= begin && range->close < part.span.end;
             ++range) {
            if (begin < range->open) {
                result.parts.push_back(part);
                result.parts.back().span = {begin, range->open};
            }
            syntax::WordPart generated;
            generated.kind = syntax::WordPartKind::Literal;
            generated.span = {range->open, range->close + 1};
            generated.payload = std::move(range->values.front());
            result.parts.push_back(std::move(generated));
            begin = range->close + 1;
        }
        if (begin == part.span.begin) {
            result.parts.push_back(part);
        } else if (begin < part.span.end) {
            result.parts.push_back(part);
            result.parts.back().span.begin = begin;
        }
    }
    return result;
}

bool mixed_brace_within_limits(const syntax::Word& word, std::string_view source) {
    struct ChildGroup {
        size_t count = 1;
        bool is_range = false;
    };
    struct Frame {
        size_t open = 0;
        size_t part_index = 0;
        size_t comma_count = 0;
        size_t max_child_depth = 0;
        size_t branch_sum = 0;
        size_t current_branch_prod = 1;
        std::vector<ChildGroup> branch_groups;
    };
    const auto check_branch_ranges = [](const std::vector<ChildGroup>& groups) {
        size_t suffix_count = 1;
        for (size_t idx = groups.size(); idx > 0; --idx) {
            const auto& group = groups[idx - 1];
            if (group.is_range &&
                group.count > ExpansionEngine::MAX_EXPANSION_SIZE / suffix_count) {
                return false;
            }
            suffix_count *= group.count;
        }
        return true;
    };

    std::vector<Frame> frames;
    frames.push_back({});

    for (size_t part_index = 0; part_index < word.parts.size(); ++part_index) {
        const auto& part = word.parts[part_index];
        if (part.kind != syntax::WordPartKind::Literal || !part.generated_text().empty()) {
            continue;
        }
        for (size_t i = part.span.begin; i < part.span.end; ++i) {
            const char ch = source[i];
            if (ch == '{') {
                frames.push_back({i, part_index, 0, 0, 0, 1, {}});
            } else if (ch == ',' && frames.size() > 1) {
                auto& top = frames.back();
                if (!check_branch_ranges(top.branch_groups)) {
                    return false;
                }
                ++top.comma_count;
                if (top.branch_sum >
                    ExpansionEngine::MAX_BRACE_PRODUCT_SIZE - top.current_branch_prod) {
                    return false;
                }
                top.branch_sum += top.current_branch_prod;
                top.current_branch_prod = 1;
                top.branch_groups.clear();
            } else if (ch == '}' && frames.size() > 1) {
                Frame finished = std::move(frames.back());
                frames.pop_back();
                Frame& parent = frames.back();

                if (finished.comma_count > 0) {
                    if (!check_branch_ranges(finished.branch_groups)) {
                        return false;
                    }
                    if (finished.branch_sum >
                        ExpansionEngine::MAX_BRACE_PRODUCT_SIZE - finished.current_branch_prod) {
                        return false;
                    }
                    const size_t group_count = finished.branch_sum + finished.current_branch_prod;
                    if (finished.comma_count + 1 > ExpansionEngine::MAX_EXPANSION_SIZE ||
                        group_count > ExpansionEngine::MAX_EXPANSION_SIZE) {
                        return false;
                    }
                    const size_t depth = finished.max_child_depth + 1;
                    if (depth > ExpansionEngine::MAX_BRACE_NESTING_DEPTH) {
                        return false;
                    }
                    parent.max_child_depth = std::max(parent.max_child_depth, depth);
                    if (group_count >
                        ExpansionEngine::MAX_BRACE_PRODUCT_SIZE / parent.current_branch_prod) {
                        return false;
                    }
                    parent.current_branch_prod *= group_count;
                    parent.branch_groups.push_back({group_count, false});
                    continue;
                }

                std::optional<size_t> range_count;
                if (finished.part_index == part_index && finished.open >= part.span.begin) {
                    const std::string_view inner =
                        source.substr(finished.open + 1, i - finished.open - 1);
                    if (inner.find("..") != std::string_view::npos &&
                        inner.find(',') == std::string_view::npos) {
                        range_count = ExpansionEngine(shell.get()).brace_range_size(inner);
                    }
                }
                if (range_count) {
                    if (*range_count > ExpansionEngine::MAX_EXPANSION_SIZE) {
                        return false;
                    }
                    const size_t depth = 1;
                    parent.max_child_depth = std::max(parent.max_child_depth, depth);
                    if (*range_count >
                        ExpansionEngine::MAX_BRACE_PRODUCT_SIZE / parent.current_branch_prod) {
                        return false;
                    }
                    parent.current_branch_prod *= *range_count;
                    parent.branch_groups.push_back({*range_count, true});
                } else {
                    parent.max_child_depth =
                        std::max(parent.max_child_depth, finished.max_child_depth);
                    if (finished.current_branch_prod >
                        ExpansionEngine::MAX_BRACE_PRODUCT_SIZE / parent.current_branch_prod) {
                        return false;
                    }
                    parent.current_branch_prod *= finished.current_branch_prod;
                    parent.branch_groups.insert(parent.branch_groups.end(),
                                                finished.branch_groups.begin(),
                                                finished.branch_groups.end());
                }
            }
        }
    }

    while (frames.size() > 1) {
        Frame unclosed = std::move(frames.back());
        frames.pop_back();
        Frame& parent = frames.back();
        if (!check_branch_ranges(unclosed.branch_groups)) {
            return false;
        }
        parent.max_child_depth = std::max(parent.max_child_depth, unclosed.max_child_depth);
        if (unclosed.current_branch_prod >
            ExpansionEngine::MAX_BRACE_PRODUCT_SIZE / parent.current_branch_prod) {
            return false;
        }
        parent.current_branch_prod *= unclosed.current_branch_prod;
        parent.branch_groups.insert(parent.branch_groups.end(), unclosed.branch_groups.begin(),
                                    unclosed.branch_groups.end());
    }

    return check_branch_ranges(frames.front().branch_groups);
}

bool command_wrapper(std::string_view name) {
    return builtin_has_flag(name, kFlagCommandPrefix | kFlagBuiltinPrefix | kFlagExec);
}

bool is_text_assignment_utility(std::string_view name) {
    return builtin_has_flag(name, kFlagTextAssignment);
}

// Return the length of an unquoted scalar assignment prefix.
size_t assignment_prefix(const syntax::Word& word, std::string_view source) {
    if (word.parts.empty() || word.parts.front().kind != syntax::WordPartKind::Literal) {
        return 0;
    }
    const auto first = word.parts.front().span;
    const auto literal = source.substr(first.begin, first.end - first.begin);
    const size_t equals = literal.find('=');
    if (equals == std::string_view::npos || !is_valid_identifier(literal.substr(0, equals))) {
        return 0;
    }
    return equals + 1;
}

// Return the length of the prefix of a native declaration operand: a name, an
// optional [subscript], an optional +, and =. bash assigns such an operand without
// field splitting. POSIX mode reads only name=.
size_t operand_prefix(const syntax::Word& word, std::string_view source) {
    if (!config::dialect_policy().variables.extended_assignments) {
        return assignment_prefix(word, source);
    }
    const auto text = source.substr(word.span.begin, word.span.end - word.span.begin);
    return declaration_operand_prefix(text);
}

// The ( words ) of a declaration operand such as name=(a b), or null.
const syntax::WordPart* array_operand(const syntax::Word& word, size_t prefix) {
    if (word.parts.size() != 2 || word.parts.front().kind != syntax::WordPartKind::Literal ||
        word.parts.front().span.end != word.span.begin + prefix ||
        word.parts.back().kind != syntax::WordPartKind::ArrayLiteral) {
        return nullptr;
    }
    return &word.parts.back();
}

// True for a declaration operand such as $0 or $1=value. The declaration gets the
// text, and reports that a special parameter is readonly.
bool special_parameter_operand(const syntax::Word& word, std::string_view source) {
    const auto& first = word.parts.front();
    if (first.kind != syntax::WordPartKind::Parameter || first.span.end - first.span.begin != 2 ||
        std::string_view("0123456789?$#*@!").find(source[first.span.begin + 1]) ==
            std::string_view::npos) {
        return false;
    }
    return word.parts.size() == 1 || (word.parts[1].kind == syntax::WordPartKind::Literal &&
                                      source[word.parts[1].span.begin] == '=');
}

// In Bash, a word such as PREFIX=~/x expands a tilde prefix after the = and after each colon.
// Return the word with each home directory as quoted text, or nothing without a prefix.
std::optional<syntax::Word> expand_assignment_word_tildes(const syntax::Word& word,
                                                          std::string_view source) {
    if (!config::dialect_policy().expansion.assignment_tilde || word.parts.empty() ||
        word.parts.front().kind != syntax::WordPartKind::Literal ||
        source.substr(word.span.begin, word.span.end - word.span.begin).find('~') ==
            std::string_view::npos) {
        return std::nullopt;
    }
    // Brace expansion comes first, and its results are not assignments.
    const size_t prefix = literal_brace_word(word, source) ? 0 : operand_prefix(word, source);
    if (prefix == 0) {
        return std::nullopt;
    }
    const size_t value_begin = word.span.begin + prefix;
    std::optional<syntax::Word> result;
    for (const auto& part : word.parts) {
        size_t begin = part.span.begin;
        if (part.kind == syntax::WordPartKind::Literal && part.generated_text().empty()) {
            for (size_t i = std::max(begin, value_begin); i < part.span.end; ++i) {
                if (source[i] != '~' || (i != value_begin && source[i - 1] != ':')) {
                    continue;
                }
                const size_t stop = std::min(source.find_first_of("/:", i), part.span.end);
                if (stop == part.span.end && stop != word.span.end) {
                    continue;
                }
                const auto home = tilde_home(source.substr(i, stop - i));
                if (!home) {
                    continue;
                }
                if (!result) {
                    result.emplace();
                    result->span = word.span;
                    append_word_range(*result, word, word.span.begin, part.span.begin);
                }
                if (begin < i) {
                    result->parts.push_back(part);
                    result->parts.back().span = {begin, i};
                }
                syntax::WordPart quoted_home;
                quoted_home.kind = syntax::WordPartKind::SingleQuoted;
                quoted_home.span = {i, stop};
                quoted_home.payload = '\'' + *home + '\'';
                result->parts.push_back(std::move(quoted_home));
                begin = stop;
                i = stop - 1;
            }
        }
        if (result && begin < part.span.end) {
            result->parts.push_back(part);
            result->parts.back().span.begin = begin;
        }
    }
    return result;
}

// Append the text of a word that is one plain literal. Return false for each other word.
// This word is the most frequent one, so it gets a function with a small stack frame.
bool append_plain_literal(const syntax::Word& word, std::string_view source,
                          std::vector<std::string>& out) {
    const auto& part = word.parts.front();
    const auto text = source.substr(part.span.begin, part.span.end - part.span.begin);
    if (part.kind != syntax::WordPartKind::Literal || !part.generated_text().empty() ||
        text.empty() || text.front() == '~' ||
        (text.front() == '=' && config::dialect_policy().expansion.equals_expansion) ||
        syntax::may_have_extended_pattern(text) ||
        (text != "[" && text.find_first_of("{*?[") != std::string_view::npos)) {
        return false;
    }
    out.emplace_back(text);
    return true;
}

}  // namespace

namespace cjsh::tree_detail {

std::vector<std::string> split_expansion(std::string_view text, std::string_view ifs) {
    FieldBuilder split(ifs);
    split.expansion(text, true, false);
    std::vector<std::string> words;
    for (auto& field : split.done()) {
        words.push_back(std::move(field.text));
    }
    return words;
}

}  // namespace cjsh::tree_detail

std::vector<std::string> ShellScriptInterpreter::expand_word_list(std::string text) {
    std::string ifs_storage;
    const std::string ifs(cjsh_env::get_ifs_delimiters_view(ifs_storage));
    std::vector<syntax::Word> words;
    for (bool closed = false; !closed;) {
        try {
            syntax::Parser reader(text,
                                  syntax::with_runtime_extensions(syntax::current_grammar_rules()));
            words = reader.word_list(ifs);
            closed = true;
        } catch (const syntax::SyntaxError& error) {
            const std::string_view message = error.what();
            if (message == "unterminated single quote") {
                text.push_back('\'');
            } else if (message == "unterminated double quote") {
                text.push_back('"');
            } else {
                throw;
            }
        }
    }
    std::vector<std::string> out;
    for (const auto& word : words) {
        expand_word_fields(word, text, out, nullptr, Pathnames::Off);
    }
    return out;
}

void ShellScriptInterpreter::expand_command_word(const syntax::Word& word, std::string_view source,
                                                 std::vector<std::string>& out,
                                                 std::vector<ProcessSubstitution>* substitutions) {
    // This function runs for each word of each command, so it must stay small.
    if (config::dialect_policy().expansion.assignment_tilde) {
        expand_split_command_word(word, source, out, substitutions);
    } else {
        expand_word_fields(word, source, out, substitutions);
    }
}

void ShellScriptInterpreter::expand_split_command_word(
    const syntax::Word& word, std::string_view source, std::vector<std::string>& out,
    std::vector<ProcessSubstitution>* substitutions) {
    const auto with_homes = expand_assignment_word_tildes(word, source);
    expand_word_fields(with_homes ? *with_homes : word, source, out, substitutions);
}

// Expand a word of one part that needs no general expansion: a quoted text, $((expression)),
// "$name", or $name. Return false for each other word.
bool ShellScriptInterpreter::expand_single_part_word(const syntax::Word& word,
                                                     std::string_view source,
                                                     std::vector<std::string>& out,
                                                     Pathnames pathnames) {
    const auto& part = word.parts.front();
    const auto text = source.substr(part.span.begin, part.span.end - part.span.begin);
    if (part.kind == syntax::WordPartKind::SingleQuoted ||
        (part.kind == syntax::WordPartKind::DoubleQuoted && part.parts().empty() &&
         text.find('\\') == std::string_view::npos)) {
        out.emplace_back(text.substr(1, text.size() - 2));
        return true;
    }
    if (part.kind == syntax::WordPartKind::Arithmetic) {
        std::string ifs_storage;
        const std::string_view ifs = cjsh_env::get_ifs_delimiters_view(ifs_storage);
        if (ifs == " \t\n" || ifs.find_first_of("-0123456789") == std::string_view::npos) {
            std::string value;
            if (expand_value_part(part, source, false, value)) {
                out.push_back(std::move(value));
            }
            return true;
        }
    }
    if (config::active_profile().expansion) {
        // A plain scalar needs no array operations when the shell keeps it as one field.
        const bool quoted = part.kind == syntax::WordPartKind::DoubleQuoted &&
                            part.parts().size() == 1 &&
                            part.parts().front().span.begin == part.span.begin + 1 &&
                            part.parts().front().span.end + 1 == part.span.end;
        const auto& parameter = quoted ? part.parts().front() : part;
        const auto& policy = config::dialect_policy().expansion;
        if (pathnames != Pathnames::ArrayElement &&
            !shell->get_shell_option(ShellOption::RcExpandParam) &&
            (quoted || (!policy.default_word_split && policy.qualified_globs &&
                        !shell->get_shell_option(ShellOption::ShWordSplit) &&
                        !shell->get_shell_option(ShellOption::GlobSubst)))) {
            if (const auto* value = plain_parameter_value(variable_manager, parameter, source)) {
                if (quoted || !value->empty()) {
                    out.push_back(*value);
                }
                return true;
            }
        }
        return false;
    }
    if (config::dialect_policy().expansion.extended_patterns) {
        return false;
    }
    // "$name" is one field, with no splitting or pathname expansion.
    if (part.kind == syntax::WordPartKind::DoubleQuoted && part.parts().size() == 1) {
        const auto& inner = part.parts().front();
        const auto inner_text = source.substr(inner.span.begin, inner.span.end - inner.span.begin);
        if (inner.kind == syntax::WordPartKind::Parameter && inner.parts().empty() &&
            inner.span.begin == part.span.begin + 1 && inner.span.end + 1 == part.span.end &&
            inner_text.size() > 1 && inner_text.front() == '$' &&
            inner_text.find('\\') == std::string_view::npos) {
            const std::string_view name = parameter_name(inner_text);
            if (name == "@") {
                const auto& params = flags::get_positional_parameters();
                out.insert(out.end(), params.begin(), params.end());
                return true;
            }
            if (name.size() == 1 && name.front() >= '1' && name.front() <= '9') {
                check_parameter_set(name);
                out.push_back(flags::get_positional_parameter(name.front() - '1'));
                return true;
            }
            if (is_valid_identifier(name) && !is_dynamic_parameter(name)) {
                const std::string var_name(name);
                const auto lookup = variable_manager.find_plain_scalar_ptr(var_name);
                if (inner_text[1] == '{' && !lookup.value) {
                    return false;
                }
                if (lookup.resolved) {
                    if (lookup.value == nullptr) {
                        if (shell->get_shell_option(ShellOption::Nounset)) {
                            throw InterpreterError(
                                "parameter expansion error: " + var_name + ": parameter not set",
                                InterpreterError::Kind::Nounset);
                        }
                        out.emplace_back();
                        return true;
                    }
                    out.push_back(*lookup.value);
                    return true;
                }
                if (!nameref_array_fields(variable_manager, name)) {
                    check_parameter_set(name);
                    out.push_back(expand_parameter_expression(var_name));
                    return true;
                }
            }
        }
    }
    // An unquoted $name gives no field when empty, and splits directly when
    // pathname expansion cannot change its value.
    if (part.kind == syntax::WordPartKind::Parameter && part.parts().empty() && text.size() > 1 &&
        text.front() == '$' && text.find('\\') == std::string_view::npos) {
        const std::string_view name = parameter_name(text);
        if (is_valid_identifier(name) && !is_dynamic_parameter(name) &&
            !nameref_array_fields(variable_manager, name)) {
            static constexpr auto kExpandFlags = [] {
                std::array<std::uint8_t, 256> flags{};
                flags[static_cast<unsigned char>('*')] = 1U;
                flags[static_cast<unsigned char>('?')] = 1U;
                flags[static_cast<unsigned char>('[')] = 1U;
                flags[static_cast<unsigned char>('\\')] = 1U;
                flags[static_cast<unsigned char>('(')] = 2U;
                flags[static_cast<unsigned char>(' ')] = 4U;
                flags[static_cast<unsigned char>('\t')] = 4U;
                flags[static_cast<unsigned char>('\n')] = 4U;
                return flags;
            }();
            const std::string var_name(name);
            std::string value_storage;
            std::string_view value_view;
            const auto lookup = variable_manager.find_plain_scalar_ptr(var_name);
            if (text[1] == '{' && !lookup.value) {
                return false;
            }
            if (lookup.resolved) {
                if (lookup.value == nullptr) {
                    if (shell->get_shell_option(ShellOption::Nounset)) {
                        throw InterpreterError(
                            "parameter expansion error: " + var_name + ": parameter not set",
                            InterpreterError::Kind::Nounset);
                    }
                    return true;
                }
                value_view = *lookup.value;
            } else {
                check_parameter_set(name);
                value_storage = expand_parameter_expression(var_name);
                value_view = value_storage;
            }
            if (value_view.empty()) {
                return true;
            }

            std::string ifs_storage;
            const std::string_view ifs = cjsh_env::get_ifs_delimiters_view(ifs_storage);
            const std::uint8_t glob_mask =
                pathnames != Pathnames::Off && !shell->get_shell_option(ShellOption::Noglob)
                    ? static_cast<std::uint8_t>(1U | (config::extglob_enabled ? 2U : 0U))
                    : 0U;
            if (ifs == " \t\n") {
                const char* const data = value_view.data();
                const size_t len = value_view.size();
                std::uint8_t seen = 0;
                for (size_t idx = 0; idx < len; ++idx) {
                    seen |= kExpandFlags[static_cast<unsigned char>(data[idx])];
                }
                if ((seen & glob_mask) == 0) {
                    if ((seen & 4U) == 0) {
                        if (!value_storage.empty() && value_view.data() == value_storage.data()) {
                            out.push_back(std::move(value_storage));
                        } else {
                            out.emplace_back(value_view);
                        }
                        return true;
                    }
                    if (len >= 32) {
                        out.reserve(out.size() + len / 4);
                    }
                    size_t pos = 0;
                    while (pos < len) {
                        while (pos < len &&
                               (kExpandFlags[static_cast<unsigned char>(data[pos])] & 4U) != 0) {
                            ++pos;
                        }
                        if (pos >= len) {
                            break;
                        }
                        const size_t start = pos;
                        while (pos < len &&
                               (kExpandFlags[static_cast<unsigned char>(data[pos])] & 4U) == 0) {
                            ++pos;
                        }
                        out.emplace_back(data + start, pos - start);
                    }
                    return true;
                }
            } else {
                const bool no_glob =
                    glob_mask == 0 ||
                    (value_view.find_first_of("*?[\\") == std::string_view::npos &&
                     (!config::extglob_enabled || value_view.find('(') == std::string_view::npos));
                if (no_glob &&
                    (ifs.empty() || value_view.find_first_of(ifs) == std::string_view::npos)) {
                    if (!value_storage.empty() && value_view.data() == value_storage.data()) {
                        out.push_back(std::move(value_storage));
                    } else {
                        out.emplace_back(value_view);
                    }
                    return true;
                }
            }
        }
    }
    return false;
}

void ShellScriptInterpreter::expand_word_fields(const syntax::Word& word, std::string_view source,
                                                std::vector<std::string>& out,
                                                std::vector<ProcessSubstitution>* substitutions,
                                                Pathnames pathnames) {
    // The fast paths stay out of expand_complex_word, because its stack frame is large.
    const bool colon_prefix =
        pathnames == Pathnames::ArrayElement &&
        source.substr(word.span.begin, word.span.end - word.span.begin).find(':') !=
            std::string_view::npos;
    if (!colon_prefix && word.parts.size() == 1 &&
        (word.parts.front().kind == syntax::WordPartKind::Literal
             ? append_plain_literal(word, source, out)
             : expand_single_part_word(word, source, out, pathnames))) {
        return;
    }
    expand_complex_word(word, source, out, substitutions, pathnames);
}

void ShellScriptInterpreter::expand_complex_word(const syntax::Word& word, std::string_view source,
                                                 std::vector<std::string>& out,
                                                 std::vector<ProcessSubstitution>* substitutions,
                                                 Pathnames pathnames) {
    // Zsh expands substitutions once before it generates brace alternatives.
    std::optional<syntax::Word> replacement;
    const bool late_braces =
        config::dialect_policy().expansion.late_braces && !word_has_process_substitution(word);
    if (!late_braces && mixed_brace_within_limits(word, source)) {
        const auto choices = mixed_brace_choices(word, source);
        auto ranges =
            mixed_brace_ranges(word, source, choices ? choices->open : std::string_view::npos);
        std::optional<BraceRange> range;
        if (!ranges.empty() && ranges.back().values.size() > 1) {
            range = std::move(ranges.back());
            ranges.pop_back();
        }
        if (!ranges.empty()) {
            replacement = replace_single_ranges(word, std::move(ranges));
        }
        const auto& current_word = replacement ? *replacement : word;
        if (range) {
            for (const auto& value : range->values) {
                syntax::Word selected;
                append_word_range(selected, current_word, current_word.span.begin, range->open);
                syntax::WordPart generated;
                generated.kind = syntax::WordPartKind::Literal;
                generated.span = {range->open, range->close + 1};
                generated.payload = value;
                selected.parts.push_back(std::move(generated));
                append_word_range(selected, current_word, range->close + 1, current_word.span.end);
                selected.span = selected.parts.empty()
                                    ? syntax::Span{current_word.span.begin, current_word.span.begin}
                                    : syntax::Span{selected.parts.front().span.begin,
                                                   selected.parts.back().span.end};
                expand_word_fields(selected, source, out, substitutions, pathnames);
            }
            return;
        }
        if (choices) {
            size_t start = choices->open + 1;
            auto commas = choices->commas;
            commas.push_back(choices->close);
            for (const size_t end : commas) {
                syntax::Word selected;
                append_word_range(selected, current_word, current_word.span.begin, choices->open);
                append_word_range(selected, current_word, start, end);
                append_word_range(selected, current_word, choices->close + 1,
                                  current_word.span.end);
                selected.span = selected.parts.empty()
                                    ? syntax::Span{current_word.span.begin, current_word.span.begin}
                                    : syntax::Span{selected.parts.front().span.begin,
                                                   selected.parts.back().span.end};
                expand_word_fields(selected, source, out, substitutions, pathnames);
                start = end + 1;
            }
            return;
        }
    }
    const syntax::Word& expanded_word = replacement ? *replacement : word;
    std::string ifs_storage;
    const std::string_view ifs = cjsh_env::get_ifs_delimiters_view(ifs_storage);
    if (expanded_word.parts.size() == 1 &&
        expanded_word.parts.front().kind == syntax::WordPartKind::Arithmetic &&
        ifs.find_first_of("-0123456789") == std::string_view::npos) {
        std::string value;
        if (expand_value_part(expanded_word.parts.front(), source, false, value)) {
            out.push_back(std::move(value));
        }
        return;
    }
    FieldBuilder fields(ifs);
    const auto joined = [&](const std::vector<std::string>& values) {
        const auto separator = string_utils::first_character(ifs);
        std::string out;
        for (size_t i = 0; i < values.size(); ++i) {
            if (i > 0) {
                out += separator;
            }
            out += values[i];
        }
        return out;
    };

    const auto expand_part = [&](const auto& self, const syntax::WordPart& part,
                                 bool quoted) -> void {
        const std::string_view text =
            !part.generated_text().empty()
                ? part.generated_text()
                : source.substr(part.span.begin, part.span.end - part.span.begin);
        switch (part.kind) {
            case syntax::WordPartKind::ArrayLiteral:
                // Outside a Zsh declaration, name=(...) is a filename with glob qualifiers.
                if (config::dialect_policy().expansion.qualified_globs) {
                    if (!syntax::glob_qualifiers(text) &&
                        !shell->get_shell_option(ShellOption::Noglob)) {
                        throw InterpreterError("invalid glob qualifier: " + std::string(text),
                                               InterpreterError::Kind::GlobNoMatch);
                    }
                    fields.literal(text);
                    fields.mark_glob();
                }
                break;
            case syntax::WordPartKind::Literal:
                if (quoted) {
                    fields.quoted(text);
                } else {
                    fields.literal(text);
                    if (config::dialect_policy().expansion.qualified_globs &&
                        (syntax::has_extglob_operator(text) ||
                         syntax::has_unclosed_glob_bracket(text))) {
                        fields.mark_glob();
                    }
                }
                break;
            case syntax::WordPartKind::ExtendedGlob:
                if (!quoted && config::dialect_policy().expansion.qualified_globs &&
                    text.find('|') != std::string_view::npos) {
                    fields.mark_glob();
                }
                if (quoted || part.parts().empty()) {
                    if (quoted) {
                        fields.quoted(text);
                    } else {
                        fields.literal(text);
                    }
                } else {
                    fields.literal(text.substr(0, 1));
                    size_t cursor = part.span.begin + 1;
                    for (const auto& inner : part.parts()) {
                        if (inner.span.begin > cursor) {
                            fields.literal(source.substr(cursor, inner.span.begin - cursor));
                        }
                        self(self, inner, false);
                        cursor = inner.span.end;
                    }
                    const size_t end = part.span.end - 1;
                    if (cursor < end) {
                        fields.literal(source.substr(cursor, end - cursor));
                    }
                    fields.literal(text.substr(text.size() - 1));
                }
                if (!quoted) {
                    fields.mark_glob();
                }
                break;
            case syntax::WordPartKind::Escape:
                if (const auto value = escape_value(text); !value.empty()) {
                    fields.quoted(value, false);
                }
                break;
            case syntax::WordPartKind::SingleQuoted:
                fields.quoted(text.substr(1, text.size() - 2));
                break;
            case syntax::WordPartKind::DollarSingleQuoted: {
                std::string value;
                (void)expand_value_part(part, source, false, value);
                fields.quoted(value);
                break;
            }
            case syntax::WordPartKind::DoubleQuoted: {
                const auto& children = part.parts();
                const bool only_param = children.size() == 1 &&
                                        children.front().kind == syntax::WordPartKind::Parameter &&
                                        children.front().span.begin == part.span.begin + 1 &&
                                        children.front().span.end + 1 == part.span.end;
                // "$@" alone gives no field without positional parameters.
                if (!only_param) {
                    fields.mark_started();
                }
                size_t pos = part.span.begin + 1;
                const size_t end = part.span.end - 1;
                size_t next_part = 0;
                std::string pending_text;
                const auto flush = [&] {
                    if (!pending_text.empty()) {
                        fields.quoted(pending_text);
                        pending_text.clear();
                    }
                };
                while (pos < end) {
                    if (next_part < children.size() && children[next_part].span.begin == pos) {
                        flush();
                        self(self, children[next_part], true);
                        pos = children[next_part++].span.end;
                        continue;
                    }
                    const char ch = source[pos];
                    if (ch == '\\' && pos + 1 < end &&
                        std::string_view("$`\"\\\n").find(source[pos + 1]) !=
                            std::string_view::npos) {
                        if (source[pos + 1] != '\n') {
                            pending_text += source[pos + 1];
                        }
                        pos += 2;
                        continue;
                    }
                    pending_text += ch;
                    ++pos;
                }
                flush();
                break;
            }
            case syntax::WordPartKind::Parameter: {
                if (const auto* value = plain_parameter_value(variable_manager, part, source)) {
                    if (quoted) {
                        fields.quoted(*value);
                    } else {
                        fields.expansion(*value,
                                         config::dialect_policy().expansion.default_word_split ||
                                             shell->get_shell_option(ShellOption::ShWordSplit));
                    }
                    break;
                }
                const auto continued_parameter = joined_parameter_source(text);
                const std::string_view logical_text =
                    continued_parameter ? std::string_view(continued_parameter->text) : text;
                const std::string_view name = parameter_name(logical_text);
                const auto prefix = (config::active_profile().expansion != nullptr)
                                        ? expansion_prefix(name)
                                        : syntax::ParameterPrefix{};
                const bool split_fields =
                    prefix.split.value_or(config::dialect_policy().expansion.default_word_split ||
                                          shell->get_shell_option(ShellOption::ShWordSplit));
                const bool multiply =
                    config::active_profile().expansion &&
                    prefix.expand.value_or(shell->get_shell_option(ShellOption::RcExpandParam));
                const bool glob =
                    config::dialect_policy().expansion.qualified_globs &&
                    prefix.glob.value_or(shell->get_shell_option(ShellOption::GlobSubst));
                const bool split_product =
                    multiply && (prefix.split == true || (split_fields && !quoted));
                bool emitted = false;
                const auto emit = [&](const syntax::Word& operand,
                                      const std::optional<std::string>& home) {
                    emitted = true;
                    if (home) {
                        fields.quoted(*home);
                    }
                    for (const auto& inner : operand.parts) {
                        if ((!quoted || prefix.split == true) &&
                            inner.kind == syntax::WordPartKind::Literal) {
                            const auto literal =
                                source.substr(inner.span.begin, inner.span.end - inner.span.begin);
                            if (config::extglob_enabled &&
                                literal.find('(') != std::string_view::npos) {
                                fields.mark_glob();
                            }
                            fields.expansion(literal, split_fields, prefix.glob);
                        } else {
                            self(self, inner, quoted);
                        }
                    }
                };
                if (prefix.split.has_value() && !multiply) {
                    const auto value = expand_tree_parameter(part, source, quoted, emit);
                    if (!emitted) {
                        if (split_fields) {
                            fields.expansion(value, true, prefix.glob);
                        } else {
                            fields.quoted(value);
                        }
                    }
                    break;
                }
                std::optional<IndirectParameter> indirect;
                auto array = parameter_array(part, source, logical_text, indirect);
                if (!array) {
                    array = posix_positional_test_fields(logical_text);
                }
                const IndirectParameter* parameter = indirect ? &*indirect : nullptr;
                if (quoted && (!array || array->star)) {
                    fields.mark_started();
                }
                if (array) {
                    auto values = is_array_slice(array->operation)
                                      ? std::vector<std::string>{}
                                      : array_values(variable_manager, *array);
                    if (const auto operand = apply_array_operation(part, source, quoted, *array,
                                                                   parameter, values)) {
                        if (quoted && operand->begin == operand->end) {
                            fields.mark_started();
                        }
                        (void)expand_parameter_operand(part, source, quoted, *operand, emit);
                        break;
                    }
                    if (split_product) {
                        fields.expand_split_alternatives(joined(values), ifs, quoted, glob);
                        break;
                    }
                    if (multiply && (!quoted || !array->star)) {
                        fields.expand_alternatives(values, quoted, glob);
                        break;
                    }
                    if (quoted && array->star) {
                        fields.quoted(joined(values));
                        break;
                    }
                    if (config::active_profile().expansion && quoted && !array->star &&
                        array->name != "@" && values.empty() &&
                        !variable_manager.is_indexed_array(array->name) &&
                        !variable_manager.is_associative_array(array->name) &&
                        !variable_manager.variable_is_set(array->name)) {
                        fields.quoted("");
                        break;
                    }
                    // Unquoted, bash 5.3 joins the parameters with the first IFS
                    // character and splits the result. So an empty parameter is a field
                    // when IFS has no whitespace.
                    const bool positional = array->name == "@" || array->name == "*";

                    if (!quoted && split_fields && !ifs.empty()) {
                        fields.expansion(joined(values), true, prefix.glob);
                        break;
                    }
                    for (size_t i = 0; i < values.size(); ++i) {
                        if (i > 0) {
                            fields.field_break();
                        }
                        if (quoted) {
                            fields.quoted(values[i]);
                        } else {
                            fields.expansion(values[i], split_fields, prefix.glob);
                        }
                    }
                    break;
                }
                if ((parameter_open_brace(logical_text) != std::string_view::npos ||
                     config::active_profile().expansion) &&
                    (!is_field_parameter(name) || !part.parts().empty())) {
                    const std::string result =
                        expand_tree_parameter(part, source, quoted, emit, nullptr, parameter);
                    if (!emitted) {
                        if (split_product) {
                            fields.expand_split_alternatives(result, ifs, quoted, glob);
                        } else if (quoted) {
                            fields.quoted(result);
                        } else {
                            fields.expansion(result, split_fields, prefix.glob);
                        }
                    }
                    break;
                }
                if (!is_field_parameter(name)) {
                    const std::string value = expand_parameter_expression(std::string(name));
                    if (quoted) {
                        fields.quoted(value);
                    } else {
                        fields.expansion(value, split_fields);
                    }
                    break;
                }
                check_parameter_set(name);
                std::string value;
                if (scalar_special_parameter(name)) {
                    value = parameter_utils::get_special_parameter_value(std::string(name),
                                                                         shell.get());
                } else if (is_dynamic_parameter(name)) {
                    value = cjsh_env::get_shell_variable_value(std::string(name));
                } else {
                    value = expand_parameter_expression(std::string(name));
                }
                if (quoted) {
                    fields.quoted(value);
                } else {
                    fields.expansion(value, split_fields);
                }
                break;
            }
            case syntax::WordPartKind::ProcessSubstitution:
                // The pipeline replaces this text with the path of its pipe.
                fields.process_substitution(prepare_process_substitution(part, source));
                break;
            case syntax::WordPartKind::Arithmetic:
            case syntax::WordPartKind::CommandSubstitution:
            case syntax::WordPartKind::Backquote: {
                std::string value;
                (void)expand_value_part(part, source, quoted, value);
                if (quoted) {
                    fields.quoted(value);
                } else {
                    fields.expansion(value);
                }
                break;
            }
            default:
                break;
        }
    };

    const auto tilde = tilde_prefix(expanded_word, source);
    ExpansionEngine engine(shell.get());
    const bool brace_word = !late_braces && literal_brace_word(expanded_word, source);
    for (size_t i = 0; i < expanded_word.parts.size(); ++i) {
        const syntax::WordPart& part = expanded_word.parts[i];
        if (brace_word && i == 0) {
            std::string text;
            for (const auto& brace_part : expanded_word.parts) {
                const std::string_view part_text = source.substr(
                    brace_part.span.begin, brace_part.span.end - brace_part.span.begin);
                if (brace_part.kind == syntax::WordPartKind::Escape) {
                    text += '\x1F';
                    text += part_text.back();
                } else {
                    text += part_text;
                }
            }
            if (!looks_like_assignment(text)) {
                for (const auto& value : engine.expand_braces(text)) {
                    std::string literal = value;
                    literal.erase(std::remove(literal.begin(), literal.end(), '\x1F'),
                                  literal.end());
                    fields.literal(literal);
                    fields.field_break();
                }
                break;
            }
        }
        if (i == 0 && tilde) {
            const auto home = tilde_home(*tilde, source);
            if (home) {
                const syntax::Word rest = word_after_tilde_prefix(expanded_word, *tilde);
                fields.quoted(*home);
                for (const auto& suffix : rest.parts) {
                    expand_part(expand_part, suffix, false);
                }
                break;
            }
        }
        expand_part(expand_part, part, false);
    }

    for (auto& field : fields.done()) {
        const size_t start = out.size();
        const bool glob = field.glob && pathnames != Pathnames::Off &&
                          !shell->get_shell_option(ShellOption::Noglob);
        const auto emit = [&](std::string pattern, std::string text) {
            if (pathnames == Pathnames::ArrayElement && pattern.find(':') != std::string::npos) {
                expand_array_prefixes(pattern);
                text = remove_escape_markers(pattern);
            } else if (!pattern.empty() && pattern.front() == '=') {
                if (auto path = zsh_equals_expansion(text)) {
                    out.push_back(std::move(*path));
                    return;
                }
            }
            if (glob) {
                // A leading %? names a Zsh job. Later wildcards still match filenames.
                const size_t prefix = !pattern.empty() && pattern.front() == kQuoteMarker ? 1 : 0;
                if (config::active_profile().jobs && pattern.compare(prefix, 2, "%?") == 0) {
                    pattern.insert(prefix + 1, 1, kQuoteMarker);
                }
                auto matches = engine.expand_wildcards(pattern);
                if (pathnames != Pathnames::OneMatch || matches.size() <= 1) {
                    for (auto& match : matches) {
                        out.push_back(std::move(match));
                    }
                    return;
                }
            }
            out.push_back(std::move(text));
        };
        if (late_braces && field.braces == FieldBuilder::Braces::Expand &&
            shell->get_shell_option(ShellOption::BraceExpand)) {
            for (auto& pattern : engine.expand_braces(field.pattern)) {
                if (config::dialect_policy().expansion.extended_patterns && !pattern.empty() &&
                    pattern.front() == '~') {
                    const size_t slash = pattern.find('/');
                    if (const auto home =
                            tilde_home(pattern.substr(0, slash), slash != std::string::npos)) {
                        std::string prefix;
                        FieldBuilder::quote(prefix, *home);
                        pattern.replace(0, slash, prefix);
                    }
                }
                emit(pattern, remove_escape_markers(pattern));
            }
        } else {
            emit(std::move(field.pattern), std::move(field.text));
        }
        if (substitutions) {
            for (size_t index = start; index < out.size(); ++index) {
                for (auto item : field.substitutions) {
                    item.index = index;
                    substitutions->push_back(std::move(item));
                }
            }
        }
    }
}

void ShellScriptInterpreter::expand_arguments(const syntax::Command& command,
                                              std::string_view source, Command& prepared,
                                              ArgumentPhase phase) {
    const auto emit_assignment = [&](const syntax::Word& word, size_t prefix) {
        const size_t value_begin = word.span.begin + prefix;
        std::string value = syntax::join_word_prefix(word, source, value_begin);
        if (config::dialect_policy().variables.extended_assignments && prefix > 1 &&
            value.find('[') != std::string::npos) {
            const bool append = source[value_begin - 2] == '+';
            syntax::Word target;
            target.span = {word.span.begin, value_begin - 1 - append};
            append_word_range(target, word, target.span.begin, target.span.end);
            std::string reference;
            const bool associative = variable_manager.is_associative_array(
                std::string(source.substr(target.span.begin, value.find('['))));
            if (expand_assignment_target(target, source, associative, reference)) {
                value = variable_manager.quote_associative_subscript(std::move(reference));
                value += append ? "+=" : "=";
            }
        }
        (void)expand_word_value(word, source, word.span.begin + prefix, value);
        prepared.args.push_back(std::move(value));
    };
    prepared.args.reserve(command.assignments.size() + command.words.size());
    if ((phase == ArgumentPhase::Words || !command.redirections.empty()) &&
        config::dialect_policy().execution.trace_redirections && traces() &&
        !prepared.command_trace) {
        prepared.command_trace = std::make_shared<Command::ZshTrace>();
    }
    // POSIX expands the command words before the assignment words (XCU 2.9.1).
    const bool words_first =
        config::is_posix_mode() && !command.assignments.empty() && !command.words.empty();
    const auto expand_assignments = [&] {
        struct TempPrefixAssignmentGuard {
            VariableManager& manager;
            std::vector<VariableManager::TempScalarSnapshot> snapshots;
            ~TempPrefixAssignmentGuard() {
                for (auto it = snapshots.rbegin(); it != snapshots.rend(); ++it) {
                    manager.restore_temporary_scalar(*it);
                }
            }
        } prefix_guard{variable_manager, {}};

        for (size_t idx = 0; idx < command.assignments.size(); ++idx) {
            const auto& word = command.assignments[idx];
            const size_t prefix = operand_prefix(word, source);
            if (prefix > 0) {
                emit_assignment(word, prefix);
            } else {
                const auto text = source.substr(word.span.begin, word.span.end - word.span.begin);
                const size_t equals = text.find('=');
                emit_assignment(word, equals == std::string_view::npos ? 0 : equals + 1);
            }
            std::string& expanded = prepared.args.back();
            const size_t eq = expanded.find('=');
            if (config::dialect_policy().variables.extended_assignments && !command.words.empty() &&
                eq != std::string::npos) {
                if (const auto* array = array_operand(word, prefix)) {
                    // The command gets the words of an array literal as text, as in Bash.
                    expanded += '(';
                    const char* separator = "";
                    for (const auto& element :
                         std::get<syntax::WordPart::Elements>(array->payload)) {
                        expanded += std::exchange(separator, " ");
                        for (const auto& part : element.parts) {
                            if (part.kind == syntax::WordPartKind::Literal) {
                                expanded +=
                                    source.substr(part.span.begin, part.span.end - part.span.begin);
                            } else {
                                (void)expand_value_part(part, source, false, expanded);
                            }
                        }
                    }
                    expanded += ')';
                }
                if (eq > 1 && expanded[eq - 1] == '+' &&
                    is_valid_identifier(std::string_view(expanded).substr(0, eq - 1))) {
                    const std::string name = expanded.substr(0, eq - 1);
                    std::string target = name;
                    if (variable_manager.is_nameref(name)) {
                        const std::string resolved =
                            variable_manager.resolve_nameref_reference(name);
                        if (!resolved.empty() && is_valid_identifier(resolved)) {
                            target = resolved;
                        }
                    }
                    std::string assignment = target + "=";
                    assignment += variable_manager.appended_value(name, expanded.substr(eq + 1));
                    expanded = std::move(assignment);
                } else if (eq > 0 &&
                           is_valid_identifier(std::string_view(expanded).substr(0, eq))) {
                    const std::string name = expanded.substr(0, eq);
                    if (variable_manager.is_nameref(name)) {
                        const std::string resolved =
                            variable_manager.resolve_nameref_reference(name);
                        if (!resolved.empty() && is_valid_identifier(resolved) &&
                            resolved != name) {
                            expanded.replace(0, eq, resolved);
                        }
                    }
                }
            }
            if (idx + 1 < command.assignments.size()) {
                const size_t eq = expanded.find('=');
                if (eq != std::string::npos) {
                    const std::string name = expanded.substr(0, eq);
                    if (is_valid_identifier(name) && !readonly_manager_is_declared(name)) {
                        prefix_guard.snapshots.push_back(
                            variable_manager.bind_temporary_scalar(name, expanded.substr(eq + 1)));
                    }
                }
            }
        }
    };
    // Put the assignment words before the command words that PREPARED holds.
    const auto prepend_assignments = [&] {
        std::vector<std::string> words = std::move(prepared.args);
        prepared.args.clear();
        expand_assignments();
        prepared.assignment_word_count = prepared.args.size();
        prepared.args.insert(prepared.args.end(), std::make_move_iterator(words.begin()),
                             std::make_move_iterator(words.end()));
    };
    if (phase == ArgumentPhase::Assignments) {
        prepend_assignments();
        return;
    }
    if (!words_first && phase != ArgumentPhase::Words) {
        expand_assignments();
    }
    size_t first = prepared.args.size();
    DeclarationArrays declaration_arrays;
    size_t first_assignment = std::string::npos;
    // Preserve literal assignment syntax for Zsh. A quoted "x=3" is an ordinary argument.
    std::string declaration_trace;
    size_t traced_words = 0;
    const auto trace_words = [&] {
        while (traced_words < prepared.args.size()) {
            if (!declaration_trace.empty()) {
                declaration_trace.push_back(' ');
            }
            declaration_trace += cjsh_env::quote_trace_value(prepared.args[traced_words++]);
        }
    };
    bool scalar_operands = false;
    // True for alias. Its NAME=value operands expand as assignments, as in Bash.
    bool alias_operands = false;
    // False until the words give the name of the utility that runs.
    bool utility_known = false;
    // Bash and Zsh distinguish a literal declaration command from a name after expansion.
    bool literal_utility = !config::dialect_policy().expansion.expand_declaration_words &&
                           !config::dialect_policy().variables.typeset_attributes;
    bool noglob = false;
    for (const auto& word : command.words) {
        if (scalar_operands) {
            const size_t prefix =
                alias_operands ? assignment_prefix(word, source) : operand_prefix(word, source);
            if (prefix && !alias_operands &&
                config::dialect_policy().variables.typeset_attributes &&
                first_assignment == std::string::npos) {
                first_assignment = prepared.args.size() - first;
            }
            const auto* array = prefix ? array_operand(word, prefix) : nullptr;
            if (array != nullptr && !alias_operands) {
                const auto utility =
                    std::find_if(prepared.args.begin() + static_cast<std::ptrdiff_t>(first),
                                 prepared.args.end(), declaration_utility);
                if (utility != prepared.args.end()) {
                    const auto is_operand = [](const std::string& arg) {
                        return arg.size() < 2 || (arg[0] != '-' && arg[0] != '+') || arg == "--";
                    };
                    const auto last = std::find_if(utility + 1, prepared.args.end(), is_operand);
                    std::string target(source.substr(word.span.begin, prefix));
                    if (config::dialect_policy().variables.typeset_attributes) {
                        const auto index = prepared.args.size() - first;
                        const std::string name = target.substr(0, target.size() - 1);
                        if (!is_valid_identifier(name)) {
                            throw InterpreterError(name + ": not valid in this context",
                                                   InterpreterError::Kind::ListAbort);
                        }
                        const bool associative =
                            variable_manager.is_associative_array(name) ||
                            std::any_of(utility + 1, last, [](const auto& option) {
                                return option.find('A') != std::string::npos;
                            });
                        auto elements = expand_array_assignment(*array, source, associative);
                        if (traces()) {
                            trace_words();
                            declaration_trace += " " + target;
                            append_command_trace_array(declaration_trace, elements);
                        }
                        declaration_arrays.emplace(index, std::move(elements));
                        prepared.args.push_back(std::move(target));
                    } else {
                        assign_declaration_array(*utility, {utility + 1, last}, target, *array,
                                                 source);
                        target.pop_back();
                        bool append = false;
                        prepared.args.push_back(normalize_assignment_target(target, append));
                    }
                    traced_words = prepared.args.size();
                    continue;
                }
            }
            if (prefix && literal_utility && array == nullptr) {
                const bool trace = !alias_operands &&
                                   config::dialect_policy().execution.trace_redirections &&
                                   traces();
                if (trace) {
                    trace_words();
                }
                emit_assignment(word, prefix);
                if (trace) {
                    const std::string_view value = prepared.args.back();
                    const size_t start = value.find('=') + 1;
                    declaration_trace.push_back(' ');
                    declaration_trace.append(value.substr(0, start));
                    declaration_trace += cjsh_env::quote_trace_value(value.substr(start));
                    traced_words = prepared.args.size();
                }
                continue;
            }
            if (!alias_operands && special_parameter_operand(word, source)) {
                prepared.args.emplace_back(
                    source.substr(word.span.begin, word.span.end - word.span.begin));
                continue;
            }
        }
        const size_t operand_index = prepared.args.size();
        const bool needs_name = operand_index == first;
        if (!needs_name && config::dialect_policy().variables.extended_assignments &&
            is_text_assignment_utility(prepared.args[first])) {
            const size_t prefix = operand_prefix(word, source);
            if (const auto* array = prefix ? array_operand(word, prefix) : nullptr) {
                // The utility reads the literal as text.
                std::string text(source.substr(word.span.begin, prefix));
                text += '(';
                for (const auto& element : std::get<syntax::WordPart::Elements>(array->payload)) {
                    (void)expand_word_value(element, source, element.span.begin, text);
                    text += ' ';
                }
                if (text.back() == ' ') {
                    text.pop_back();
                }
                prepared.args.push_back(text + ')');
                continue;
            }
        }
        try {
            if (noglob) {
                expand_word_fields(word, source, prepared.args, &prepared.process_substitutions,
                                   Pathnames::Off);
            } else {
                expand_command_word(word, source, prepared.args, &prepared.process_substitutions);
            }
        } catch (InterpreterError& error) {
            // Zsh expands filenames in the child when it runs an external command.
            if (config::dialect_policy().expansion.qualified_globs &&
                error.kind == InterpreterError::Kind::GlobNoMatch && !needs_name &&
                prefix_failure_is_local(*shell, prepared.args, first)) {
                error.kind = InterpreterError::Kind::Command;
            }
            throw;
        }
        if (config::dialect_policy().variables.typeset_attributes && !utility_known) {
            auto at = first;
            if (at < prepared.args.size() &&
                builtin_has_flag(prepared.args[at], kFlagBuiltinPrefix)) {
                ++at;
            }
            while (at < prepared.args.size()) {
                if (prepared.args[at] == "-") {
                    prepared.login_name = true;
                } else if (prepared.args[at] == "noglob") {
                    noglob = true;
                } else {
                    break;
                }
                prepared.args.erase(prepared.args.begin() + static_cast<std::ptrdiff_t>(at));
                for (auto& substitution : prepared.process_substitutions) {
                    if (substitution.destination == ProcessSubstitutionDestination::Argument &&
                        substitution.index > at) {
                        --substitution.index;
                    }
                }
            }
            if (prepared.args.size() == first) {
                continue;
            }
        }
        const auto text = source.substr(word.span.begin, word.span.end - word.span.begin);
        if (!needs_name && builtin_has_flag(prepared.args[first], kFlagUnset) &&
            text.find('[') != std::string_view::npos &&
            std::any_of(word.parts.begin(), word.parts.end(), word_part_has_expansion)) {
            for (size_t i = operand_index; i < prepared.args.size(); ++i) {
                prepared.args[i] =
                    variable_manager.quote_associative_subscript(std::move(prepared.args[i]));
            }
        }
        if (needs_name && prepared.args.size() > first) {
            literal_utility =
                literal_utility || (&word == &command.words.front() &&
                                    builtin_has_flag(text, kFlagDeclaration | kFlagAlias));
        }
        if (!utility_known) {
            // command, builtin, and exec run the utility that follows their options. Only a
            // declaration utility or alias changes how the operands expand.
            size_t name = first;
            while (name < prepared.args.size() && command_wrapper(prepared.args[name])) {
                ++name;
                while (name < prepared.args.size() && prepared.args[name].size() > 1 &&
                       prepared.args[name].front() == '-' && prepared.args[name] != "--") {
                    ++name;
                }
                name += name < prepared.args.size() && prepared.args[name] == "--" ? 1 : 0;
            }
            if (name < prepared.args.size()) {
                utility_known = true;
                alias_operands = builtin_has_flag(prepared.args[name], kFlagAlias);
                scalar_operands =
                    (alias_operands || declaration_utility(prepared.args[name])) &&
                    (!config::dialect_policy().variables.typeset_attributes || literal_utility);
            }
        }
    }

    if (!declaration_trace.empty()) {
        trace_words();
        if (prepared.command_trace) {
            prepared.command_trace->declaration = std::move(declaration_trace);
        } else {
            prompt::write_trace_line(declaration_trace);
            prepared.traced = true;
        }
    }
    // A literal assignment ends the function name list. Quoted or expanded
    // arguments that contain '=' still name functions.
    const bool function_assignment =
        first_assignment != std::string::npos &&
        std::any_of(prepared.args.begin() + static_cast<std::ptrdiff_t>(first),
                    prepared.args.begin() + static_cast<std::ptrdiff_t>(first + first_assignment),
                    [](const auto& arg) {
                        return !arg.empty() && (arg.front() == '-' || arg.front() == '+') &&
                               arg.find('f') != std::string::npos;
                    });
    if (!declaration_arrays.empty() || function_assignment) {
        // Apply the operands after expansion and after redirection.
        std::vector<std::string> args(prepared.args.begin() + static_cast<std::ptrdiff_t>(first),
                                      prepared.args.end());
        prepared.original_text =
            source.substr(command.span.begin, command.span.end - command.span.begin);
        prepared.tree_action = [args = std::move(args), arrays = std::move(declaration_arrays),
                                first_assignment](Command& expanded) {
            if (expanded.command_trace) {
                shell->trace_command(expanded);
            }
            return declare_command(args, shell.get(), arrays, first_assignment);
        };
    }
    // The environment of a command has no array elements.
    if (config::dialect_policy().variables.extended_assignments && prepared.args.size() > first) {
        for (size_t i = first; i-- > 0;) {
            const std::string target = prepared.args[i].substr(0, prepared.args[i].find('='));
            if (target.find('[') == std::string::npos) {
                continue;
            }
            print_error(
                {ErrorType::INVALID_ARGUMENT, "", "`" + target + "': not a valid identifier", {}});
            prepared.args.erase(prepared.args.begin() + static_cast<std::ptrdiff_t>(i));
            for (auto& substitution : prepared.process_substitutions) {
                substitution.index -= substitution.index > i ? 1 : 0;
            }
            --first;
        }
    }
    prepared.assignment_word_count = first;
    if (words_first && phase == ArgumentPhase::All) {
        prepend_assignments();
    }
}
