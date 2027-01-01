/*
  word_scanner.cpp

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

#include "word_scanner.h"

#include <algorithm>
#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "grammar_rules.h"
#include "syntax_parser.h"
#include "syntax_tree.h"

namespace syntax {

WordScan scan_words(std::string_view text, const GrammarRules& rules) {
    return Parser::scan(text, rules);
}

WordScan scan_words(std::string_view text) {
    return scan_words(text, current_grammar_rules());
}

std::vector<Region> scan_here_document(std::string_view body, const GrammarRules& rules) {
    return Parser::scan_here_document(body, rules);
}

QuoteMap::QuoteMap(std::string_view text, const GrammarRules& rules, bool keep_tokens)
    : scan_(Parser::scan(text, rules, keep_tokens)) {
    paint(text);
}

QuoteMap::QuoteMap(std::string_view text) : QuoteMap(text, current_grammar_rules()) {
}

// The regions come outer first, so an inner region paints over its parent.
void QuoteMap::paint(std::string_view text) {
    bytes_.assign(text.size() + 1, Byte{});
    if (scan_.regions.empty()) {
        return;
    }
    const size_t limit = bytes_.size();
    const auto fill = [&](size_t begin, size_t end, Quote quote) {
        const size_t stop = std::min(end, limit);
        for (size_t i = begin; i < stop; ++i) {
            bytes_[i].set_quote(quote);
        }
    };
    const auto set_mark = [&](size_t i) {
        if (i < limit) {
            bytes_[i].set_mark();
        }
    };
    for (const Region& region : scan_.regions) {
        const size_t begin = region.span.begin;
        // An unclosed region also covers the entry for the end of the text.
        const size_t end = region.closed ? region.span.end : limit;
        switch (region.kind) {
            case RegionKind::Escape:
                set_mark(begin);
                if (begin + 1 < limit) {
                    bytes_[begin + 1].set_escaped();
                }
                break;
            case RegionKind::SingleQuoted:
            case RegionKind::DollarSingleQuoted:
            case RegionKind::DoubleQuoted:
            case RegionKind::Backquote: {
                // A backquote body is shell syntax, as the body of $( ).
                const Quote quote = region.kind == RegionKind::SingleQuoted ? Quote::Single
                                    : region.kind == RegionKind::DollarSingleQuoted
                                        ? Quote::DollarSingle
                                    : region.kind == RegionKind::DoubleQuoted ? Quote::Double
                                                                              : Quote::None;
                // Line continuations can separate $ and the quote.
                const size_t body = region.kind == RegionKind::DollarSingleQuoted
                                        ? text.find('\'', begin) + 1
                                        : begin + 1;
                for (size_t i = begin; i < body; ++i) {
                    set_mark(i);
                }
                fill(body, region.closed ? end - 1 : end, quote);
                if (region.closed) {
                    set_mark(end - 1);
                }
                break;
            }
            case RegionKind::CommandSubstitution:
            case RegionKind::ProcessSubstitution: {
                // The body is shell syntax, also inside double quotes.
                const size_t body = text.find('(', begin);
                fill(body == std::string_view::npos ? limit : body + 1,
                     region.closed ? end - 1 : end, Quote::None);
                break;
            }
            case RegionKind::Comment:
                fill(begin, end, Quote::Comment);
                break;
            case RegionKind::HereDocumentBody:
                // Before the newline of the command line, no body has started yet.
                if (region.closed || begin < text.size() ||
                    (!text.empty() && text.back() == '\n')) {
                    fill(begin, end, Quote::HereDocument);
                }
                break;
            default:
                break;
        }
    }
}

std::vector<std::string> split_words(std::string_view text, bool remove_quotes) {
    if (!remove_quotes) {
        const WordScan scanned = scan_words(text);
        std::vector<std::string> words;
        words.reserve(std::min<size_t>(scanned.tokens.size(), 16));
        size_t previous_end = std::string_view::npos;
        for (const ScanToken& token : scanned.tokens) {
            if (token.kind == ScanTokenKind::Newline) {
                previous_end = std::string_view::npos;
                continue;
            }
            if (token.span.begin != previous_end) {
                words.emplace_back();
            }
            words.back().append(text.data() + token.span.begin, token.span.end - token.span.begin);
            previous_end = token.span.end;
        }
        return words;
    }

    const QuoteMap map(text);
    const auto& tokens = map.scan().tokens;
    const bool has_regions = !map.scan().regions.empty();
    std::vector<std::string> words;
    // Adjacent tokens can share a word. Limit excess capacity for long inputs.
    words.reserve(std::min<size_t>(tokens.size(), 16));
    size_t previous_end = std::string_view::npos;
    for (const ScanToken& token : tokens) {
        if (token.kind == ScanTokenKind::Newline) {
            previous_end = std::string_view::npos;
            continue;
        }
        // Tokens with no blank between them are one word.
        if (token.span.begin != previous_end) {
            words.emplace_back();
        }
        std::string& current = words.back();
        if (!has_regions) {
            current.append(text.data() + token.span.begin, token.span.end - token.span.begin);
        } else {
            size_t run_begin = token.span.begin;
            for (size_t i = token.span.begin; i < token.span.end; ++i) {
                if (map.mark(i)) {
                    if (i > run_begin) {
                        current.append(text.data() + run_begin, i - run_begin);
                    }
                    run_begin = i + 1;
                }
            }
            if (token.span.end > run_begin) {
                current.append(text.data() + run_begin, token.span.end - run_begin);
            }
        }
        previous_end = token.span.end;
    }
    return words;
}

WordScan Parser::scan(std::string_view source, const GrammarRules& rules, bool keep_tokens) {
    WordScan result;
    if (keep_tokens) {
        result.tokens.reserve(std::min<size_t>(source.size() / 4 + 4, 256));
    }
    try {
        Parser parser(source, rules);
        parser.scan_ = &result;
        parser.scan_tokens(keep_tokens ? &result.tokens : nullptr, false);
    } catch (const SyntaxError&) {
        result.complete = false;  // For example, the input nests too deeply.
    }
    sort_regions(result.regions);
    return result;
}

std::vector<Region> Parser::scan_here_document(std::string_view body, const GrammarRules& rules) {
    WordScan result;
    try {
        Parser parser(body, rules);
        parser.scan_ = &result;
        (void)parser.here_document_word();
    } catch (const SyntaxError&) {
        // The regions before the error stay.
    }
    sort_regions(result.regions);
    return std::move(result.regions);
}

// The lexer records a region when the region ends, so inner regions come first.
void Parser::sort_regions(std::vector<Region>& regions) {
    const auto region_order = [](const Region& left, const Region& right) {
        return left.span.begin != right.span.begin ? left.span.begin < right.span.begin
                                                   : left.span.end > right.span.end;
    };
    if (!std::is_sorted(regions.begin(), regions.end(), region_order)) {
        std::stable_sort(regions.begin(), regions.end(), region_order);
    }
}

std::vector<Word> Parser::word_list(std::string_view delimiters) {
    join_names_ = false;
    decode_quoted_operands_ = false;
    std::vector<Word> words;
    Word word;
    const auto finish_word = [&] {
        if (!word.parts.empty()) {
            word.span = {word.parts.front().span.begin, word.parts.back().span.end};
            words.push_back(std::move(word));
            word = Word();
        }
    };
    const std::string stops = std::string("\\'\"`$").append(delimiters);
    while (pos_ < source_.size()) {
        const size_t begin = pos_;
        const char ch = source_[begin];
        if (ch == '\\' && source_.substr(begin + 1, 1) == "\n") {
            pos_ += 2;
        } else if (ch == '\\') {
            WordPart part;
            part.kind = WordPartKind::Escape;
            pos_ = std::min(begin + 2, source_.size());
            part.span = {begin, pos_};
            word.parts.push_back(std::move(part));
        } else if (ch == '\'') {
            word.parts.push_back(scan_single_quoted(begin, WordPartKind::SingleQuoted));
        } else if (ch == '"') {
            word.parts.push_back(scan_double_quoted());
        } else if (ch == '`') {
            word.parts.push_back(scan_backquote(false));
        } else if (delimiters.find(ch) != std::string_view::npos) {
            finish_word();
            ++pos_;
        } else {
            // As in Bash, $ before a quote is literal here.
            const bool before_quote = begin + 1 < source_.size() &&
                                      (source_[begin + 1] == '\'' || source_[begin + 1] == '"');
            auto part = ch == '$' && !before_quote ? scan_dollar(false) : std::nullopt;
            if (part) {
                word.parts.push_back(std::move(*part));
            } else {
                pos_ = std::min(source_.find_first_of(stops, begin + 1), source_.size());
                append_literal(word, begin, pos_);
            }
        }
    }
    finish_word();
    return words;
}

std::vector<WordPart> Parser::prompt_expansions() {
    decode_quoted_operands_ = false;
    std::vector<WordPart> parts;
    while ((pos_ = source_.find_first_of("$\\", pos_)) != std::string_view::npos) {
        if (source_[pos_] == '\\') {
            if (source_.substr(pos_, 3) == "\\D{") {
                const auto end = source_.find('}', pos_ + 3);
                if (end != std::string_view::npos) {
                    pos_ = end + 1;
                    continue;
                }
            }
            pos_ += 2;
        } else if (auto part = scan_dollar(true)) {
            parts.push_back(std::move(*part));
        } else {
            ++pos_;
        }
    }
    return parts;
}

std::optional<WordPart> Parser::scan_template_command(
    size_t begin, const std::function<WordPart(Parser&)>& scan) {
    if (template_commands_ == nullptr || template_quotes_ == TemplateQuotes::Off) {
        return std::nullopt;
    }
    std::string text = template_commands_->text(begin);
    try {
        Parser inner(text, rules_, interrupted_, depth_ + 1);
        WordPart part = scan(inner);
        pos_ = template_commands_->template_offset(begin, inner.pos_);
        part.span = {begin, pos_};
        return part;
    } catch (const SyntaxError& error) {
        fail(error.what(), begin,
             std::make_shared<SubstitutionError>(SubstitutionError{std::move(text), error}));
    }
}

}  // namespace syntax
