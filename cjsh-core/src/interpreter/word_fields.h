/*
  word_fields.h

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

#ifndef CJSH_CORE_SRC_INTERPRETER_WORD_FIELDS_H
#define CJSH_CORE_SRC_INTERPRETER_WORD_FIELDS_H

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cwchar>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "dialect_syntax.h"
#include "parser.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"
#include "string_utils.h"
#include "tree_executor_internal.h"

namespace cjsh::tree_detail {

inline constexpr char kQuoteMarker = '\x1F';  // the pattern quotes the next character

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

    explicit FieldBuilder(std::string_view ifs, bool defer_splitting = false) {
        if (defer_splitting) {
            deferred_.emplace();
            return;
        }
        if (std::any_of(ifs.begin(), ifs.end(), [](unsigned char ch) { return ch >= 0x80; }) &&
            MB_CUR_MAX > 1 && !config::dialect_policy().expansion.byte_strings) {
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
        if (deferred_) {
            return defer(&FieldBuilder::quoted, std::string(text), escaped_open);
        }
        if (escaped_open && field_.braces == Braces::None) {
            field_.braces = Braces::Escaped;
        }
        started_ = true;
        list_empty_ = false;
        pending_ = false;
        field_.text.append(text);
        quote(field_.pattern, text);
    }

    // The next split expansion follows a quoted list even if a literal separates them.
    // Its delimiters each end a field. A final empty parameter survives only if the
    // list ends the split regions of this word or another quote protects that field.
    void quoted_parameter(std::string_view text) {
        if (deferred_) {
            return defer(&FieldBuilder::quoted_parameter, std::string(text));
        }
        const bool empty = text.empty() && (!started_ || list_empty_);
        quoted(text);
        list_empty_ = empty;
        after_list_ = true;
    }

    void end_quote() {
        if (deferred_) {
            return defer(&FieldBuilder::end_quote);
        }
        list_empty_ = false;
    }

    // Append unquoted text that belongs to one field.
    void literal(std::string_view text) {
        if (deferred_) {
            return defer(&FieldBuilder::literal, std::string(text));
        }
        if (text.empty()) {
            return;
        }
        started_ = true;
        list_empty_ = false;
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
                   std::optional<bool> glob = std::nullopt, bool continuation = false) {
        if (deferred_) {
            return defer(&FieldBuilder::expansion, std::string(text), split_fields, glob,
                         continuation);
        }
        // Each expansion has a separate group of delimiters. The elements of a list share one.
        if (!continuation && config::dialect_policy().expansion.split_after_expansion) {
            pending_ = false;
            separate_delimiters_ = std::exchange(after_list_, false);
            if (std::exchange(list_empty_, false)) {
                started_ = false;
            }
        }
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
        if (deferred_) {
            return defer(&FieldBuilder::mark_started);
        }
        started_ = true;
        list_empty_ = false;
    }

    void process_substitution(ProcessSubstitution substitution) {
        if (deferred_) {
            return defer(&FieldBuilder::process_substitution, substitution);
        }
        substitution.byte_offset = field_.text.size();
        quoted(substitution.spelling);
        field_.substitutions.push_back(std::move(substitution));
    }

    // The field has a pattern that the wildcard matcher reads, such as @(a|b).
    void mark_glob() {
        if (deferred_) {
            return defer(&FieldBuilder::mark_glob);
        }
        field_.glob = true;
    }

    void expand_split_alternatives(std::string_view text, std::string_view ifs, bool quoted_value,
                                   bool glob) {
        expand_alternatives(split_expansion(text, ifs), quoted_value, glob);
    }

    // Keep the unfinished alternatives together. The remaining parts of the word run once.
    void expand_alternatives(const std::vector<std::string>& values, bool quoted_value, bool glob) {
        if (deferred_) {
            return defer(&FieldBuilder::expand_alternatives, values, quoted_value, glob);
        }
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
    void field_break(bool whitespace = false) {
        if (deferred_) {
            return defer(&FieldBuilder::field_break, whitespace);
        }
        if (whitespace) {
            delimiter(" ");
            return;
        }
        if (started_) {
            finish();
        }
        pending_ = false;
    }

    std::vector<Field> done() {
        if (deferred_) {
            const auto ifs = cjsh_env::get_ifs_delimiters();
            FieldBuilder result(ifs);
            for (const auto& emit : *deferred_) {
                emit(result);
            }
            return result.done();
        }
        if (started_) {
            finish();
        }
        return std::move(fields_);
    }

   private:
    // Preserve expanded text and quoting until the final assignment to IFS in this word.
    // A second expansion would repeat substitutions and arithmetic side effects.
    template <typename Method, typename... Args>
    void defer(Method method, const Args&... args) {
        deferred_->emplace_back([=](FieldBuilder& target) { (target.*method)(args...); });
    }

    void delimiter(std::string_view ch) {
        if (!separate_delimiters_ && (ch == " " || ch == "\t" || ch == "\n")) {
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
        list_empty_ = false;
    }

    std::optional<std::vector<std::function<void(FieldBuilder&)>>> deferred_;
    std::optional<std::vector<Field>> alternatives_;
    bool preserve_empty_ = false;
    std::array<bool, 256> ifs_bytes_{};
    std::vector<std::string_view> ifs_characters_;
    std::vector<Field> fields_;
    Field field_;
    bool started_ = false;  // the field exists, also when it is empty
    bool after_list_ = false;
    bool list_empty_ = false;
    bool separate_delimiters_ = false;
    bool pending_ = false;  // IFS whitespace ended the last field
};

}  // namespace cjsh::tree_detail

#endif  // CJSH_CORE_SRC_INTERPRETER_WORD_FIELDS_H
