/*
  word_scanner.cpp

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

#include "word_scanner.h"

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "grammar_rules.h"
#include "parser_utils.h"
#include "syntax_parser.h"
#include "syntax_parser_internal.h"
#include "syntax_tree.h"

namespace syntax {

using namespace detail;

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

namespace {

bool is_scan_command_start_keyword(std::string_view text) {
    if (text.empty() || text.size() > 5) {
        return false;
    }
    switch (text[0]) {
        case '{':
        case '!':
            return text.size() == 1;
        case 'i':
            return text == "if";
        case 'd':
            return text == "do";
        case 't':
            return text == "then" || text == "time";
        case 'e':
            return text == "else" || text == "elif";
        case 'w':
            return text == "while";
        case 'u':
            return text == "until";
        default:
            return false;
    }
}

}  // namespace

// Read tokens with the tolerant lexer and add them to tokens when it is not null.
// In a substitution, stop after the ) that closes it and return true. Return false
// at the end of the source.
bool Parser::scan_tokens(std::vector<ScanToken>* tokens, bool substitution) {
    const RestoreFlag restore_discard{discard_ast_, std::exchange(discard_ast_, true)};
    size_t parens = 0;
    // A ) after a case pattern does not close the substitution. Each open case has the count of
    // its open braces. The count is zero when the case uses in and esac.
    std::vector<size_t> cases;
    int case_head = 0;     // 2 before the subject of a case, and 1 before its opener
    bool in_test = false;  // in [[ ]] of a case with braces
    const RestoreFlag restore_compact{compact_function_brace_body_, compact_function_brace_body_};
    std::string_view here_document_op;
    bool command_start = true;  // a case or esac word here is a reserved word
    for (;;) {
        compact_function_brace_body_ =
            std::any_of(cases.begin(), cases.end(), [](size_t braces) { return braces > 0; });
        Token token = lex();
        if (token.kind == TokenKind::End) {
            return false;
        }
        // A delimiter with an unclosed quote starts no here-document.
        // The regions of the word are the last ones that the lexer recorded.
        const auto open_quote = [&] {
            const auto& regions = scan_->regions;
            for (auto it = regions.rbegin(); it != regions.rend(); ++it) {
                if (it->span.begin < token.span.begin) {
                    return false;
                }
                if (!it->closed) {
                    return true;
                }
            }
            return false;
        };
        if (!here_document_op.empty() && token.kind == TokenKind::Word && !open_quote()) {
            add_here_document(here_document_op, token.word);
        }
        here_document_op = {};
        ScanToken scanned;
        scanned.span = token.span;
        if (token.kind == TokenKind::Newline) {
            scanned.kind = ScanTokenKind::Newline;
        } else if (token.kind == TokenKind::Word) {
            const std::string_view text =
                source_.substr(token.span.begin, token.span.end - token.span.begin);
            if (std::exchange(case_head, std::max(case_head - 1, 0)) == 1 && rules_.zsh_groups &&
                text.front() == '{') {
                cases.back() = 1;
                if (text == "{}") {
                    cases.pop_back();
                }
            } else if (command_start && token.literal && token.text == "case") {
                cases.push_back(0);
                case_head = 2;
            } else if (!cases.empty() && cases.back() > 0) {
                if (closes_brace_case(text, command_start, in_test, cases.back())) {
                    cases.pop_back();
                }
            } else if (command_start && token.literal && token.text == "esac" && !cases.empty()) {
                cases.pop_back();
            }
        } else {
            scanned.kind = ScanTokenKind::Operator;
            if (token.text == "<<" || token.text == "<<-") {
                here_document_op = token.text;
            } else if (token.text == "(") {
                const size_t second = paren_at(token.span.end);
                if (second != std::string_view::npos &&
                    try_arithmetic(token.span.begin, second + 1, true)) {
                    scanned.kind = ScanTokenKind::Arithmetic;
                    scanned.span.end = pos_;
                    record(RegionKind::Arithmetic, scanned.span);
                } else {
                    pos_ = token.span.end;
                    ++parens;
                }
            } else if (token.text == ")") {
                if (substitution && parens == 0 && cases.empty()) {
                    return true;
                }
                parens -= parens > 0 ? 1 : 0;
            }
        }
        // The next word starts a command after a newline, a control operator, or a
        // reserved word that a command follows.
        command_start =
            scanned.kind == ScanTokenKind::Newline ||
            (scanned.kind == ScanTokenKind::Operator && !is_redirection_operator(token.text)) ||
            (scanned.kind == ScanTokenKind::Word && token.literal &&
             is_scan_command_start_keyword(token.text));
        if (tokens != nullptr) {
            tokens->push_back(scanned);
        }
    }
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

}  // namespace syntax
