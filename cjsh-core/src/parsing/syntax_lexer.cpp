/*
  syntax_lexer.cpp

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
#include "syntax_parser.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "grammar_rules.h"
#include "parser_utils.h"
#include "syntax_parser_internal.h"
#include "syntax_tree.h"

namespace syntax {

using namespace detail;

namespace {

// The here-document delimiter after quote removal. Any quote character marks it quoted.
std::string here_document_delimiter(std::string_view text, bool& quoted) {
    std::string delimiter;
    for (size_t i = 0; i < text.size(); ++i) {
        const char ch = text[i];
        if (ch == '\\' && i + 1 < text.size() && text[i + 1] == '\n') {
            ++i;  // A line continuation is not a quote.
        } else if (ch == '\\') {
            quoted = true;
            if (i + 1 < text.size()) {
                delimiter += text[++i];
            }
        } else if (ch == '\'') {
            quoted = true;
            for (++i; i < text.size() && text[i] != '\''; ++i) {
                delimiter += text[i];
            }
        } else if (ch == '"') {
            quoted = true;
            for (++i; i < text.size() && text[i] != '"'; ++i) {
                if (text[i] == '\\' && i + 1 < text.size() && text[i + 1] == '\n') {
                    ++i;  // A line continuation inside double quotes.
                    continue;
                }
                if (text[i] == '\\' && i + 1 < text.size() &&
                    std::string_view("\\\"$`").find(text[i + 1]) != std::string_view::npos) {
                    ++i;
                }
                delimiter += text[i];
            }
        } else if (ch == '$' && i + 1 < text.size() &&
                   (text[i + 1] == '\'' || text[i + 1] == '"')) {
            continue;
        } else {
            delimiter += ch;
        }
    }
    return delimiter;
}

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

// POSIX has ${name}, ${#name}, and the -, =, ?, +, #, and % operators.
void Parser::check_posix_parameter(size_t begin, size_t body) const {
    size_t pos = body;
    const auto at = [this, &pos](std::string_view chars) {
        return pos < source_.size() && chars.find(source_[pos]) != std::string_view::npos;
    };
    if (at("!") && pos + 1 < source_.size() && source_[pos + 1] != '}') {
        not_available("${!name}", begin);
    }
    if (at("#") && pos + 1 < source_.size() && source_[pos + 1] != '}') {
        const char next = source_[pos + 1];
        const bool next_is_special_only =
            pos + 2 < source_.size() && source_[pos + 2] == '}' &&
            std::string_view("@*#?$!-").find(next) != std::string_view::npos;
        const bool next_starts_param =
            is_valid_identifier_start(next) || std::isdigit(static_cast<unsigned char>(next)) != 0;
        if (next_starts_param || next_is_special_only) {
            ++pos;
        }
    }
    if (pos < source_.size() && is_valid_identifier_start(source_[pos])) {
        while (pos < source_.size() && is_valid_identifier_char(source_[pos])) {
            ++pos;
        }
    } else {
        ++pos;
    }
    if (at("[")) {
        not_available("an array subscript", begin);
    }
    if (at(":") && pos + 1 < source_.size() &&
        std::string_view("-=?+").find(source_[pos + 1]) == std::string_view::npos) {
        not_available("a substring expansion", begin);
    }
    if (at("/^,@")) {
        not_available("${name" + std::string(1, source_[pos]) + "...}", begin);
    }
}

void Parser::skip_blanks() {
    const char* const data = source_.data();
    const size_t size = source_.size();
    size_t pos = pos_;
    while (pos < size) {
        const char ch = data[pos];
        if (ch == ' ' || ch == '\t') {
            ++pos;
        } else if (ch == '\\' && pos + 1 < size && data[pos + 1] == '\n') {
            record(RegionKind::Escape, {pos, pos + 2});
            pos += 2;
            continuation_end_ = pos;
        } else {
            break;
        }
    }
    pos_ = pos;
}

// The position after the line continuations at pos. POSIX removes each
// backslash-newline before it reads operators and the character after $.
size_t Parser::skip_continuations(size_t pos) const {
    // As in Bash, the text that ${name@P} expands has no continuation inside an expansion.
    // Otherwise a directory name after $ and a continuation could complete $(command).
    if (template_quotes_ != TemplateQuotes::Off) {
        return pos;
    }
    const char* const data = source_.data();
    const size_t size = source_.size();
    const size_t begin = pos;
    while (pos + 1 < size && data[pos] == '\\' && data[pos + 1] == '\n') {
        pos += 2;
    }
    if (pos == size && pos != begin) {
        continuation_end_ = pos;
    }
    return pos;
}

// The position of a ( at pos after line continuations, or npos.
size_t Parser::paren_at(size_t pos) const {
    pos = skip_continuations(pos);
    return pos < source_.size() && source_[pos] == '(' ? pos : std::string_view::npos;
}

std::string_view Parser::match_operator(size_t& end) {
    const char* const data = source_.data();
    const size_t size = source_.size();
    const auto next_pos = [&](size_t pos) {
        return pos < size && data[pos] != '\\' ? pos : skip_continuations(pos);
    };
    const auto accept_gated = [&](std::string_view op, bool allowed, size_t op_end) -> bool {
        if (allowed) {
            end = op_end;
            return true;
        }
        if (scan_ != nullptr || !rules_.diagnose_extensions) {
            return false;  // Read the shorter operator.
        }
        not_available("'" + std::string(op) + "'", pos_);
    };

    // Normalize the Zsh append and clobber operators before parsing their targets.
    const auto output_operator = [&](std::string_view op, size_t after) -> std::string_view {
        end = after;
        if (!rules_.zsh_redirections) {
            return op;
        }
        size_t next = next_pos(end);
        if (op == ">>" && next < size && data[next] == '&') {
            op = "&>>";
            end = next + 1;
            next = next_pos(end);
        }
        if (next < size && (data[next] == '!' || data[next] == '|')) {
            end = next + 1;
            if (op == ">") {
                return ">|";
            }
            if (op == ">>") {
                return ">>|";
            }
            return op == "&>>" ? "&>>|" : "&>|";
        }
        return op;
    };

    const size_t p0 = next_pos(pos_);
    if (p0 >= size) {
        return {};
    }
    switch (data[p0]) {
        case '(':
            end = p0 + 1;
            return "(";
        case ')':
            end = p0 + 1;
            return ")";
        case ';': {
            const size_t p1 = next_pos(p0 + 1);
            if (p1 < size) {
                if (data[p1] == ';') {
                    const size_t p2 = next_pos(p1 + 1);
                    if (p2 < size && data[p2] == '&' &&
                        accept_gated(";;&", rules_.case_continue_matching, p2 + 1)) {
                        return ";;&";
                    }
                    end = p1 + 1;
                    return ";;";
                }
                if (data[p1] == '&' && rules_.case_fallthrough) {
                    end = p1 + 1;
                    return ";&";
                }
            }
            end = p0 + 1;
            return ";";
        }
        case '|': {
            const size_t p1 = next_pos(p0 + 1);
            if (p1 < size) {
                if (data[p1] == '|') {
                    end = p1 + 1;
                    return "||";
                }
                if (data[p1] == '&' && accept_gated("|&", rules_.pipe_stderr, p1 + 1)) {
                    return "|&";
                }
            }
            end = p0 + 1;
            return "|";
        }
        case '<': {
            const size_t p1 = next_pos(p0 + 1);
            if (p1 < size) {
                if (data[p1] == '<') {
                    const size_t p2 = next_pos(p1 + 1);
                    if (p2 < size) {
                        if (data[p2] == '<' && accept_gated("<<<", rules_.here_string, p2 + 1)) {
                            return "<<<";
                        }
                        if (data[p2] == '-') {
                            end = p2 + 1;
                            return "<<-";
                        }
                    }
                    end = p1 + 1;
                    return "<<";
                }
                if (data[p1] == '&') {
                    end = p1 + 1;
                    return "<&";
                }
                if (data[p1] == '>') {
                    end = p1 + 1;
                    return "<>";
                }
            }
            end = p0 + 1;
            return "<";
        }
        case '>': {
            const size_t p1 = next_pos(p0 + 1);
            if (p1 < size) {
                if (data[p1] == '>') {
                    return output_operator(">>", p1 + 1);
                }
                if (data[p1] == '&') {
                    return output_operator(">&", p1 + 1);
                }
                if (data[p1] == '|') {
                    end = p1 + 1;
                    return ">|";
                }
            }
            return output_operator(">", p0 + 1);
        }
        case '&': {
            const size_t p1 = next_pos(p0 + 1);
            if (p1 < size) {
                if (data[p1] == '>' && !rules_.ampersand_ends_command) {
                    const size_t p2 = next_pos(p1 + 1);
                    if (p2 < size && data[p2] == '>' &&
                        accept_gated("&>>", rules_.redirect_output_and_error, p2 + 1)) {
                        return output_operator("&>>", p2 + 1);
                    }
                    if (accept_gated("&>", rules_.redirect_output_and_error, p1 + 1)) {
                        return output_operator("&>", p1 + 1);
                    }
                } else if (rules_.zsh_background && (data[p1] == '!' || data[p1] == '|')) {
                    end = p1 + 1;
                    return "&|";
                } else if (data[p1] == '^') {
                    const size_t p2 = next_pos(p1 + 1);
                    if (p2 < size && data[p2] == '!' &&
                        accept_gated("&^!", rules_.auto_background, p2 + 1)) {
                        return "&^!";
                    }
                    if (accept_gated("&^", rules_.auto_background, p1 + 1)) {
                        return "&^";
                    }
                } else if (data[p1] == '&') {
                    end = p1 + 1;
                    return "&&";
                }
            }
            end = p0 + 1;
            return "&";
        }
        default:
            return {};
    }
}

Parser::Token Parser::lex() {
    skip_blanks();
    if (rules_.comments && pos_ < source_.size() && source_[pos_] == '#' &&
        !(in_regex_group_ && in_double_bracket_)) {
        const size_t begin = pos_;
        const size_t newline = source_.find('\n', pos_);
        pos_ = newline == std::string_view::npos ? source_.size() : newline;
        record(RegionKind::Comment, {begin, pos_});
    }

    Token token;
    token.span = {pos_, pos_};
    if (pos_ >= source_.size()) {
        // A continued command line can add more redirections before the first body.
        if (resume_ == nullptr || continuation_end_ != pos_) {
            read_here_documents();
        }
        return token;
    }

    if (rules_.single_digit_descriptors) {
        token.fd = take_descriptor_prefix();
    }
    const char ch = source_[pos_];
    if (ch == '\n') {
        ++pos_;
        token.kind = TokenKind::Newline;
        token.span.end = pos_;
        read_here_documents();
        return token;
    }

    // The } that closes a ${ list; } substitution is a token, also when other text follows.
    // As in Bash, it closes the substitution only where a reserved word can be.
    const bool nofork_close = nofork_body_ && reserved_ok_ && !in_double_bracket_;
    if ((compact_function_brace_body_ || nofork_close) && ch == '}') {
        token.kind = TokenKind::Word;
        token.text = source_.substr(pos_, 1);
        token.literal = true;
        token.word.span = {pos_, pos_ + 1};
        WordPart part;
        part.kind = WordPartKind::Literal;
        part.span = token.word.span;
        token.word.parts.push_back(std::move(part));
        ++pos_;
        token.span.end = pos_;
        return token;
    }

    const bool process_substitution =
        (ch == '<' || ch == '>') && paren_at(pos_ + 1) != std::string_view::npos;
    if (process_substitution && !rules_.process_substitution && rules_.diagnose_extensions &&
        scan_ == nullptr) {
        not_available("process substitution", pos_);
    }
    // A tolerant POSIX scan reads <( as two operators, as the POSIX grammar does.
    const bool zsh_glob_group = ch == '(' && at_zsh_glob_group();
    const bool zsh_number = ch == '<' && rules_.pattern_syntax &&
                            rules_.pattern_syntax->number_size(source_.substr(pos_)) != 0;
    if (is_metachar(ch) && !zsh_number &&
        ((!process_substitution || !rules_.process_substitution) && !zsh_glob_group)) {
        size_t end = 0;
        const std::string_view op = match_operator(end);
        if (!op.empty()) {
            pos_ = end;
            token.kind = TokenKind::Operator;
            token.text = op;
            token.span.end = pos_;
            return token;
        }
    }

    token.kind = TokenKind::Word;
    if (discard_ast_) {
        scan_word_discard_ast(token);
        return token;
    }
    token.word = scan_word();
    token.span = token.word.span;
    // A line continuation adds no part, so "}\<newline>" is still the literal "}".
    // A continuation inside a word splits its literal, so "f\<newline>i" is "fi".
    const auto& parts = token.word.parts;
    if (!parts.empty() && std::all_of(parts.begin(), parts.end(), [](const WordPart& part) {
            return part.kind == WordPartKind::Literal;
        })) {
        token.literal = true;
        const Span first = parts.front().span;
        token.text = source_.substr(first.begin, first.end - first.begin);
        if (parts.size() > 1) {
            std::string& joined = joined_words_.emplace_back();
            for (const WordPart& part : parts) {
                joined.append(source_.substr(part.span.begin, part.span.end - part.span.begin));
            }
            token.text = joined;
        }
    }
    return token;
}

void Parser::append_literal(Word& word, size_t begin, size_t end) {
    if (!word.parts.empty() && word.parts.back().kind == WordPartKind::Literal &&
        word.parts.back().span.end == begin) {
        word.parts.back().span.end = end;
        return;
    }
    WordPart part;
    part.span = {begin, end};
    word.parts.push_back(std::move(part));
}

Word Parser::here_document_word(bool prompt_template) {
    const TemplateQuotesScope quotes(*this,
                                     prompt_template ? TemplateQuotes::Outer : TemplateQuotes::Off);
    Word word;
    word.span = {pos_, source_.size()};
    while (pos_ < source_.size()) {
        const size_t begin = pos_;
        const char ch = source_[pos_];
        if (ch == '$') {
            if (auto part = scan_dollar(true)) {
                word.parts.push_back(std::move(*part));
                continue;
            }
        } else if (ch == '`') {
            word.parts.push_back(scan_backquote(!prompt_template));
            continue;
        } else if (ch == '\\' && pos_ + 1 < source_.size() &&
                   std::string_view("$`\\").find(source_[pos_ + 1]) != std::string_view::npos) {
            WordPart escape;
            escape.kind = WordPartKind::Escape;
            pos_ += 2;
            escape.span = {begin, pos_};
            word.parts.push_back(std::move(escape));
            continue;
        }
        pos_ = std::min(source_.find_first_of("$`\\", begin + 1), source_.size());
        append_literal(word, begin, pos_);
    }
    finish_word(word);
    return word;
}

std::vector<Word> Parser::word_list(std::string_view delimiters) {
    join_names_ = false;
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

// Skip the expansion at BEGIN, a $( ), ${ } or ` ` group. Return BEGIN if there is no closed group.
size_t Parser::skip_expansion_group(size_t begin) const {
    const char first = source_[begin];
    const char open = begin + 1 < source_.size() ? source_[begin + 1] : '\0';
    if (first != '`' && (first != '$' || (open != '(' && open != '{'))) {
        return begin;
    }
    const char close = first == '`' ? '`' : open == '(' ? ')' : '}';
    size_t depth = 1;
    char quote = '\0';
    for (size_t i = begin + (first == '`' ? 1 : 2); i < source_.size(); ++i) {
        const char ch = source_[i];
        if (ch == '\\' && quote != '\'') {
            ++i;
        } else if (quote != '\0') {
            quote = ch == quote ? '\0' : quote;
        } else if (ch == close) {
            if (--depth == 0) {
                return i + 1;
            }
        } else if (ch == '\'' || ch == '"') {
            quote = ch;
        } else if (first == '$' && ch == open) {
            ++depth;
        }
    }
    return begin;
}

std::optional<size_t> Parser::find_subscript_close(size_t open_bracket, bool array_element) const {
    if (open_bracket >= source_.size() || source_[open_bracket] != '[') {
        return std::nullopt;
    }
    int depth = 0;
    char quote = '\0';
    size_t i = open_bracket;
    while (i < source_.size()) {
        const char ch = source_[i];
        if (quote != '\'' && (ch == '$' || ch == '`')) {
            const size_t end = skip_expansion_group(i);
            i = end == i ? i + 1 : end;
            continue;
        }
        if (ch == '\\' && quote != '\'' && i + 1 < source_.size()) {
            i += 2;
            continue;
        }
        if (quote != '\0') {
            if (ch == quote) {
                quote = '\0';
            }
            ++i;
            continue;
        }
        if (ch == '\'' || ch == '"') {
            quote = ch;
            ++i;
            continue;
        }
        if (!array_element &&
            (ch == '\n' || (rules_.zsh_assignments && (ch == ' ' || ch == '\t')))) {
            return std::nullopt;
        }
        if (ch == '[') {
            ++depth;
        } else if (ch == ']') {
            --depth;
            if (depth == 0) {
                if (array_element) {
                    return i;
                }
                if (i + 1 < source_.size() &&
                    (source_[i + 1] == '=' ||
                     (source_[i + 1] == '+' && i + 2 < source_.size() && source_[i + 2] == '='))) {
                    return i;
                }
                return std::nullopt;
            }
        }
        ++i;
    }
    return std::nullopt;
}

// Only an unmatched closing brace ends a Zsh group. Keep a{b,c} in one word.
size_t Parser::compact_literal_end(size_t begin, size_t& braces) const {
    size_t pos = begin;
    while (pos < source_.size() && !is_word_special(source_[pos])) {
        if (source_[pos] == '}') {
            if (braces == 0) {
                break;
            }
            --braces;
        } else if (source_[pos] == '{' && rules_.zsh_groups) {
            ++braces;
        }
        ++pos;
    }
    return pos;
}

Word Parser::scan_word() {
    Word word;
    size_t braces = 0;
    word.span.begin = pos_;
    size_t subscript_close = std::string_view::npos;
    if (std::exchange(array_element_, false)) {
        subscript_close = find_subscript_close(pos_, true).value_or(std::string_view::npos);
    }
    while (pos_ < source_.size()) {
        if (subscript_close != std::string_view::npos && pos_ > subscript_close) {
            subscript_close = std::string_view::npos;
        }
        const char ch = source_[pos_];
        if (subscript_close == std::string_view::npos && compact_function_brace_body_ && !braces &&
            ch == '}') {
            break;
        }
        if (subscript_close == std::string_view::npos && is_metachar(ch)) {
            if (ch == '<' && rules_.pattern_syntax) {
                if (const auto size = rules_.pattern_syntax->number_size(source_.substr(pos_))) {
                    append_literal(word, pos_, pos_ + size);
                    pos_ += size;
                    continue;
                }
            }
            if (ch == '<' || ch == '>') {
                const size_t paren = paren_at(pos_ + 1);
                if (paren != std::string_view::npos && rules_.process_substitution) {
                    word.parts.push_back(
                        scan_nested_list(pos_, paren + 1, WordPartKind::ProcessSubstitution));
                    continue;
                }
                break;
            }
            if (ch != '(') {
                break;
            }
            const bool after_literal = !word.parts.empty() &&
                                       word.parts.back().kind == WordPartKind::Literal &&
                                       word.parts.back().span.end == pos_;
            const bool test_negated_group = in_double_bracket_ && !expect_test_pattern_ &&
                                            !rules_.condition_extended_glob &&
                                            word.span.begin + 1 == pos_ && source_[pos_ - 1] == '!';
            if (at_zsh_qualifier(word.span.begin) ||
                (!test_negated_group && (rules_.extended_glob || expect_test_pattern_) &&
                 after_literal &&
                 std::string_view("?*+@!").find(source_[pos_ - 1]) != std::string_view::npos)) {
                word.parts.push_back(scan_extended_glob(pos_));
                continue;
            }
            if (!word.parts.empty() && word.parts.back().kind == WordPartKind::Literal &&
                (rules_.zsh_assignments || std::all_of(word.parts.begin(), word.parts.end(),
                                                       [](const WordPart& part) {
                                                           return part.kind ==
                                                                  WordPartKind::Literal;
                                                       })) &&
                after_assignment_operator(word.span.begin, word.parts.back().span.end)) {
                if (!rules_.array_assignment) {
                    if (scan_ != nullptr || !rules_.diagnose_extensions) {
                        break;  // The next token is the opening parenthesis.
                    }
                    not_available("array assignment", word.span.begin);
                }
                word.parts.push_back(scan_array_literal(pos_));
                continue;
            }
            if (at_zsh_glob_group()) {
                word.parts.push_back(scan_extended_glob(pos_));
                continue;
            }
            break;
        }
        if (subscript_close == std::string_view::npos && allow_assignment_subscript_spaces_ &&
            rules_.array_assignment && !in_double_bracket_ && ch == '[' && word.parts.size() == 1 &&
            word.parts.front().kind == WordPartKind::Literal &&
            word.parts.front().span.begin == word.span.begin &&
            word.parts.front().span.end == pos_ &&
            is_valid_identifier(source_.substr(word.span.begin, pos_ - word.span.begin))) {
            if (const auto close = find_subscript_close(pos_, false)) {
                subscript_close = *close;
            }
        }
        switch (ch) {
            case '\\':
                record(RegionKind::Escape, {pos_, std::min(pos_ + 2, source_.size())},
                       pos_ + 1 < source_.size());
                if (pos_ + 1 < source_.size() && source_[pos_ + 1] == '\n') {
                    pos_ += 2;
                    continuation_end_ = pos_;
                } else {
                    WordPart part;
                    part.kind = WordPartKind::Escape;
                    part.span = {pos_, std::min(pos_ + 2, source_.size())};
                    pos_ = part.span.end;
                    word.parts.push_back(std::move(part));
                }
                break;
            case '\'':
                word.parts.push_back(scan_single_quoted(pos_, WordPartKind::SingleQuoted));
                break;
            case '"':
                word.parts.push_back(scan_double_quoted());
                break;
            case '`':
                if (literal_delimiter_) {
                    append_literal(word, pos_, pos_ + 1);
                    ++pos_;
                    break;
                }
                word.parts.push_back(scan_backquote(false));
                break;
            case '$': {
                const size_t begin = pos_;
                if (auto part = scan_dollar(false)) {
                    word.parts.push_back(std::move(*part));
                } else {
                    ++pos_;
                    append_literal(word, begin, pos_);
                }
                break;
            }
            default: {
                const char* const data = source_.data();
                const size_t size = source_.size();
                const size_t begin = pos_;
                size_t pos = begin + 1;
                if (subscript_close != std::string_view::npos) {
                    const size_t limit = std::min(size, subscript_close + 1);
                    while (pos < limit && data[pos] != '\\' && data[pos] != '\'' &&
                           data[pos] != '"' && data[pos] != '`' && data[pos] != '$') {
                        ++pos;
                    }
                } else if (compact_function_brace_body_) {
                    pos = compact_literal_end(begin, braces);
                } else {
                    while (pos < size && !is_word_special(data[pos])) {
                        if (allow_assignment_subscript_spaces_ && rules_.array_assignment &&
                            !in_double_bracket_ && data[pos] == '[' && word.parts.empty() &&
                            is_valid_identifier(source_.substr(begin, pos - begin))) {
                            break;
                        }
                        ++pos;
                    }
                }
                pos_ = pos;
                append_literal(word, begin, pos);
                break;
            }
        }
    }
    word.span.end = pos_;
    finish_word(word);
    return word;
}

// True if the word from begin to pos_ is name= or name+=. Its last literal ends at literal_end.
// As in Bash, a line continuation can split the name, the operator, and the value.
bool Parser::after_assignment_operator(size_t begin, size_t literal_end) const {
    const bool join = !rules_.zsh_assignments;
    if (in_double_bracket_ || (join ? skip_continuations(literal_end) : literal_end) != pos_) {
        return false;
    }
    std::string_view text = source_.substr(begin, literal_end - begin);
    std::string joined;
    if (join && text.find("\\\n") != std::string_view::npos) {
        for (size_t i = skip_continuations(begin); i < literal_end; i = skip_continuations(i + 1)) {
            joined += source_[i];
        }
        text = joined;
    }
    const auto equals = assignment_equals(text, true, rules_.zsh_assignments);
    return equals && *equals + 1 == text.size();
}

bool Parser::at_zsh_glob_group() const {
    if (!rules_.pattern_syntax) {
        return false;
    }
    if (in_double_bracket_ && expect_test_pattern_) {
        return true;
    }
    if (!allow_zsh_glob_word_) {
        return false;
    }
    // An empty pair ends the list of names in a function definition.
    const auto next = source_.find_first_not_of(" \t", pos_ + 1);
    return next == std::string_view::npos || source_[next] != ')';
}

bool Parser::at_zsh_qualifier(size_t begin) const {
    if (!rules_.pattern_syntax || in_double_bracket_ || begin == pos_) {
        return false;
    }
    const auto prefix = source_.substr(begin, pos_ - begin);
    if (prefix.back() == '=' && assignment_equals(prefix, true, true) == prefix.size() - 1) {
        return false;
    }
    const auto close = source_.find(')', pos_ + 1);
    return close != std::string_view::npos &&
           rules_.pattern_syntax->qualifiers(source_.substr(pos_, close + 1 - pos_));
}

void Parser::scan_word_discard_ast(Token& token) {
    const size_t word_begin = pos_;
    size_t braces = 0;
    bool all_literal = true;
    size_t literal_count = 0;
    Span first_literal{0, 0};
    Span last_literal{0, 0};
    std::string* joined_literal = nullptr;
    const auto note_literal = [&](size_t begin, size_t end) {
        if (literal_count > 0 && last_literal.end == begin) {
            last_literal.end = end;
            if (literal_count == 1) {
                first_literal.end = end;
            } else if (joined_literal != nullptr) {
                joined_literal->append(source_.data() + begin, end - begin);
            }
            return;
        }
        ++literal_count;
        last_literal = {begin, end};
        if (literal_count == 1) {
            first_literal = last_literal;
        } else if (all_literal) {
            if (joined_literal == nullptr) {
                joined_literal = &joined_words_.emplace_back();
                joined_literal->append(source_.data() + first_literal.begin,
                                       first_literal.end - first_literal.begin);
            }
            joined_literal->append(source_.data() + begin, end - begin);
        }
    };
    const char* const data = source_.data();
    const size_t size = source_.size();
    while (pos_ < size) {
        const char ch = data[pos_];
        if (compact_function_brace_body_ && !braces && ch == '}') {
            break;
        }
        if (is_metachar(ch)) {
            if (ch == '<' && rules_.pattern_syntax) {
                if (const auto length = rules_.pattern_syntax->number_size(source_.substr(pos_))) {
                    note_literal(pos_, pos_ + length);
                    pos_ += length;
                    continue;
                }
            }
            if (ch == '<' || ch == '>') {
                const size_t paren = paren_at(pos_ + 1);
                if (paren != std::string_view::npos && rules_.process_substitution) {
                    all_literal = false;
                    (void)scan_nested_list(pos_, paren + 1, WordPartKind::ProcessSubstitution);
                    continue;
                }
                break;
            }
            if (ch != '(') {
                break;
            }
            const bool after_literal = literal_count > 0 && last_literal.end == pos_;
            const bool test_negated_group = in_double_bracket_ && !expect_test_pattern_ &&
                                            !rules_.condition_extended_glob &&
                                            word_begin + 1 == pos_ && data[pos_ - 1] == '!';
            if (at_zsh_qualifier(word_begin) ||
                (!test_negated_group && (rules_.extended_glob || expect_test_pattern_) &&
                 after_literal &&
                 std::string_view("?*+@!").find(data[pos_ - 1]) != std::string_view::npos)) {
                all_literal = false;
                (void)scan_extended_glob(pos_);
                continue;
            }
            if (literal_count > 0 && (all_literal || rules_.zsh_assignments) &&
                after_assignment_operator(word_begin, last_literal.end)) {
                if (!rules_.array_assignment) {
                    break;  // A tolerant POSIX scan ends the word before (.
                }
                all_literal = false;
                (void)scan_array_literal(pos_);
                continue;
            }
            break;
        }
        switch (ch) {
            case '\\':
                record(RegionKind::Escape, {pos_, std::min(pos_ + 2, size)}, pos_ + 1 < size);
                if (pos_ + 1 < size && data[pos_ + 1] == '\n') {
                    pos_ += 2;
                    continuation_end_ = pos_;
                } else {
                    all_literal = false;
                    pos_ = std::min(pos_ + 2, size);
                }
                break;
            case '\'':
                all_literal = false;
                (void)scan_single_quoted(pos_, WordPartKind::SingleQuoted);
                break;
            case '"':
                all_literal = false;
                (void)scan_double_quoted();
                break;
            case '`':
                all_literal = false;
                (void)scan_backquote(false);
                break;
            case '$': {
                const size_t begin = pos_;
                if (scan_dollar(false).has_value()) {
                    all_literal = false;
                } else {
                    ++pos_;
                    note_literal(begin, pos_);
                }
                break;
            }
            default: {
                const size_t begin = pos_;
                size_t pos = begin + 1;
                if (compact_function_brace_body_) {
                    pos = compact_literal_end(begin, braces);
                } else {
                    while (pos < size && !is_word_special(data[pos])) {
                        ++pos;
                    }
                }
                pos_ = pos;
                note_literal(begin, pos);
                break;
            }
        }
    }
    token.span = {word_begin, pos_};
    token.word.span = token.span;
    if (all_literal && literal_count > 0) {
        token.literal = true;
        token.text =
            joined_literal != nullptr
                ? std::string_view(*joined_literal)
                : source_.substr(first_literal.begin, first_literal.end - first_literal.begin);
    }
}

WordPart Parser::scan_single_quoted(size_t begin, WordPartKind kind) {
    ++pos_;
    if (kind == WordPartKind::DollarSingleQuoted) {
        while (pos_ < source_.size() && source_[pos_] != '\'') {
            if (source_[pos_] != '\\') {
                ++pos_;
            } else {
                // Where \c takes the next character, \c\\ is one control-backslash.
                const std::string_view escape = source_.substr(pos_, 4);
                const bool control =
                    rules_.control_escape_takes_quote && escape.size() > 2 && escape[1] == 'c';
                pos_ += !control ? 2 : escape == "\\c\\\\" ? 4 : 3;
            }
        }
    } else {
        pos_ = std::min(source_.find('\'', pos_), source_.size());
    }
    const bool closed = pos_ < source_.size() || !unterminated("unterminated single quote", begin);
    pos_ = std::min(pos_ + 1, source_.size());
    WordPart part;
    part.kind = kind;
    part.span = {begin, pos_};
    record(kind == WordPartKind::SingleQuoted ? RegionKind::SingleQuoted
                                              : RegionKind::DollarSingleQuoted,
           part.span, closed);
    return part;
}

WordPart Parser::scan_double_quoted() {
    WordPart part;
    auto& parts = std::get<WordPart::Parts>(part.payload);
    part.kind = WordPartKind::DoubleQuoted;
    part.span.begin = pos_;
    ++pos_;
    const bool opens_quotes = template_quotes_ != TemplateQuotes::Outer;
    const TemplateQuotesScope quotes(*this, template_quotes_ == TemplateQuotes::Off
                                                ? TemplateQuotes::Off
                                                : TemplateQuotes::Outer);
    bool closed = true;
    for (;;) {
        pos_ = std::min(source_.find_first_of("\"\\$`", pos_), source_.size());
        if (pos_ >= source_.size()) {
            closed = !unterminated("unterminated double quote", part.span.begin);
            break;
        }
        const char ch = source_[pos_];
        if (ch == '"') {
            ++pos_;
            break;
        }
        if (ch == '\\') {
            // Inside double quotes, a backslash quotes only these characters.
            if (pos_ + 1 >= source_.size() ||
                std::string_view("$`\"\\\n").find(source_[pos_ + 1]) != std::string_view::npos) {
                record(RegionKind::Escape, {pos_, std::min(pos_ + 2, source_.size())},
                       pos_ + 1 < source_.size());
            }
            pos_ = std::min(pos_ + 2, source_.size());
        } else if (ch == '`' && !literal_delimiter_) {
            auto bq = scan_backquote(opens_quotes);
            if (!discard_ast_) {
                parts.push_back(std::move(bq));
            }
        } else if (auto expansion = scan_dollar(true)) {
            if (!discard_ast_) {
                parts.push_back(std::move(*expansion));
            }
        } else {
            ++pos_;
        }
    }
    part.span.end = pos_;
    record(RegionKind::DoubleQuoted, part.span, closed);
    return part;
}

namespace {

// True when the parentheses of text balance, outside quotes and escapes.
bool raw_parentheses_balance(std::string_view text) {
    long depth = 0;
    char quote = '\0';
    for (size_t i = 0; i < text.size(); ++i) {
        const char ch = text[i];
        if (ch == '\\' && quote != '\'') {
            ++i;
        } else if (quote != '\0') {
            quote = ch == quote ? '\0' : quote;
        } else if (ch == '\'' || ch == '"') {
            quote = ch;
        } else if (ch == '(') {
            ++depth;
        } else if (ch == ')' && --depth < 0) {
            return false;
        }
    }
    return depth == 0;
}

}  // namespace

std::optional<WordPart> Parser::scan_dollar(bool in_double_quotes) {
    if (literal_delimiter_) {
        return std::nullopt;
    }
    const size_t begin = pos_;
    const size_t after = skip_continuations(pos_ + 1);
    if (after >= source_.size()) {
        return std::nullopt;
    }
    const char ch = source_[after];
    WordPart part;

    if (ch == '(') {
        const size_t second = skip_continuations(after + 1);
        if (second < source_.size() && source_[second] == '(') {
            const DepthGuard guard = enter(begin);
            const bool closed =
                try_arithmetic(begin, second + 1, false, &std::get<WordPart::Parts>(part.payload));
            if (closed || !rules_.arithmetic_fallback) {
                if (!closed) {
                    unterminated("unterminated arithmetic expansion: missing '))'", begin);
                }
                part.kind = WordPartKind::Arithmetic;
                part.span = {begin, pos_};
                record(RegionKind::Arithmetic, part.span, closed);
                return part;
            }

            // Not arithmetic: read $( ( ... ) ... ) again as a command substitution.
            WordPart substitution =
                scan_nested_list(begin, after + 1, WordPartKind::CommandSubstitution);
            // bash 5.3 counts the parentheses of such text raw, also in a here-document
            // body. When they do not balance, it reaches the end of the file.
            if (scan_ == nullptr && !raw_parentheses_balance(source_.substr(after, pos_ - after))) {
                throw FatalSyntaxError("unexpected end of file (expected ')')", begin);
            }
            return substitution;
        }
        return scan_nested_list(begin, after + 1, WordPartKind::CommandSubstitution);
    }
    if (ch == '[' && rules_.bracket_arithmetic) {
        // $[expression] is an old form of $((expression)).
        const DepthGuard guard = enter(begin);
        pos_ = after + 1;
        size_t depth = 1;
        while (pos_ < source_.size() && depth != 0) {
            if (source_[pos_] == '[' || source_[pos_] == ']') {
                depth += source_[pos_++] == '[' ? 1 : -1;
            } else {
                const TemplateQuotesScope quotes(
                    *this, source_[pos_] == '"' ? operand_quotes() : template_quotes_);
                scan_nested_construct(std::get<WordPart::Parts>(part.payload), false);
            }
        }
        const bool closed =
            depth == 0 || !unterminated("unterminated arithmetic expansion: missing ']'", begin);
        part.kind = WordPartKind::Arithmetic;
        part.span = {begin, pos_};
        record(RegionKind::Arithmetic, part.span, closed);
        return part;
    }
    if (ch == '{') {
        const size_t body_start = skip_continuations(after + 1);
        if (!rules_.posix && body_start < source_.size()) {
            const char lead = source_[body_start];
            if (lead == ' ' || lead == '\t' || lead == '\n' || lead == '|') {
                return scan_nofork_substitution(begin, body_start + 1, lead == '|');
            }
        }
        const DepthGuard guard = enter(begin);
        return scan_braced_parameter(begin, after + 1, in_double_quotes);
    }
    if (ch == '"' && !in_double_quotes && !rules_.posix) {
        pos_ = after;
        return scan_double_quoted();
    }
    if (ch == '\'' && !in_double_quotes && rules_.dollar_single_quotes) {
        pos_ = after;
        return scan_single_quoted(begin, WordPartKind::DollarSingleQuoted);
    }
    size_t name = after;
    if (rules_.parameter_syntax) {
        name += rules_.parameter_syntax->prefix(source_.substr(after)).size;
        if (name + 1 < source_.size() && (source_[name] == '#' || source_[name] == '+') &&
            (is_valid_identifier_char(source_[name + 1]) ||
             (source_[name] == '#' &&
              std::string_view("@*?-").find(source_[name + 1]) != std::string_view::npos))) {
            ++name;
        }
    }
    if (name >= source_.size()) {
        return std::nullopt;
    }
    const bool named = is_valid_identifier_start(source_[name]);
    const bool digit = is_digit(source_[name]);
    if (!named && !digit &&
        std::string_view("@*#?-$!").find(source_[name]) == std::string_view::npos) {
        return std::nullopt;
    }
    pos_ = name + 1;
    // A bare positional number in Zsh includes every digit. Its subscript needs braces.
    if (named || (digit && rules_.parameter_syntax)) {
        const auto name_char = digit ? is_digit : is_valid_identifier_char;
        // A continuation belongs to the name only if another character of the name follows.
        const auto after_name = [this] { return join_names_ ? skip_continuations(pos_) : pos_; };
        for (size_t next = after_name(); next < source_.size() && name_char(source_[next]);
             next = after_name()) {
            pos_ = next + 1;
        }
    }
    if (rules_.parameter_syntax) {
        if (!digit && pos_ < source_.size() && source_[pos_] == '[') {
            if (const auto close = find_subscript_close(pos_, true)) {
                auto& parts = std::get<WordPart::Parts>(part.payload);
                ++pos_;
                while (pos_ < *close) {
                    scan_nested_construct(parts, true);
                }
                pos_ = *close + 1;
            }
        }
        while (pos_ + 1 < source_.size() && source_[pos_] == ':') {
            const auto modifier = rules_.parameter_syntax->modifier(source_.substr(pos_));
            if (!modifier.length) {
                break;
            }
            pos_ += modifier.length;
            if (modifier.operation != 's' || pos_ == source_.size() || source_[pos_] == '"') {
                continue;
            }
            const auto delimiter = source_[pos_++];
            int remaining = 2;
            while (pos_ < source_.size() && remaining) {
                const auto c = source_[pos_];
                if (c == delimiter) {
                    --remaining;
                } else if (c == '\\' && pos_ + 1 < source_.size()) {
                    ++pos_;
                } else if ((in_double_quotes && c == '"') ||
                           (!in_double_quotes && (is_metachar(c) || c == '\'' || c == '"'))) {
                    break;
                }
                ++pos_;
            }
        }
    }
    part.kind = WordPartKind::Parameter;
    part.span = {begin, pos_};
    record(RegionKind::Parameter, part.span);
    return part;
}

void Parser::scan_nested_construct(std::vector<WordPart>& parts, bool in_double_quotes) {
    const char ch = source_[pos_];
    if (ch == '\\') {
        record(RegionKind::Escape, {pos_, std::min(pos_ + 2, source_.size())},
               pos_ + 1 < source_.size());
        pos_ = std::min(pos_ + 2, source_.size());
    } else if (ch == '\'' && !in_double_quotes) {
        auto sq = scan_single_quoted(pos_, WordPartKind::SingleQuoted);
        if (!discard_ast_) {
            parts.push_back(std::move(sq));
        }
    } else if (ch == '"') {
        auto dq = scan_double_quoted();
        if (!discard_ast_) {
            parts.push_back(std::move(dq));
        }
    } else if (ch == '`') {
        auto bq = scan_backquote(in_double_quotes && template_quotes_ == TemplateQuotes::Off);
        if (!discard_ast_) {
            parts.push_back(std::move(bq));
        }
    } else if (ch == '$') {
        if (auto part = scan_dollar(in_double_quotes)) {
            if (!discard_ast_) {
                parts.push_back(std::move(*part));
            }
        } else {
            ++pos_;
        }
    } else {
        ++pos_;
    }
}

WordPart Parser::scan_braced_parameter(size_t begin, size_t body, bool in_double_quotes) {
    WordPart part;
    auto& parts = std::get<WordPart::Parts>(part.payload);
    part.kind = WordPartKind::Parameter;
    pos_ = body;
    size_t op = skip_continuations(body);
    if (rules_.parameter_syntax) {
        auto rest = source_.substr(op);
        if (!rules_.parameter_syntax->flags(rest, nullptr).empty()) {
            pos_ = op = source_.size() - rest.size();
        }
        op += rules_.parameter_syntax->prefix(rest).size;
        if (op + 1 < source_.size() && source_[op] == '#' &&
            (is_valid_identifier_char(source_[op + 1]) ||
             std::string_view("@*?-").find(source_[op + 1]) != std::string_view::npos)) {
            ++op;
        }
    }
    const auto reject_continuation = [&](size_t pos) {
        if (template_quotes_ != TemplateQuotes::Off && source_.substr(pos, 2) == "\\\n") {
            fail("bad substitution", begin);
        }
    };
    reject_continuation(op);
    // In a template, find the operation after the name of ${!name} and ${#name}.
    if (template_quotes_ != TemplateQuotes::Off && op + 1 < source_.size() &&
        (source_[op] == '!' || source_[op] == '#') && is_valid_identifier_char(source_[op + 1])) {
        ++op;
    }
    if (op < source_.size() && is_valid_identifier_char(source_[op])) {
        const auto name_char = is_digit(source_[op]) ? is_digit : is_valid_identifier_char;
        while (op < source_.size() && name_char(source_[op])) {
            op = skip_continuations(op + 1);
        }
    } else {
        op = skip_continuations(op + 1);
    }
    const size_t width =
        rules_.word_ending_operator && op < source_.size()
            ? rules_.word_ending_operator(source_.substr(body, op - body), source_.substr(op))
            : 0;
    if (width) {
        pos_ = op + width;
    }
    if (!rules_.bash_parameter_operators && rules_.diagnose_extensions && scan_ == nullptr) {
        check_posix_parameter(begin, body);
    }
    size_t subscript_depth = 0;
    bool pattern = false;
    bool replacement = false;
    bool slice = false;
    bool closed = true;
    for (;;) {
        if (pos_ >= source_.size()) {
            closed = !unterminated("unterminated parameter expansion: missing '}'", begin);
            break;
        }
        const char ch = source_[pos_];
        if (ch == '}') {
            ++pos_;
            break;
        }
        if (ch == '[' && (pos_ == op || subscript_depth != 0)) {
            ++subscript_depth;
        } else if (ch == ']' && subscript_depth != 0 && --subscript_depth == 0) {
            op = skip_continuations(pos_ + 1);
        } else if (pos_ == op) {
            reject_continuation(pos_);
            // The next characters select the operation of ${name:-word} and ${name@Q}.
            const size_t selector = ch == ':' ? 3 : 1;
            if (ch == '@' || (pos_ + selector < source_.size() && ch == ':' &&
                              std::string_view("-=?+").find(source_[pos_ + selector]) !=
                                  std::string_view::npos)) {
                reject_continuation(pos_ + 1);
                reject_continuation(std::min(pos_ + 2, source_.size()));
            }
            if (scan_ == nullptr && source_[body] != '(' && rules_.check_zsh_substitutions &&
                std::string_view("^,~@").find(ch) != std::string_view::npos) {
                fail("bad substitution", begin);
            }
            pattern = ch == '#' || ch == '%' ||
                      (rules_.bash_parameter_operators &&
                       std::string_view("/^,~").find(ch) != std::string_view::npos);
            slice = ch == ':' && std::string_view("-=?+").find(source_.substr(
                                     skip_continuations(pos_ + 1), 1)) == std::string_view::npos;
        } else if (pattern && source_[op] == '/' && ch == '/' &&
                   pos_ > op + (source_[op + 1] == '/' ? 2 : 1)) {
            // The replacement has its own quotes, as the pattern has.
            pattern = false;
            replacement = true;
        }
        const bool quoted_value =
            in_double_quotes && !pattern && !replacement && subscript_depth == 0;
        const bool quotes_literal = quoted_value && !rules_.quotes_in_double_quoted_parameter;
        if (ch == '\'' && quoted_value && !quotes_literal) {
            const size_t opening = pos_++;
            while (pos_ < source_.size() && source_[pos_] != '\'') {
                if (source_[pos_] == '$' || source_[pos_] == '`' || source_[pos_] == '\\') {
                    scan_nested_construct(parts, true);
                } else {
                    ++pos_;
                }
            }
            const bool matched =
                pos_ < source_.size() || !unterminated("unterminated single quote", opening);
            pos_ = std::min(pos_ + 1, source_.size());
            record(RegionKind::SingleQuoted, {opening, pos_}, matched);
        } else if (ch == '\'' && !quotes_literal) {
            auto sq = scan_single_quoted(pos_, WordPartKind::SingleQuoted);
            if (!discard_ast_) {
                parts.push_back(std::move(sq));
            }
        } else if (ch == '\'') {
            ++pos_;
        } else {
            const bool opens_quotes = pattern || replacement || slice || subscript_depth != 0;
            const TemplateQuotesScope quotes(*this,
                                             opens_quotes ? operand_quotes() : template_quotes_);
            scan_nested_construct(parts, quoted_value);
        }
    }
    part.span = {begin, pos_};
    if (width && closed && !discard_ast_) {
        part.payload =
            WordPart::TerminalParameter{{body, op}, {op + width, pos_ - 1}, std::move(parts)};
    }
    record(RegionKind::Parameter, part.span, closed);
    return part;
}

// Read the text after (( as arithmetic if it ends with )). Remember a failure:
// an enclosing attempt that fails reads the same text again, and without the
// record each nested level would double the time.
bool Parser::try_arithmetic(size_t begin, size_t body, bool command, std::vector<WordPart>* parts) {
    if (!command && !rules_.arithmetic_fallback) {
        pos_ = body;
        return scan_arithmetic(parts, true);
    }
    if (not_arithmetic_.count(begin) != 0) {
        return false;
    }
    const size_t pending = pending_here_documents_.size();
    const size_t regions = scan_ != nullptr ? scan_->regions.size() : 0;
    const bool in_double_bracket = in_double_bracket_;
    const bool in_regex_group = in_regex_group_;
    pos_ = body;
    try {
        if (scan_arithmetic(parts, !command)) {
            return true;
        }
    } catch (const SyntaxError&) {
        // Arithmetic has no comments or here-documents, so a quote in one of
        // them can end the attempt with an error. Retry a (( command as nested subshells.
        // Reject an invalid $(( substitution.
        if (!command) {
            throw;
        }
        peeked_.reset();
        in_double_bracket_ = in_double_bracket;
        in_regex_group_ = in_regex_group;
    }
    not_arithmetic_.insert(begin);
    if (scan_ != nullptr) {
        scan_->regions.resize(regions);
    }
    // Remove the here-documents that start inside the attempt. A substitution
    // restores the enclosing list even when it throws, so none is missing.
    pending_here_documents_.truncate(pending);
    return false;
}

bool Parser::scan_arithmetic(std::vector<WordPart>* parts, bool substitution) {
    const bool can_retry = !substitution || rules_.arithmetic_fallback;
    size_t parens = 0;
    std::vector<WordPart> ignored;
    while (pos_ < source_.size()) {
        const char ch = source_[pos_];

        if (ch == ';' && substitution && can_retry && rules_.arithmetic_subshell_with_separator) {
            return false;
        }
        if (ch == '(') {
            ++parens;
            ++pos_;
        } else if (ch == ')') {
            if (parens == 0) {
                const size_t second = skip_continuations(pos_ + 1);
                if (second < source_.size() && source_[second] == ')') {
                    pos_ = second + 1;
                    return true;
                }
                // Without a fallback, a single ')' belongs to the expression until a later '))'.
                if (can_retry) {
                    return false;
                }
            } else {
                --parens;
            }
            ++pos_;
        } else if (rules_.literal_arithmetic_quotes && (ch == '"' || ch == '\'')) {
            ++pos_;
        } else {
            const TemplateQuotesScope quotes(*this,
                                             ch == '"' ? operand_quotes() : template_quotes_);
            scan_nested_construct(parts ? *parts : ignored, rules_.literal_arithmetic_quotes);
        }
    }
    return false;
}

WordPart Parser::scan_backquote(bool in_double_quotes) {
    const size_t begin = pos_;
    ++pos_;
    std::string text;
    bool closed = true;
    for (;;) {
        if (pos_ >= source_.size()) {
            closed = !unterminated("unterminated backquote", begin);
            break;
        }
        const char ch = source_[pos_];
        if (ch == '`') {
            ++pos_;
            break;
        }
        if (ch == '\\' && pos_ + 1 < source_.size()) {
            const char escaped = source_[pos_ + 1];
            if (escaped == '\n') {
                pos_ += 2;
                continue;
            }
            if (escaped == '\\' || escaped == '`' || escaped == '$' ||
                (in_double_quotes && escaped == '"')) {
                text += escaped;
                pos_ += 2;
                continue;
            }
        }
        text += ch;
        ++pos_;
    }

    WordPart part;
    part.kind = WordPartKind::Backquote;
    part.span = {begin, pos_};
    record(RegionKind::Backquote, part.span, closed);
    try {
        if (scan_ != nullptr) {
            // Read the source text of the body, so that its quotes and escapes are
            // regions too.
            // Its offsets are source offsets after the backquote. An escaped
            // backquote inside it reads as an escape, not as a nested substitution.
            auto found = backquote_regions_.find(begin);
            if (found == backquote_regions_.end()) {
                const size_t body = begin + 1;
                WordScan nested;
                Parser inner(source_.substr(body, (closed ? pos_ - 1 : pos_) - body), rules_, {},
                             depth_ + 1);
                inner.scan_ = &nested;
                inner.scan_tokens(nullptr, false);
                std::vector<Region> regions;
                for (Region region : nested.regions) {
                    // An unclosed region would reach past the closing backquote.
                    if (region.closed || !closed) {
                        region.span = {region.span.begin + body, region.span.end + body};
                        regions.push_back(region);
                    }
                }
                found = backquote_regions_.emplace(begin, std::move(regions)).first;
            }
            scan_->regions.insert(scan_->regions.end(), found->second.begin(), found->second.end());
            return part;
        }
        auto body = std::make_shared<List>();
        body->span = {0, text.size()};
        Parser inner(text, rules_, interrupted_, depth_ + 1);
        if (rules_.backquote_command_list) {
            *body = inner.parse_list(false);
        } else {
            while (auto command = inner.next_complete_command()) {
                append_items(*body, std::move(*command));
            }
        }
        part.payload = WordPart::Substitution{std::move(body), std::move(text), 0,
                                              false,           false,           in_double_quotes};
    } catch (const SyntaxError& error) {
        fail(std::string(error.what()) + " in backquote substitution", begin,
             std::make_shared<SubstitutionError>(SubstitutionError{std::move(text), error}));
    }
    return part;
}

WordPart Parser::scan_nested_list(size_t begin, size_t body_begin, WordPartKind kind) {
    const DepthGuard guard = enter(begin);
    const bool in_double_bracket = std::exchange(in_double_bracket_, false);
    // A leading parenthesis starts a command inside the substitution.
    const RestoreFlag restore_glob{allow_zsh_glob_word_,
                                   std::exchange(allow_zsh_glob_word_, false)};
    // A ) closes this body, so a } is not the end of a ${ list; } substitution here.
    const RestoreFlag restore_nofork{nofork_body_, std::exchange(nofork_body_, false)};
    const RestoreFlag restore_names{join_names_, std::exchange(join_names_, true)};
    // A newline inside the substitution reads only the here-documents that
    // start inside it. The body of an earlier here-document on the enclosing
    // line starts after the line that ends the enclosing command.
    auto enclosing = std::exchange(pending_here_documents_, {});
    const size_t regions = scan_ != nullptr ? scan_->regions.size() : 0;
    pos_ = body_begin;
    WordPart part;
    part.kind = kind;
    auto& substitution = part.payload.emplace<WordPart::Substitution>();
    substitution.body = std::make_shared<List>();
    substitution.body_offset = body_begin - begin;
    bool closed = true;
    try {
        // A tolerant scan uses the grammar first, so that a case pattern does
        // not end the substitution. Without the grammar, it reads tokens up to
        // the ) that closes the substitution. A failed offset is not tried again.
        if (scan_ == nullptr || not_list_.count(begin) == 0) {
            const RestoreFlag restore_discard{discard_ast_, std::exchange(discard_ast_, false)};
            try {
                *substitution.body = parse_list(false);
                part.span = {begin, expect_operator(")")};
            } catch (const SyntaxError&) {
                if (scan_ == nullptr || too_deep_) {
                    throw;
                }
                not_list_.insert(begin);
            }
        }
        if (scan_ != nullptr && not_list_.count(begin) != 0) {
            peeked_.reset();
            scan_->regions.resize(regions);
            pending_here_documents_.clear();
            pos_ = body_begin;
            closed = scan_tokens(nullptr, true);
            part.span = {begin, pos_};
        }
    } catch (...) {
        pending_here_documents_ = std::move(enclosing);
        throw;
    }
    record(kind == WordPartKind::CommandSubstitution ? RegionKind::CommandSubstitution
                                                     : RegionKind::ProcessSubstitution,
           part.span, closed);
    in_double_bracket_ = in_double_bracket;
    // A here-document on the last line of the substitution has its body after
    // the enclosing line, too.
    enclosing.append(pending_here_documents_);
    pending_here_documents_ = std::move(enclosing);
    return part;
}

WordPart Parser::scan_nofork_substitution(size_t begin, size_t body_begin, bool reply_capture) {
    const DepthGuard guard = enter(begin);
    const bool in_double_bracket = std::exchange(in_double_bracket_, false);
    const RestoreFlag restore_nofork{nofork_body_, std::exchange(nofork_body_, true)};
    const RestoreFlag restore_names{join_names_, std::exchange(join_names_, true)};
    const RestoreFlag restore_reserved{reserved_ok_, std::exchange(reserved_ok_, true)};
    auto enclosing = std::exchange(pending_here_documents_, {});
    const size_t regions = scan_ != nullptr ? scan_->regions.size() : 0;
    pos_ = body_begin;
    WordPart part;
    part.kind = WordPartKind::CommandSubstitution;
    auto& substitution = part.payload.emplace<WordPart::Substitution>();
    substitution.body = std::make_shared<List>();
    substitution.body_offset = body_begin - begin;
    substitution.no_fork = true;
    substitution.reply_capture = reply_capture;
    bool closed = true;
    try {
        if (scan_ == nullptr || not_list_.count(begin) == 0) {
            const RestoreFlag restore_discard{discard_ast_, std::exchange(discard_ast_, false)};
            try {
                *substitution.body = parse_list(false);
                part.span = {begin, expect_keyword("}")};
            } catch (const SyntaxError&) {
                if (scan_ == nullptr || too_deep_) {
                    throw;
                }
                not_list_.insert(begin);
            }
        }
        if (scan_ != nullptr && not_list_.count(begin) != 0) {
            peeked_.reset();
            scan_->regions.resize(regions);
            pending_here_documents_.clear();
            pos_ = body_begin;
            size_t brace_depth = 1;
            closed = false;
            while (pos_ < source_.size()) {
                const char ch = source_[pos_];
                if (ch == '\\') {
                    pos_ = std::min(pos_ + 2, source_.size());
                } else if (ch == '\'') {
                    (void)scan_single_quoted(pos_, WordPartKind::SingleQuoted);
                } else if (ch == '"') {
                    (void)scan_double_quoted();
                } else if (ch == '{') {
                    ++brace_depth;
                    ++pos_;
                } else if (ch == '}') {
                    ++pos_;
                    if (--brace_depth == 0) {
                        closed = true;
                        break;
                    }
                } else {
                    ++pos_;
                }
            }
            part.span = {begin, pos_};
        }
    } catch (...) {
        pending_here_documents_ = std::move(enclosing);
        throw;
    }
    record(RegionKind::CommandSubstitution, part.span, closed);
    in_double_bracket_ = in_double_bracket;
    enclosing.append(pending_here_documents_);
    pending_here_documents_ = std::move(enclosing);
    return part;
}

WordPart Parser::scan_array_literal(size_t begin) {
    const DepthGuard guard = enter(begin);
    WordPart part;
    part.kind = WordPartKind::ArrayLiteral;
    auto& elements = part.payload.emplace<WordPart::Elements>();
    ++pos_;
    bool closed = true;
    for (;;) {
        skip_blanks();
        if (pos_ >= source_.size()) {
            closed = !unterminated("unterminated array assignment: missing ')'", begin);
            break;
        }
        const char ch = source_[pos_];
        if (ch == '\n') {
            ++pos_;
        } else if (ch == '#') {
            const size_t comment = pos_;
            pos_ = std::min(source_.find('\n', pos_), source_.size());
            record(RegionKind::Comment, {comment, pos_});
        } else if (ch == ')') {
            ++pos_;
            break;
        } else if (is_metachar(ch)) {
            if (scan_ != nullptr) {
                closed = false;  // A tolerant scan ends the array before the operator.
                break;
            }
            fail(std::string("unexpected token '") + ch + "' in array assignment", pos_);
        } else if (discard_ast_ && ch != '[') {
            Token ignored;
            scan_word_discard_ast(ignored);
        } else {
            // A subscript is one text, with its blanks and newlines.
            array_element_ = true;
            elements.push_back(scan_word());
            if (scan_ == nullptr) {
                reject_array_literal(elements.back());
            }
        }
    }
    part.span = {begin, pos_};
    record(RegionKind::ArrayLiteral, part.span, closed);
    return part;
}

WordPart Parser::scan_extended_glob(size_t begin) {
    WordPart part;
    auto& parts = std::get<WordPart::Parts>(part.payload);
    part.kind = WordPartKind::ExtendedGlob;
    size_t parens = 0;
    while (pos_ < source_.size()) {
        const char ch = source_[pos_];
        if (ch == '(') {
            ++parens;
            ++pos_;
        } else if (ch == ')') {
            ++pos_;
            if (--parens == 0) {
                part.span = {begin, pos_};
                record(RegionKind::ExtendedGlob, part.span);
                return part;
            }
        } else {
            scan_nested_construct(parts, false);
        }
    }
    unterminated("unterminated extended glob: missing ')'", begin);
    part.span = {begin, pos_};
    record(RegionKind::ExtendedGlob, part.span, false);
    return part;
}

void Parser::add_here_document(std::string_view op, const Word& target) {
    auto document = std::make_shared<HereDocument>();
    document->strip_tabs = op == "<<-";
    const Span span = target.span;
    document->delimiter = here_document_delimiter(source_.substr(span.begin, span.end - span.begin),
                                                  document->quoted);
    pending_here_documents_.push_back(std::move(document));
    record(RegionKind::HereDocumentDelimiter, span);
}

void Parser::read_here_documents() {
    auto pending = std::move(pending_here_documents_);
    pending_here_documents_.clear();
    bool recorded = false;
    for (size_t i = 0; i < pending.size(); ++i) {
        std::optional<std::string> partial_line;
        if (!read_here_document(*pending[i], partial_line) && !recorded) {
            open_body_line_ = std::move(partial_line);
            // A new batch replaces the record, so a parse that reads a batch again
            // does not add the same here-documents twice.
            recorded = true;
            open_bodies_.clear();
            for (size_t open = i; open < pending.size(); ++open) {
                open_bodies_.push_back(*pending[open]);
            }
        }
    }
}

// Return false when the body ends at the end of the source, without its delimiter.
bool Parser::read_here_document(HereDocument& document, std::optional<std::string>& partial_line) {
    document.body.begin = pos_;
    size_t lines = 0;
    std::string joined;
    while (pos_ < source_.size()) {
        if (++lines % kInterruptInterval == 0) {
            check_interrupt();
        }
        const size_t line_begin = pos_;
        size_t segment = pos_;
        size_t line_end = 0;
        bool continued = false;
        for (;;) {
            line_end = std::min(source_.find('\n', segment), source_.size());
            size_t backslashes = 0;
            while (line_end - backslashes > segment &&
                   source_[line_end - backslashes - 1] == '\\') {
                ++backslashes;
            }
            // In an unquoted body, a backslash-newline joins two lines before the delimiter check.
            if (document.quoted || backslashes % 2 == 0 || line_end >= source_.size()) {
                break;
            }
            if (!continued) {
                joined.clear();
                continued = true;
            }
            joined.append(source_.substr(segment, line_end - 1 - segment));
            segment = line_end + 1;
        }
        // In a completeness check, a line continuation at the end of the text waits for
        // its next line, so the joined line cannot be the delimiter yet. At the true end
        // of the input, bash 5.3 compares the joined line with the delimiter.
        if (continued && segment >= source_.size() && resume_ != nullptr) {
            partial_line = std::move(joined);
            pos_ = source_.size();
            break;
        }
        std::string_view line = source_.substr(line_begin, line_end - line_begin);
        if (continued) {
            joined.append(source_.substr(segment, line_end - segment));
            line = joined;
        }
        if (document.strip_tabs) {
            line.remove_prefix(std::min(line.find_first_not_of('\t'), line.size()));
        }
        pos_ = line_end < source_.size() ? line_end + 1 : source_.size();
        if (line == document.delimiter && (!continued || rules_.continued_here_delimiter)) {
            document.body.end = line_begin;
            record(RegionKind::HereDocumentBody, document.body, true, document.quoted);
            size_t marker = line_begin;
            while (document.strip_tabs && marker < line_end && source_[marker] == '\t') {
                ++marker;
            }
            record(RegionKind::HereDocumentDelimiter, {marker, line_end});
            return true;
        }
    }
    // Bash accepts a body that ends at the end of the input.
    open_here_document_ = true;
    document.body.end = pos_;
    record(RegionKind::HereDocumentBody, document.body, false, document.quoted);
    return false;
}

// ---------------------------------------------------------------------------
// Tolerant scan

void Parser::record(RegionKind kind, Span span, bool closed, bool literal) {
    if (scan_ != nullptr) {
        scan_->regions.push_back({kind, span, closed, literal});
    }
}

// The source ends inside a construct. A strict parse fails. A tolerant scan ends
// the construct at the end of the source and returns true.
bool Parser::unterminated(const std::string& message, size_t begin) {
    if (scan_ == nullptr) {
        fail(message, begin);
    }
    return true;
}

// Read tokens with the tolerant lexer and add them to tokens when it is not null.
// In a substitution, stop after the ) that closes it and return true. Return false
// at the end of the source.
bool Parser::scan_tokens(std::vector<ScanToken>* tokens, bool substitution) {
    const RestoreFlag restore_discard{discard_ast_, std::exchange(discard_ast_, true)};
    size_t parens = 0;
    size_t cases = 0;  // A ) after a case pattern does not close the substitution.
    std::string_view here_document_op;
    bool command_start = true;  // a case or esac word here is a reserved word
    for (;;) {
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
            if (command_start && token.literal && token.text == "case") {
                ++cases;
            } else if (command_start && token.literal && token.text == "esac" && cases > 0) {
                --cases;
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
                if (substitution && parens == 0 && cases == 0) {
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

}  // namespace syntax
