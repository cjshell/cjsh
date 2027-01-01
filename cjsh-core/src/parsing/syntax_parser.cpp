/*
  syntax_parser.cpp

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

#include "syntax_parser.h"

#include <algorithm>
#include <array>
#include <climits>
#include <cstddef>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "dialect_builtins.h"
#include "grammar_rules.h"
#include "parser_utils.h"
#include "shell_dialect.h"
#include "syntax_parser_internal.h"
#include "syntax_tree.h"

namespace syntax {

using namespace detail;

// Find the unquoted [key]= or [key]+= that starts an array element.
std::optional<ArrayElementKey> array_element_key(const Word& element, std::string_view source) {
    if (element.parts.empty() || element.parts.front().kind != WordPartKind::Literal ||
        source.substr(element.span.begin, 1) != "[") {
        return std::nullopt;
    }
    size_t depth = 0;
    for (const auto& part : element.parts) {
        if (part.kind != WordPartKind::Literal) {
            continue;
        }
        for (size_t pos = part.span.begin; pos < part.span.end; ++pos) {
            if (source[pos] == '[') {
                ++depth;
            } else if (source[pos] == ']' && --depth == 0) {
                const auto rest = source.substr(pos + 1, part.span.end - pos - 1);
                if (rest.substr(0, 1) == "=") {
                    return ArrayElementKey{pos, pos + 1};
                }
                if (rest.substr(0, 2) == "+=") {
                    return ArrayElementKey{pos, pos + 2};
                }
                return std::nullopt;
            }
        }
    }
    return std::nullopt;
}

std::string join_word_prefix(const Word& word, std::string_view source, size_t end) {
    std::string prefix;
    for (const auto& part : word.parts) {
        if (part.span.begin >= end) {
            break;
        }
        prefix.append(
            source.substr(part.span.begin, std::min(part.span.end, end) - part.span.begin));
    }
    return prefix;
}

namespace {

// Each level is a compound command, a substitution, or a nested word group.
constexpr size_t kMaxDepth = 200;
constexpr size_t kMaxTokenTextInMessage = 40;

bool is_digits(std::string_view text) {
    return !text.empty() && std::all_of(text.begin(), text.end(), is_digit);
}

bool is_one_of(std::string_view text, std::initializer_list<std::string_view> values) {
    return std::find(values.begin(), values.end(), text) != values.end();
}

// The reserved words that end a list. The value is the word that opens the construct.
std::string_view closing_word_opener(std::string_view word) {
    if (word.empty() || word.size() > 4) {
        return {};
    }
    switch (word[0]) {
        case '}':
            return word.size() == 1 ? std::string_view("{") : std::string_view{};
        case 'd':
            if (word == "done") {
                return "do";
            }
            if (word == "do") {
                return "for, select, while, or until";
            }
            return {};
        case 'e':
            if (word == "elif" || word == "else") {
                return "if";
            }
            if (word == "esac") {
                return "case";
            }
            return {};
        case 'f':
            return word == "fi" ? std::string_view("if") : std::string_view{};
        case 't':
            return word == "then" ? std::string_view("if") : std::string_view{};
        default:
            return {};
    }
}

// True for a reserved word that a command or another reserved word can follow.
bool command_can_follow(std::string_view word) {
    static constexpr std::array<std::string_view, 14> words = {
        "!",  "do",   "done", "elif",  "else",  "esac", "fi",
        "if", "then", "time", "until", "while", "{",    "}"};
    return std::find(words.begin(), words.end(), word) != words.end();
}

bool is_special_builtin(std::string_view name, const GrammarRules& rules) {
    if (const auto* table = config::dialect_profile(rules.dialect).builtins) {
        if (const auto* entry = table->find(name)) {
            return (entry->flags & kFlagPosixSpecial) != 0;
        }
    }
    return is_one_of(name, {"break", ":", ".", "continue", "eval", "exec", "exit", "export",
                            "readonly", "return", "set", "shift", "times", "trap", "unset"});
}

// The commands whose arguments can assign arrays: declare a=(1 2).
bool is_declaration_command(const Word& word, std::string_view source, const GrammarRules& rules) {
    if (word.parts.size() != 1 || word.parts.front().kind != WordPartKind::Literal) {
        return false;
    }
    const Span span = word.parts.front().span;
    const std::string_view name = source.substr(span.begin, span.end - span.begin);

    if (rules.zsh_assignments && (name == "integer" || name == "float")) {
        return true;
    }
    if (name.size() < 3 || name.size() > 8) {
        return false;
    }
    switch (name[0]) {
        case 'a':
            return name == "alias";
        case 'd':
            return name == "declare";
        case 't':
            return name == "typeset";
        case 'l':
            return name == "local" || name == "let";
        case 'e':
            return name == "export" || name == "eval";
        case 'r':
            return name == "readonly";
        default:
            return false;
    }
}

}  // namespace

Parser::Parser(std::string_view source, GrammarRules rules, InterruptCheck interrupted)
    : Parser(source, rules, std::move(interrupted), 0) {
}

Parser::Parser(std::string_view source, const GrammarRules& rules, InterruptCheck interrupted,
               size_t depth)
    : source_(source), rules_(rules), interrupted_(std::move(interrupted)), depth_(depth) {
    if (depth_ > kMaxDepth) {
        fail("commands are nested too deeply", 0);
    }
}

size_t Parser::line_of(size_t offset) const {
    const auto end =
        source_.begin() + static_cast<std::ptrdiff_t>(std::min(offset, source_.size()));
    return 1 + static_cast<size_t>(std::count(source_.begin(), end, '\n'));
}

void Parser::fail(const std::string& message, size_t offset,
                  std::shared_ptr<const SubstitutionError> substitution) const {
    const size_t opener =
        opener_offsets_.empty() ? static_cast<size_t>(-1) : opener_offsets_.back();
    if (in_double_bracket_) {
        throw FatalSyntaxError(message, offset, {}, opener, std::move(substitution));
    }
    throw SyntaxError(message, offset, {}, opener, std::move(substitution));
}

void Parser::not_available(const std::string& what, size_t offset) const {
    const auto& profile = config::dialect_profile(rules_.dialect);
    if (rules_.posix) {
        fail(what + " is not available in " + profile.label + " mode", offset);
    }
    fail(std::string(profile.label) + " mode does not support " + what, offset);
}

Parser::DepthGuard Parser::enter(size_t offset) {
    if (++depth_ > kMaxDepth) {
        too_deep_ = true;
        fail("commands are nested too deeply", offset);
    }
    return DepthGuard{&depth_};
}

bool Parser::resume_at(size_t offset, ResumeKind kind) {
    if (resume_ == nullptr) {
        return false;
    }
    const size_t key = offset * 8 + static_cast<size_t>(kind);
    const auto found = resume_->offsets.find(key);
    if (found == resume_->offsets.end()) {
        return false;
    }
    peeked_.reset();
    pos_ = found->second;
    if (resume_->pending.empty()) {
        pending_here_documents_.clear();
    } else {
        const auto pending = resume_->pending.find(key);
        pending_here_documents_ = pending == resume_->pending.end()
                                      ? decltype(pending_here_documents_){}
                                      : pending->second;
    }
    return true;
}

// More text cannot change the construct before position, unless a here-document
// body is open or waits for its line.
// pending holds the here-documents that wait for their bodies at position. An open
// body can still grow, so no resume point follows it.
bool Parser::save_resume(size_t offset, ResumeKind kind, size_t position,
                         const PendingDocuments& pending) {
    if (resume_ == nullptr || open_here_document_) {
        return false;
    }
    const size_t key = offset * 8 + static_cast<size_t>(kind);
    resume_->offsets[key] = position;
    if (pending.empty()) {
        if (!resume_->pending.empty()) {
            (void)resume_->pending.erase(key);
        }
    } else {
        resume_->pending[key] = pending;
    }
    return true;
}

// A newline between end and the next token, from a line continuation or a newline
// token, starts a line that more text cannot change.
bool Parser::save_resume_after_continuation(size_t offset, ResumeKind kind, size_t end) {
    if (resume_ == nullptr) {
        return false;
    }
    if (peeked_) {
        const size_t next_begin = peeked_->span.begin;
        return next_begin > end &&
               source_.substr(end, next_begin - end).find('\n') != std::string_view::npos &&
               save_resume(offset, kind, next_begin, pending_here_documents_);
    }
    // Only a line continuation before the next token puts a newline in the gap. Without
    // one, no resume point follows, so the waiting here-documents need no copy.
    size_t scan = pos_;
    bool continued = false;
    while (scan < source_.size()) {
        if (source_[scan] == ' ' || source_[scan] == '\t') {
            ++scan;
        } else if (source_.compare(scan, 2, "\\\n") == 0) {
            continued = true;
            scan += 2;
        } else {
            break;
        }
    }
    if (!continued) {
        return false;
    }
    // The next token can be a newline that reads the bodies of waiting here-documents.
    // The resume starts before that newline, so it waits for the same here-documents.
    const auto pending = pending_here_documents_;
    const size_t next_begin = peek().span.begin;
    return next_begin > end && save_resume(offset, kind, next_begin, pending);
}

void Parser::check_interrupt() {
    ++interrupt_checks_;
    if (interrupted_ && interrupted_()) {
        throw ParseInterrupted();
    }
}

void Parser::tick() {
    if (++ticks_ % kInterruptInterval == 0) {
        check_interrupt();
    }
}

// ---------------------------------------------------------------------------
// Token access

// The lexer still checks the syntax of the whole word. Remove the parts that must
// not expand. This also prevents side effects from substitutions in the suffix.
void Parser::finish_word(Word& word) const {
    if (!rules_.word_ending_operator || discard_ast_) {
        return;
    }
    // Visit quoted and unquoted expansions in source order. The first terminal
    // expansion also removes later side effects outside its quotes.
    const auto truncate = [](const auto& visit, WordPart::Parts& parts, size_t end) -> bool {
        for (auto part = parts.begin(); part != parts.end(); ++part) {
            if (std::holds_alternative<WordPart::TerminalParameter>(part->payload)) {
                part->span.end = end;
            } else if (part->kind == WordPartKind::DoubleQuoted) {
                auto* inner = std::get_if<WordPart::Parts>(&part->payload);
                if (!inner || !visit(visit, *inner, part->span.end - 1)) {
                    continue;
                }
            } else {
                continue;
            }
            parts.erase(part + 1, parts.end());
            return true;
        }
        return false;
    };
    (void)truncate(truncate, word.parts, word.span.end);
}

const Parser::Token& Parser::peek() {
    if (!peeked_) {
        peeked_ = lex();
    }
    return *peeked_;
}

Parser::Token Parser::next() {
    Token token = peeked_ ? std::move(*peeked_) : lex();
    peeked_.reset();
    if (rules_.repeat_case_word && token.kind == TokenKind::Word) {
        last_word_ = token.span;
    }
    if (nofork_body_) {
        // As in Bash, a reserved word can follow a newline, an operator that is not a
        // redirection, and a reserved word that a command can follow.
        switch (token.kind) {
            case TokenKind::Newline:
                reserved_ok_ = true;
                break;
            case TokenKind::Operator:
                reserved_ok_ = !is_redirection_operator(token.text);
                break;
            case TokenKind::Word:
                reserved_ok_ = reserved_ok_ && token.literal && command_can_follow(token.text);
                break;
            case TokenKind::End:
                break;
        }
    }
    tick();
    return token;
}

// ---------------------------------------------------------------------------
// Parser

std::optional<List> Parser::next_complete_command() {
    skip_newlines();
    if (peek().kind == TokenKind::End) {
        return std::nullopt;
    }
    List list = parse_list(true);
    const Token& token = peek();
    if (token.kind == TokenKind::Newline) {
        next();
    } else if (token.kind != TokenKind::End) {
        unexpected(token);
    }
    joined_words_.clear();
    return list;
}

void Parser::skip_newlines() {
    while (peek().kind == TokenKind::Newline) {
        next();
    }
}

bool Parser::peek_keyword(std::string_view keyword) {
    const Token& token = peek();
    return token.kind == TokenKind::Word && token.literal && token.text == keyword;
}

bool Parser::peek_operator(std::string_view op) {
    const Token& token = peek();
    return token.kind == TokenKind::Operator && token.text == op;
}

size_t Parser::expect_keyword(std::string_view keyword) {
    if (!peek_keyword(keyword)) {
        unexpected(peek(), "'" + std::string(keyword) + "'");
    }
    return next().span.end;
}

size_t Parser::expect_operator(std::string_view op, Keywords keywords) {
    if (!peek_operator(op)) {
        unexpected(peek(), "'" + std::string(op) + "'", keywords);
    }
    return next().span.end;
}

bool Parser::at_list_end() {
    const Token& token = peek();
    switch (token.kind) {
        case TokenKind::End:
            return true;
        case TokenKind::Newline:
            return false;
        case TokenKind::Operator:
            return token.text == ")" || is_case_terminator(token.text);
        case TokenKind::Word:
            return token.literal && (!closing_word_opener(token.text).empty() ||
                                     (rules_.zsh_loops && token.text == "end"));
    }
    return false;
}

// Read the descriptor as part of its operator, even where the grammar expects a word.
int Parser::take_descriptor_prefix() {
    if (!is_digit(source_[pos_])) {
        return -1;
    }
    const auto op = skip_continuations(pos_ + 1);
    if (op == source_.size() || (source_[op] != '<' && source_[op] != '>') ||
        (rules_.process_substitution && paren_at(op + 1) != std::string_view::npos)) {
        return -1;
    }
    const int fd = source_[pos_] - '0';
    pos_ = op;
    return fd;
}

bool Parser::at_redirection() {
    const Token& token = peek();
    if (token.kind == TokenKind::Operator) {
        return is_redirection_operator(token.text);
    }
    if (token.kind != TokenKind::Word || !token.literal || token.span.end >= source_.size() ||
        (source_[token.span.end] != '<' && source_[token.span.end] != '>')) {
        return false;
    }
    const std::string_view text = token.text;
    if (is_digits(text)) {
        return !rules_.single_digit_descriptors;
    }
    if (!rules_.named_descriptor || text.size() <= 2 || text.front() != '{' || text.back() != '}') {
        return false;
    }
    std::string_view name = text.substr(1, text.size() - 2);
    const size_t open = name.find('[');
    if (open != std::string_view::npos && open + 2 < name.size() &&
        name.find(']') == name.size() - 1) {
        name = name.substr(0, open);  // {array[index]}
    }
    return is_valid_identifier(name);
}

void Parser::unexpected(const Token& token, const std::string& expected, Keywords keywords) {
    std::string message;
    UnexpectedToken detail{token.span, {}};
    switch (token.kind) {
        case TokenKind::End:
            message = "unexpected end of file";
            break;
        case TokenKind::Newline:
            message = "unexpected newline";
            break;
        case TokenKind::Operator:
            detail.symbol = token.text;
            detail.redirection = is_redirection_operator(token.text);
            message = "unexpected token '" + std::string(token.text) + "'";
            break;
        case TokenKind::Word: {
            if (keywords == Keywords::Recognize && token.literal &&
                is_reserved_word(token.text, rules_)) {
                detail.symbol = token.text;
            }
            const std::string_view opener = token.literal ? closing_word_opener(token.text) : "";
            if (!opener.empty() && expected.empty()) {
                message = "'" + std::string(token.text) + "' without matching '" +
                          std::string(opener) + "'";
                break;
            }
            std::string text(source_.substr(token.span.begin, token.span.end - token.span.begin));
            if (text.size() > kMaxTokenTextInMessage) {
                text.resize(kMaxTokenTextInMessage);
                text += "...";
            }
            message = "unexpected token '" + text + "'";
            break;
        }
    }
    if (!expected.empty()) {
        message += " (expected " + expected + ")";
    }
    if (token.kind == TokenKind::Word && token.literal && token.text == "then" &&
        expected == "'done'") {
        const size_t line_begin = source_.rfind('\n', token.span.begin);
        const size_t begin = line_begin == std::string_view::npos ? 0 : line_begin + 1;
        const auto line = source_.substr(begin, token.span.begin - begin);
        const size_t first = line.find_first_not_of(" \t");
        if (first != std::string_view::npos && line.substr(first, 2) == "f ") {
            message += "; possible typo 'f' instead of 'if'";
        }
    }
    if (token.kind == TokenKind::Newline) {
        newline_error_ = token.span.begin;
    }
    const size_t opener =
        opener_offsets_.empty() ? static_cast<size_t>(-1) : opener_offsets_.back();
    if (in_double_bracket_) {
        throw FatalSyntaxError(message, std::move(detail), expected, opener);
    }
    throw SyntaxError(message, std::move(detail), expected, opener);
}

List Parser::parse_list(bool top_level) {
    List list;
    if (!top_level) {
        skip_newlines();
    }
    list.span = {peek().span.begin, peek().span.begin};
    // A completeness check does not read the complete lines of this list again.
    // It does not use the tree, so the list gets one empty item for those lines.
    const size_t key = list.span.begin;
    if (!top_level && resume_at(key, ResumeKind::List)) {
        list.items.emplace_back();
        skip_newlines();
    }
    while ((!top_level || peek().kind != TokenKind::Newline) && !at_list_end()) {
        ListItem item;
        item.and_or = parse_and_or();
        item.span = item.and_or.span;
        bool more = false;
        if (peek_operator(";") || peek_operator("&") || peek_operator("&|") ||
            peek_operator("&^") || peek_operator("&^!")) {
            const auto terminator = next();
            item.disowned = terminator.text == "&|";
            item.background = item.disowned || terminator.text == "&";
            if (item.background && rules_.zsh_background && !discard_ast_) {
                const auto& commands = item.and_or.pipelines.back().commands;
                if (!commands.empty() && commands.back().kind == CommandKind::Simple &&
                    commands.back().words.empty()) {
                    unexpected(terminator);
                }
            }
            item.span.end = terminator.span.end;
            if (rules_.background_separator && terminator.text != ";" && peek_operator(";")) {
                item.span.end = next().span.end;
            }
            more = true;
        }
        list.span.end = item.span.end;
        list.items.push_back(std::move(item));
        if (!top_level && peek().kind == TokenKind::Newline) {
            // The lexer read the newline and its here-document bodies. More text
            // cannot change the lines before pos_, unless a body is still open.
            save_resume(key, ResumeKind::List, pos_, pending_here_documents_);
            skip_newlines();
            more = true;
        }
        if (!more) {
            break;
        }
    }
    return list;
}

List Parser::parse_compound_list(std::string_view closer) {
    List list = parse_list(false);
    // Execution accepts an empty then or do body, as the legacy executor did.
    const bool empty_body_allowed =
        (function_body_group_ || (rules_.zsh_groups && closer == "}") ||
         (rules_.empty_compound_list && (closer == "fi" || closer == "done"))) &&
        peek_keyword(closer);
    if (list.items.empty() && !empty_body_allowed) {
        const Token& token = peek();
        unexpected(token,
                   token.kind == TokenKind::End ? "'" + std::string(closer) + "'" : "a command");
    }
    return list;
}

AndOr Parser::parse_and_or() {
    AndOr and_or;
    const size_t key = peek().span.begin;
    if (resume_at(key, ResumeKind::AndOr)) {
        // A completeness check jumps over the pipelines before the last && or ||.
        and_or.pipelines.emplace_back();
        and_or.operators.emplace_back("&&");
        skip_newlines();
    }
    and_or.pipelines.push_back(parse_pipeline());
    while (peek_operator("&&") || peek_operator("||")) {
        const size_t end = and_or.pipelines.back().span.end;
        and_or.operators.emplace_back(next().text);
        skip_newlines();
        save_resume_after_continuation(key, ResumeKind::AndOr, end);
        and_or.pipelines.push_back(parse_pipeline());
    }
    and_or.span = {and_or.pipelines.front().span.begin, and_or.pipelines.back().span.end};
    return and_or;
}

Pipeline Parser::parse_pipeline() {
    Pipeline pipeline;
    pipeline.span.begin = peek().span.begin;
    const size_t key = pipeline.span.begin;
    const bool resumed = resume_at(key, ResumeKind::Pipeline);
    if (resumed) {
        // A completeness check jumps over the commands before the last |.
        pipeline.commands.emplace_back();
        pipeline.operators.emplace_back("|");
        skip_newlines();
    }
    // Like Bash, accept time and ! in any order. The pipeline has one timer.
    size_t bangs = 0;
    while (true) {
        if (rules_.time_keyword && !resumed && peek_keyword("time")) {
            pipeline.timed = true;
            pipeline.span.end = next().span.end;
            if (peek_keyword("-p")) {
                pipeline.time_posix = true;
                pipeline.span.end = next().span.end;
            }
            // Like Bash, -- also selects the POSIX format.
            if (peek_keyword("--")) {
                pipeline.time_posix = true;
                pipeline.span.end = next().span.end;
            }
        } else if (peek_keyword("!")) {
            if (bangs > 0 && !rules_.repeated_bang) {
                unexpected(peek());
            }
            ++bangs;
            pipeline.span.end = next().span.end;
        } else {
            break;
        }
    }
    pipeline.negated = bangs % 2 == 1;
    // Bash accepts time or ! without a command only at the end of a list item, as in
    // "time; echo". The cjsh terminators &^ and &^! end an item, too.
    if (pipeline.timed || (bangs > 0 && !resumed && rules_.repeated_bang)) {
        const TokenKind kind = peek().kind;
        if (kind == TokenKind::End || kind == TokenKind::Newline || peek_operator(";") ||
            (pipeline.timed && (peek_operator("&") || peek_operator("&|") || peek_operator("&^") ||
                                peek_operator("&^!")))) {
            return pipeline;
        }
    }
    pipeline.commands.push_back(parse_command());
    parse_pipeline_tail(pipeline);
    if (rules_.background_separator && (peek_operator("&^") || peek_operator("&^!"))) {
        // A logical operator tests the status of the preceding auto-background job.
        skip_blanks();
        size_t end = pos_;
        const auto op = match_operator(end);
        if (op == "&&" || op == "||") {
            pipeline.auto_background =
                next().text == "&^" ? AutoBackground::Notify : AutoBackground::Silent;
        }
    }
    return pipeline;
}

void Parser::parse_pipeline_tail(Pipeline& pipeline) {
    const size_t key = pipeline.span.begin;
    while (peek_operator("|") || peek_operator("|&")) {
        const size_t end = pipeline.commands.back().span.end;
        pipeline.operators.emplace_back(next().text);
        skip_newlines();
        save_resume_after_continuation(key, ResumeKind::Pipeline, end);
        pipeline.commands.push_back(parse_command());
    }
    pipeline.span.end = pipeline.commands.back().span.end;
}

Command Parser::parse_command() {
    const Token& token = peek();
    const DepthGuard guard = enter(token.span.begin);
    std::optional<Command> command;
    if (at_zsh_group()) {
        command = parse_group();
    } else if (token.kind == TokenKind::Word && token.literal && !token.text.empty()) {
        const std::string_view word = token.text;
        switch (word[0]) {
            case 'c':
                if (word == "coproc" && rules_.coprocess) {
                    return parse_coprocess();
                }
                if (word == "case") {
                    command = parse_case();
                }
                break;
            case '{':
                if (word.size() == 1) {
                    command = parse_group();
                }
                break;
            case 'i':
                if (word == "if") {
                    command = parse_if();
                } else if (rules_.reserve_clause_keywords && word == "in") {
                    unexpected(token);
                }
                break;
            case 'w':
                if (word == "while") {
                    command = parse_loop(CommandKind::While);
                }
                break;
            case 'u':
                if (word == "until") {
                    command = parse_loop(CommandKind::Until);
                }
                break;
            case 'r':
                if (word == "repeat" && rules_.zsh_loops) {
                    command = parse_repeat();
                }
                break;
            case 'f':
                if (word == "for" || (word == "foreach" && rules_.zsh_loops)) {
                    command = parse_for(CommandKind::For);
                } else if (word == "function" && rules_.function_keyword) {
                    const size_t begin = next().span.begin;
                    if (rules_.zsh_functions && (at_zsh_group() || peek_operator("("))) {
                        return parse_function(begin, nullptr, true);
                    }
                    const auto name = next();
                    return parse_function(begin, &name, true);
                } else if (word == "function" && rules_.posix && rules_.diagnose_extensions) {
                    not_available("'function'", token.span.begin);
                } else if (word == "fi") {
                    unexpected(token);
                }
                break;
            case 's': {
                bool is_select_loop =
                    word == "select" && (rules_.select_loop || rules_.diagnose_extensions);
                if (is_select_loop && rules_.posix) {
                    size_t look = token.span.end;
                    while (look < source_.size() &&
                           (source_[look] == ' ' || source_[look] == '\t')) {
                        ++look;
                    }
                    is_select_loop = false;
                    if (look < source_.size() && is_valid_identifier_start(source_[look])) {
                        ++look;
                        while (look < source_.size() && is_valid_identifier_char(source_[look])) {
                            ++look;
                        }
                        while (look < source_.size() &&
                               (source_[look] == ' ' || source_[look] == '\t')) {
                            ++look;
                        }
                        if (look + 2 <= source_.size() && source_.compare(look, 2, "in") == 0 &&
                            (look + 2 == source_.size() || is_metachar(source_[look + 2]))) {
                            is_select_loop = true;
                        } else if (look < source_.size() &&
                                   (source_[look] == ';' || source_[look] == '\n')) {
                            ++look;
                            while (look < source_.size() &&
                                   (source_[look] == ' ' || source_[look] == '\t' ||
                                    source_[look] == '\n')) {
                                ++look;
                            }
                            if (look + 2 <= source_.size() && source_.compare(look, 2, "do") == 0 &&
                                (look + 2 == source_.size() || is_metachar(source_[look + 2]))) {
                                is_select_loop = true;
                            }
                        }
                    }
                }
                if (is_select_loop) {
                    if (!rules_.select_loop) {
                        not_available("'select'", token.span.begin);
                    }
                    command = parse_for(CommandKind::Select);
                }
                break;
            }
            case '[':
                if (word == "[[") {
                    if (rules_.double_bracket_test) {
                        command = parse_test();
                    } else if (rules_.posix && rules_.diagnose_extensions) {
                        not_available("'[['", token.span.begin);
                    }
                }
                break;
            case '!':
                if (word.size() == 1) {
                    unexpected(token);
                }
                break;
            case '}':
            case 'd':
            case 'e':
            case 't':
                if (!closing_word_opener(word).empty()) {
                    unexpected(token);
                }
                break;
            default:
                break;
        }
    } else if (token.kind == TokenKind::Operator && token.text == "(") {
        if (rules_.zsh_functions && source_.substr(token.span.end, 1) == ")") {
            return parse_function(token.span.begin, nullptr, false);
        }
        if ((rules_.arithmetic_command || rules_.diagnose_extensions) &&
            paren_at(token.span.end) != std::string_view::npos) {
            command = parse_arithmetic_command();
            if (command && !rules_.arithmetic_command) {
                not_available("the (( )) command", command->span.begin);
            }
        }
        if (!command) {
            command = parse_subshell();
        }
    }
    if (command) {
        parse_trailing_redirections(*command);
        return std::move(*command);
    }
    return parse_simple_command();
}

bool Parser::at_compound_command() {
    if (peek_operator("(")) {
        return true;
    }
    const auto& token = peek();
    if (token.kind != TokenKind::Word || !token.literal) {
        return false;
    }
    const auto word = token.text;
    return word == "{" || word == "if" || word == "for" || word == "while" || word == "until" ||
           word == "select" || word == "case" || word == "[[" || word == "function" ||
           (rules_.zsh_loops && (word == "repeat" || word == "foreach"));
}

Command Parser::parse_coprocess() {
    Token keyword = next();
    if (peek_keyword("--help") || at_list_end() || peek().kind == TokenKind::Newline ||
        peek_operator(";") || peek_operator("&") || peek_operator("&&") || peek_operator("||")) {
        return parse_simple_command(std::move(keyword.word));
    }
    Command command;
    command.kind = CommandKind::Coprocess;
    command.name = "COPROC";
    Pipeline pipeline;
    if (peek().kind == TokenKind::Word && peek().literal && is_valid_identifier(peek().text) &&
        !at_compound_command() && !peek_keyword("time") && !peek_keyword("coproc")) {
        Token first = next();
        if (at_compound_command()) {
            command.name = std::string(first.text);
        } else {
            pipeline.span.begin = first.span.begin;
            pipeline.commands.push_back(parse_simple_command(std::move(first.word)));
            parse_pipeline_tail(pipeline);
        }
    }
    if (pipeline.commands.empty()) {
        pipeline = parse_pipeline();
    }
    command.span = {keyword.span.begin, pipeline.span.end};
    auto& body = command.lists.emplace_back();
    auto& item = body.items.emplace_back();
    body.span = item.span = item.and_or.span = pipeline.span;
    item.and_or.pipelines.push_back(std::move(pipeline));
    return command;
}

Command Parser::parse_simple_command(std::optional<Word> first) {
    Command command;
    if (first) {
        command.span = first->span;
        command.words.push_back(std::move(*first));
    } else {
        command.span = {peek().span.begin, peek().span.begin};
    }
    const size_t key = command.span.begin;
    if (resume_at(key, ResumeKind::Command)) {
        // A completeness check jumps over the elements before the last continuation.
        command = resume_->commands[key];
    }
    const auto command_prefix = [&] {
        const Span span = command.words.front().span;
        return false;
    };
    const auto dialect_prefix = [&] {
        const auto text = [&](Span span) {
            return source_.substr(span.begin, span.end - span.begin);
        };
        return command.words.size() == 2 && command.assignments.empty() &&
               command.redirections.empty() && text(command.words[0].span) == "cjshopt" &&
               text(command.words[1].span) == "dialect";
    };
    bool declaration_command =
        !command.words.empty() &&
        is_declaration_command(command.words[command.words.size() > 1 && command_prefix() ? 1 : 0],
                               source_, rules_);
    // One word can still start a function definition, so it gets no resume point.
    const auto save_command = [&] {
        if (resume_ != nullptr &&
            (command.words.size() != 1 || !command.assignments.empty() ||
             !command.redirections.empty()) &&
            save_resume_after_continuation(key, ResumeKind::Command, command.span.end)) {
            Command state;
            state.span = command.span;
            if (!command.words.empty()) {
                state.words.push_back(command.words.front());
                if (command.words.size() > 1 && (command_prefix() || dialect_prefix())) {
                    state.words.push_back(command.words[1]);
                }
            }
            if (!command.assignments.empty()) {
                state.assignments.emplace_back();
            }
            if (!command.redirections.empty()) {
                state.redirections.emplace_back();
            }
            resume_->commands[key] = std::move(state);
        }
    };
    struct WordContextGuard {
        bool& flag;
        bool saved;
        ~WordContextGuard() {
            flag = saved;
        }
    } subscript_guard{allow_assignment_subscript_spaces_, allow_assignment_subscript_spaces_},
        glob_guard{allow_zsh_glob_word_, allow_zsh_glob_word_};
    for (;;) {
        allow_zsh_glob_word_ =
            rules_.pattern_syntax && !command.words.empty() && !declaration_command;
        allow_assignment_subscript_spaces_ = command.words.empty() && rules_.array_assignment;
        if (at_redirection()) {
            command.redirections.push_back(parse_redirection());
            command.span.end = command.redirections.back().span.end;
            save_command();
            continue;
        }
        if (command.words.empty() && rules_.array_assignment && peek().kind == TokenKind::Word) {
            const Token& initial = peek();
            if (!initial.word.parts.empty() &&
                initial.word.parts.front().kind == WordPartKind::Literal) {
                const std::string_view raw =
                    source_.substr(initial.span.begin, initial.span.end - initial.span.begin);
                const size_t bracket = raw.find('[');
                if (bracket != std::string_view::npos &&
                    is_valid_identifier(raw.substr(0, bracket))) {
                    if (const auto close =
                            find_subscript_close(initial.span.begin + bracket, false);
                        close && *close >= initial.span.end) {
                        pos_ = initial.span.begin;
                        peeked_.reset();
                    }
                }
            }
        }
        const Token& token = peek();
        if ((compact_function_brace_body_ || rules_.zsh_groups) && peek_keyword("}")) {
            break;
        }
        if (token.kind != TokenKind::Word) {
            break;
        }
        if (command.words.empty() && rules_.posix && rules_.diagnose_extensions &&
            !rules_.array_assignment && !token.word.parts.empty() &&
            token.word.parts.front().kind == WordPartKind::Literal) {
            const Span first = token.word.parts.front().span;
            const std::string_view text = source_.substr(first.begin, first.end - first.begin);
            const auto equals = assignment_equals(text, true);
            if (equals && !assignment_equals(text, false)) {
                not_available("'" + std::string(text.substr(0, *equals + 1)) + "'", first.begin);
            }
        }
        if (command.words.empty() && is_assignment(token.word)) {
            command.assignments.push_back(next().word);
            command.span.end = command.assignments.back().span.end;

            save_command();
            continue;
        }
        Token word = next();
        allow_assignment_subscript_spaces_ = false;
        if (dialect_prefix() && (peek_keyword("{") || peek_keyword("{}"))) {
            allow_zsh_glob_word_ = false;
            return parse_dialect_block(command.span.begin, word);
        }
        if (command.words.empty() || (command.words.size() == 1 && command_prefix())) {
            declaration_command = is_declaration_command(word.word, source_, rules_);
        }
        allow_zsh_glob_word_ = rules_.pattern_syntax && !declaration_command;
        if ((command.words.empty() || rules_.zsh_functions) && command.assignments.empty() &&
            command.redirections.empty() && peek_operator("(")) {
            const auto begin =
                command.words.empty() ? word.span.begin : command.words.front().span.begin;
            allow_zsh_glob_word_ = false;
            return parse_function(begin, &word, false, std::move(command.words));
        }
        if (!declaration_command && !word.literal) {
            reject_array_literal(word.word);
        }
        if (command.words.size() == 1) {
            if (rules_.rejects_local_option(
                    source_.substr(word.span.begin, word.span.end - word.span.begin)) &&
                source_.substr(command.words[0].span.begin,
                               command.words[0].span.end - command.words[0].span.begin) ==
                    "local") {
                not_available("'local' with an option", word.span.begin);
            }
            command.words.reserve(4);
        }
        command.span.end = word.span.end;
        command.words.push_back(std::move(word.word));
        save_command();
    }
    if (command.words.empty() && command.assignments.empty() && command.redirections.empty()) {
        unexpected(peek());
    }
    return command;
}

// Only an assignment or a declaration command can introduce an array literal.
void Parser::reject_array_literal(const Word& word) const {
    if (rules_.array_literal_operand) {
        return;
    }
    for (const WordPart& part : word.parts) {
        if (part.kind == WordPartKind::ArrayLiteral) {
            fail("unexpected token '(' outside an assignment", part.span.begin);
        }
    }
}

bool Parser::is_assignment(const Word& word) const {
    const auto text = source_.substr(word.span.begin, word.span.end - word.span.begin);
    if (text.find('=') == std::string_view::npos) {
        return false;
    }
    if (text.find("\\\n") != std::string_view::npos) {
        return assignment_equals(join_word_prefix(word, source_, word.span.end),
                                 rules_.array_assignment, rules_.zsh_assignments)
            .has_value();
    }
    return assignment_equals(text, rules_.array_assignment, rules_.zsh_assignments).has_value();
}

void Parser::parse_trailing_redirections(Command& command) {
    while (at_redirection()) {
        command.redirections.push_back(parse_redirection());
        command.span.end = command.redirections.back().span.end;
    }
}

Redirection Parser::parse_redirection() {
    Redirection redirection;
    redirection.span.begin = peek().span.begin;
    redirection.fd = peek().fd;
    if (peek().kind == TokenKind::Word) {
        const std::string_view text = next().text;
        if (text.front() == '{') {
            redirection.fd_variable = std::string(text.substr(1, text.size() - 2));
        } else {
            int fd = 0;
            for (const char digit : text) {
                fd = fd > (INT_MAX - 9) / 10 ? INT_MAX : fd * 10 + (digit - '0');
            }
            redirection.fd = fd;
        }
    }
    const Token op = next();
    redirection.operator_end = op.span.end;
    redirection.op = std::string(op.text);
    const bool document = redirection.op == "<<" || redirection.op == "<<-";
    const RestoreFlag restore{literal_delimiter_, literal_delimiter_};
    literal_delimiter_ = document && rules_.literal_here_delimiter;
    Token target = next();
    if (target.kind != TokenKind::Word) {
        unexpected(target, "a word after '" + redirection.op + "'");
    }
    reject_array_literal(target.word);
    redirection.target = std::move(target.word);
    redirection.span.end = redirection.target.span.end;
    if (document) {
        add_here_document(redirection.op, redirection.target);
        redirection.here_document = pending_here_documents_.back();
    }
    return redirection;
}

Command Parser::parse_function(size_t begin, const Token* name, bool keyword,
                               std::vector<Word> names) {
    if (name && name->kind != TokenKind::Word) {
        unexpected(*name, "a function name");
    }
    const bool zsh = rules_.zsh_functions;
    // Parse the empty parameter list first when an extension can be an ordinary word.
    const bool parsed_parameters = !keyword && !rules_.diagnose_extensions;
    if (parsed_parameters) {
        expect_operator("(");
        expect_operator(")", Keywords::Ignore);
    }
    Command function;
    function.kind = CommandKind::Function;
    if (zsh && name) {
        names.push_back(name->word);
        while (keyword && peek().kind == TokenKind::Word && !at_zsh_group() && !peek_keyword("}") &&
               !at_redirection()) {
            names.push_back(next().word);
        }
        const auto start = names.front().span.begin;
        function.name = source_.substr(start, names.back().span.end - start);
        function.words = std::move(names);
    } else if (name) {
        if (!name->literal || is_reserved_word(name->text, rules_) ||
            (!rules_.any_function_name && !is_valid_identifier(name->text)) ||
            (rules_.reject_special_builtin_function && is_special_builtin(name->text, rules_))) {
            const std::string text(
                source_.substr(name->span.begin, name->span.end - name->span.begin));
            fail("invalid function name '" + text + "'", name->span.begin);
        }
        function.name = std::string(name->text);  // without line continuations
    }
    if (!parsed_parameters && (!keyword || peek_operator("("))) {
        if (zsh && peek_operator("(") && source_.substr(peek().span.end, 1) != ")") {
            unexpected(peek(), "'()'");
        }
        expect_operator("(");
        expect_operator(")", Keywords::Ignore);
    }
    if (zsh && name && peek_operator(";")) {
        next();
    }
    skip_newlines();
    const Token& body = peek();
    if (zsh && keyword && name &&
        ((resume_ == nullptr && body.kind == TokenKind::End) || peek_keyword("}"))) {
        auto& empty = function.children.emplace_back();
        empty.kind = CommandKind::Group;
        empty.lists.emplace_back();
        empty.span = {body.span.begin, body.span.begin};
        function.span = {begin, body.span.begin};
        return function;
    }
    const bool compact_brace = rules_.compact_function_body && body.kind == TokenKind::Word &&
                               body.literal && body.text.size() > 1 && body.text.front() == '{';
    const bool compound = compact_brace || at_zsh_group() ||
                          (body.kind == TokenKind::Operator && body.text == "(") ||
                          (body.kind == TokenKind::Word && body.literal &&
                           (is_one_of(body.text, {"{", "if", "while", "until", "for", "case"}) ||
                            (rules_.select_loop && body.text == "select") ||
                            (rules_.double_bracket_test && body.text == "[[")));

    if (!compound && !rules_.simple_function_body) {
        unexpected(body, "a compound command for the function body");
    }
    const bool was_compact_brace = compact_function_brace_body_;
    const bool was_function_group = function_body_group_;
    if (compact_brace) {
        const size_t opening = body.span.begin;
        pos_ = opening + 1;
        peeked_.reset();
        compact_function_brace_body_ = true;
        Token open;
        open.kind = TokenKind::Word;
        open.text = "{";
        open.literal = true;
        open.span = {opening, opening + 1};
        open.word.span = open.span;
        WordPart part;
        part.kind = WordPartKind::Literal;
        part.span = open.span;
        open.word.parts.push_back(std::move(part));
        peeked_ = std::move(open);
    }
    function_body_group_ = true;
    try {
        function.children.push_back(parse_command());
    } catch (...) {
        compact_function_brace_body_ = was_compact_brace;
        function_body_group_ = was_function_group;
        throw;
    }
    compact_function_brace_body_ = was_compact_brace;
    function_body_group_ = was_function_group;
    function.span = {begin, function.children.back().span.end};
    if (!name) {
        while (peek().kind == TokenKind::Word && !peek_keyword("}") && !at_redirection()) {
            function.words.push_back(next().word);
            function.span.end = function.words.back().span.end;
        }
        parse_trailing_redirections(function);
    }
    return function;
}

Command Parser::parse_dialect_block(size_t begin, const Token& name) {
    const auto dialect = config::parse_shell_dialect(name.text);
    if (!name.literal || !dialect) {
        fail("invalid dialect in cjshopt block", name.span.begin);
    }
    Command block;
    block.kind = CommandKind::Dialect;
    block.name = name.text;
    block.span.begin = begin;
    pos_ = next().span.begin + 1;
    {
        const RestoreValue<GrammarRules> restore_rules{rules_, rules_};
        const RestoreFlag restore_braces{compact_function_brace_body_,
                                         std::exchange(compact_function_brace_body_, false)};
        const auto target = grammar_rules(*dialect, false);
        rules_ = rules_.runtime_extensions ? with_runtime_extensions(target) : target;
        block.lists.push_back(parse_list(false));
        block.span.end = expect_keyword("}");
    }
    parse_trailing_redirections(block);
    return block;
}

Command Parser::parse_subshell() {
    Command command;
    command.kind = CommandKind::Subshell;
    command.span.begin = next().span.begin;
    command.lists.push_back(parse_compound_list(")"));
    command.span.end = expect_operator(")");
    return command;
}

bool Parser::at_zsh_group() {
    return rules_.zsh_groups && peek().kind == TokenKind::Word &&
           source_[peek().span.begin] == '{' && !at_redirection();
}

Command Parser::parse_group(bool allow_always) {
    Command command;
    command.kind = CommandKind::Group;
    command.span.begin = next().span.begin;
    const bool zsh = rules_.zsh_groups;
    const bool previous = compact_function_brace_body_;
    if (zsh) {
        pos_ = command.span.begin + 1;
        compact_function_brace_body_ = true;
    }
    command.lists.push_back(parse_compound_list("}"));
    compact_function_brace_body_ = previous;
    // A completeness check can wait for } without throwing on every line of a function.
    if (resume_ != nullptr && peek().kind == TokenKind::End) {
        open_group_ = true;
        command.span.end = pos_;
        return command;
    }
    command.span.end = expect_keyword("}");
    if (zsh && allow_always && peek_keyword("always")) {
        next();
        skip_newlines();
        if (!at_zsh_group()) {
            unexpected(peek(), "'{'");
        }
        pos_ = next().span.begin + 1;
        compact_function_brace_body_ = true;
        command.lists.push_back(parse_compound_list("}"));
        compact_function_brace_body_ = previous;
        command.span.end = expect_keyword("}");
    }
    return command;
}

Command Parser::begin_keyword_command(CommandKind kind) {
    Command command;
    command.kind = kind;
    command.span.begin = next().span.begin;
    opener_offsets_.push_back(command.span.begin);
    return command;
}

Command Parser::parse_if() {
    const size_t opener_count = opener_offsets_.size();
    Command command = begin_keyword_command(CommandKind::If);
    // A completeness check does not read the branches before the last elif again.
    const size_t key = command.span.begin;
    if (!resume_at(key, ResumeKind::IfBranches)) {
        if (peek_keyword("then")) {
            fail("if missing condition expression", peek().span.begin);
        }
        command.lists.push_back(parse_compound_list("then"));
        if (rules_.short_loops && !peek_keyword("then")) {
            while (at_zsh_group()) {
                parse_short_body(command);
                if (peek_keyword("else")) {
                    next();
                    skip_newlines();
                    if (!at_zsh_group()) {
                        unexpected(peek(), "'{'");
                    }
                    parse_short_body(command);
                } else if (peek_keyword("elif")) {
                    next();
                    command.lists.push_back(parse_compound_list("then"));
                    continue;
                }
                opener_offsets_.resize(opener_count);
                return command;
            }
            parse_short_body(command);
            opener_offsets_.resize(opener_count);
            return command;
        }
        expect_keyword("then");
        command.lists.push_back(parse_compound_list("fi"));
    }
    while (peek_keyword("elif")) {
        next();
        command.lists.push_back(parse_compound_list("then"));
        expect_keyword("then");
        command.lists.push_back(parse_compound_list("fi"));
        if (peek_keyword("elif")) {
            save_resume_after_continuation(key, ResumeKind::IfBranches,
                                           command.lists.back().span.end);
        }
    }
    if (peek_keyword("else")) {
        next();
        command.lists.push_back(parse_compound_list("fi"));
    }
    command.span.end = expect_keyword("fi");
    opener_offsets_.resize(opener_count);
    return command;
}

void Parser::parse_short_body(Command& command) {
    if (at_zsh_group()) {
        auto body = parse_group(false);
        command.span.end = body.span.end;
        command.lists.push_back(std::move(body.lists.front()));
        return;
    }
    auto& body = command.lists.emplace_back();
    auto& item = body.items.emplace_back();
    item.and_or = parse_and_or();
    body.span = item.span = item.and_or.span;
    command.span.end = body.span.end;
}

Command Parser::parse_repeat() {
    const size_t opener_count = opener_offsets_.size();
    Command command = begin_keyword_command(CommandKind::Repeat);
    if (peek().kind != TokenKind::Word) {
        unexpected(peek(), "a repetition count");
    }
    command.words.push_back(next().word);
    if (peek_operator(";")) {
        next();
    }
    skip_newlines();
    parse_do_group(command);
    opener_offsets_.resize(opener_count);
    return command;
}

void Parser::parse_do_group(Command& command) {
    if (!peek_keyword("do") && (at_zsh_group() || rules_.short_loops ||
                                (command.kind == CommandKind::Repeat && rules_.short_repeat))) {
        parse_short_body(command);
        return;
    }
    if (rules_.brace_loop_body && command.kind != CommandKind::While &&
        command.kind != CommandKind::Until && peek_keyword("{")) {
        next();
        command.lists.push_back(parse_compound_list("}"));
        command.span.end = expect_keyword("}");
        return;
    }
    if (!peek_keyword("do")) {
        if (rules_.require_for_separator) {
            unexpected(peek(), "'do'");
        }
        const std::string kind = command.kind == CommandKind::Select ? "select"
                                 : command.kind == CommandKind::For  ? "for"
                                                                     : "loop";
        fail("'" + kind + "' statement missing 'do' keyword", peek().span.begin);
    }
    expect_keyword("do");
    command.lists.push_back(parse_compound_list("done"));
    if (peek().kind == TokenKind::End) {
        const std::string kind = command.kind == CommandKind::Select ? "select"
                                 : command.kind == CommandKind::For  ? "for"
                                                                     : "loop";
        const bool conditional_loop =
            command.kind == CommandKind::While || command.kind == CommandKind::Until;
        fail(conditional_loop ? "'" + kind + "' statement missing 'done'"
                              : "'" + kind + "' statement missing closing 'done'",
             peek().span.begin);
    }
    command.span.end = expect_keyword("done");
}

Command Parser::parse_loop(CommandKind kind) {
    const size_t opener_count = opener_offsets_.size();
    Command command = begin_keyword_command(kind);
    if (peek_keyword("do")) {
        fail("loop missing condition expression", peek().span.begin);
    }
    command.lists.push_back(parse_compound_list("do"));
    parse_do_group(command);
    opener_offsets_.resize(opener_count);
    return command;
}

Command Parser::parse_for(CommandKind kind) {
    const bool zsh = rules_.zsh_loops;
    const bool foreach = zsh && peek_keyword("foreach");
    const size_t opener_count = opener_offsets_.size();
    Command command = begin_keyword_command(kind);
    if (resume_at(command.span.begin, ResumeKind::ForWords)) {
        // A completeness check jumps over the words before the last continuation.
        command.has_in = true;
        read_for_words(command);
        skip_newlines();
        parse_do_group(command);
        opener_offsets_.resize(opener_count);
        return command;
    }

    if (kind == CommandKind::For && peek_operator("(") &&
        paren_at(peek().span.end) != std::string_view::npos) {
        if (!rules_.arithmetic_command) {
            not_available("the for (( )) loop", peek().span.begin);
        }
        const Token open = next();
        const size_t begin = paren_at(open.span.end) + 1;
        pos_ = begin;
        std::vector<WordPart> expansions;
        if (!scan_arithmetic(&expansions)) {
            fail("unterminated arithmetic for loop: missing '))'", open.span.begin);
        }
        command.kind = CommandKind::ArithmeticFor;
        const size_t end = source_.rfind(')', pos_ - 2);
        command.words.push_back({{begin, end}, {}});
        size_t expansion = 0;
        size_t nested_parens = 0;
        for (size_t i = begin; i < end;) {
            if (expansion < expansions.size() && expansions[expansion].span.begin == i) {
                i = expansions[expansion].span.end;
                command.words.back().parts.push_back(std::move(expansions[expansion++]));
                continue;
            }
            const char ch = source_[i];
            if (ch == '(') {
                ++nested_parens;
            } else if (ch == ')') {
                --nested_parens;
            } else if (ch == ';' && nested_parens == 0) {
                command.words.back().span.end = i;
                command.words.push_back({{i + 1, end}, {}});
            }
            ++i;
        }
        if (command.words.size() != 3) {
            fail("invalid C-style loop header: expected two semicolons", open.span.begin);
        }
        if (peek_operator(";")) {
            next();
        }
        skip_newlines();
        if (!rules_.short_loops && peek().kind == TokenKind::Word && !peek_keyword("do") &&
            !peek_keyword("{")) {
            fail("invalid C-style loop header: unexpected text after '))'", peek().span.begin);
        }
        parse_do_group(command);
        opener_offsets_.resize(opener_count);
        return command;
    }

    const Token name = next();
    if (name.kind != TokenKind::Word) {
        unexpected(name, "a loop variable");
    }
    if (rules_.reject_in_loop_variable && name.literal && name.text == "in") {
        fail("unexpected 'in' where a loop variable was expected", name.span.begin);
    }
    if (!name.literal || !is_valid_identifier(name.text)) {
        fail("invalid loop variable '" +
                 std::string(source_.substr(name.span.begin, name.span.end - name.span.begin)) +
                 "'",
             name.span.begin);
    }
    command.name = std::string(name.text);  // without line continuations
    if (zsh && kind == CommandKind::For) {
        while (peek().kind == TokenKind::Word && peek().literal &&
               is_valid_identifier(peek().text) && !peek_keyword("in") && !peek_keyword("do")) {
            command.additional_loop_names.emplace_back(next().text);
        }
    }

    if (zsh && peek_operator("(")) {
        next();
        command.has_in = true;
        skip_newlines();
        while (peek().kind == TokenKind::Word) {
            command.words.push_back(next().word);
            reject_array_literal(command.words.back());
            skip_newlines();
        }
        if (!peek_operator(")")) {
            unexpected(peek(), "')'");
        }
        next();
        if (peek_operator(";")) {
            next();
        }
    } else if (peek_operator(";")) {
        next();
    } else {
        skip_newlines();
        if (peek_keyword("in")) {
            next();
            command.has_in = true;
            read_for_words(command);
        } else if (!zsh && peek().kind == TokenKind::Word && !peek_keyword("do")) {
            unexpected(peek(), "'do'");
        }
    }
    skip_newlines();
    if (foreach) {
        command.lists.push_back(parse_compound_list("end"));
        command.span.end = expect_keyword("end");
    } else {
        parse_do_group(command);
    }
    opener_offsets_.resize(opener_count);
    return command;
}

void Parser::read_for_words(Command& command) {
    while (peek().kind == TokenKind::Word) {
        if (!rules_.require_for_separator && peek_keyword("do") && !command.words.empty()) {
            fail("'" + std::string(command.kind == CommandKind::Select ? "select" : "for") +
                     "' statement missing 'do' keyword",
                 command.span.begin);
        }
        command.words.push_back(next().word);
        reject_array_literal(command.words.back());
        save_resume_after_continuation(command.span.begin, ResumeKind::ForWords,
                                       command.words.back().span.end);
    }
    if (!rules_.require_for_separator && peek().kind == TokenKind::End) {
        const std::string kind = command.kind == CommandKind::Select ? "select" : "for";
        fail("'" + kind + "' statement missing 'do' keyword", command.span.begin);
    }
    if (peek_operator(";")) {
        next();
    } else if (peek().kind != TokenKind::Newline) {
        unexpected(peek(), rules_.require_for_separator ? "" : "'do'");
    }
}

Command Parser::parse_case() {
    const size_t opener_count = opener_offsets_.size();
    Command command = begin_keyword_command(CommandKind::Case);
    Token subject = next();
    if (subject.kind != TokenKind::Word) {
        unexpected(subject, "a word after 'case'");
    }
    reject_array_literal(subject.word);
    command.words.push_back(std::move(subject.word));
    skip_newlines();
    // Zsh accepts { and } in place of in and esac.
    const bool braces = at_zsh_group();
    const std::string_view closer = braces ? "}" : "esac";
    const RestoreFlag restore_compact{compact_function_brace_body_, compact_function_brace_body_};
    if (braces) {
        pos_ = next().span.begin + 1;
        compact_function_brace_body_ = true;
    } else {
        expect_keyword("in");
    }
    // A saved item can end before a blank or comment on the next line.
    const size_t key = command.span.begin;
    (void)resume_at(key, ResumeKind::CaseItems);
    const size_t before_newlines = peek().span.begin;
    skip_newlines();
    save_resume_after_continuation(key, ResumeKind::CaseItems, before_newlines);
    while (!peek_keyword(closer)) {
        if (peek().kind == TokenKind::End) {
            fail("'case' statement missing '" + std::string(closer) + "'", command.span.begin);
        }
        CaseItem item;
        const bool zsh = rules_.pattern_syntax;
        const bool previous_glob = allow_zsh_glob_word_;
        if (zsh) {
            // The first parenthesis can start a group inside a longer pattern.
            // Read the whole word before deciding whether it delimits the case item.
            pos_ = peek().span.begin;
            peeked_.reset();
            allow_zsh_glob_word_ = true;
            const auto& first = peek();
            if (first.kind == TokenKind::Word && first.word.parts.size() == 1 &&
                first.word.parts.front().kind == WordPartKind::ExtendedGlob &&
                source_.substr(first.span.end, 1) != ")" &&
                source_.substr(first.span.end, 1) != "|") {
                pos_ = first.span.begin + 1;
                peeked_.reset();
            }
        } else if (peek_operator("(")) {
            next();
        }
        for (;;) {
            Token pattern = next();
            if (rules_.repeat_case_word && pattern.kind != TokenKind::Word) {
                pattern.word.span = last_word_;
                pattern.word.parts.emplace_back().span = last_word_;
            } else if (pattern.kind != TokenKind::Word) {
                unexpected(pattern, "a pattern or '" + std::string(closer) + "'");
            }
            reject_array_literal(pattern.word);
            item.patterns.push_back(std::move(pattern.word));
            if (!peek_operator("|")) {
                break;
            }
            next();
        }
        expect_operator(")", Keywords::Ignore);
        allow_zsh_glob_word_ = previous_glob;
        item.body = std::make_shared<List>(parse_list(false));
        if (peek().kind == TokenKind::Operator && is_case_terminator(peek().text)) {
            const Token terminator = next();
            item.terminator = std::string(terminator.text);
            skip_newlines();
            (void)peek();
            save_resume_after_continuation(key, ResumeKind::CaseItems, terminator.span.end);
        } else if (!peek_keyword(closer)) {
            unexpected(peek(), "';;' or '" + std::string(closer) + "'");
        }
        command.items.push_back(std::move(item));
    }
    command.span.end = next().span.end;
    opener_offsets_.resize(opener_count);
    return command;
}

Command Parser::parse_test() {
    Command command;
    command.kind = CommandKind::Test;
    command.span.begin = next().span.begin;
    // In [[ ]], a=(x) is a word or a regular expression, not an array.
    struct DoubleBracketScope {
        bool& in_bracket;
        bool& expect_pattern;
        bool prev_in_bracket;
        bool prev_expect_pattern;
        DoubleBracketScope(bool& bracket, bool& pattern)
            : in_bracket(bracket),
              expect_pattern(pattern),
              prev_in_bracket(bracket),
              prev_expect_pattern(pattern) {
            in_bracket = true;
            expect_pattern = false;
        }
        ~DoubleBracketScope() {
            in_bracket = prev_in_bracket;
            expect_pattern = prev_expect_pattern;
        }
    } scope(in_double_bracket_, expect_test_pattern_);
    const bool in_regex_group = std::exchange(in_regex_group_, false);
    const Token end = parse_condition(command);
    in_regex_group_ = in_regex_group;
    if (!is_condition_end(end)) {
        unexpected(end, "']]'");
    }
    command.span.end = end.span.end;
    return command;
}

bool Parser::is_condition_end(const Token& token) {
    return token.kind == TokenKind::Word && token.literal && token.text == "]]";
}

Parser::Token Parser::next_after_newlines() {
    skip_newlines();
    return next();
}

// Read the terms of a condition into the words of COMMAND. Return the token after them.
Parser::Token Parser::parse_condition(Command& command) {
    for (;;) {
        Token token = parse_condition_term(command);
        if (token.kind != TokenKind::Operator || (token.text != "&&" && token.text != "||")) {
            return token;
        }
        add_condition_word(command, std::move(token));
    }
}

void Parser::add_condition_word(Command& command, Token token) {
    // Operator spans distinguish shell syntax from equal text in an operand.
    token.word.span = token.span;
    command.words.push_back(std::move(token.word));
}

Parser::Token Parser::parse_condition_term(Command& command) {
    const auto is_operator = [](const Token& token, std::string_view text) {
        return token.kind == TokenKind::Operator && token.text == text;
    };
    expect_test_pattern_ = false;
    Token first = next_after_newlines();
    while (first.kind == TokenKind::Word && first.literal && first.text == "!") {
        add_condition_word(command, std::move(first));
        first = next_after_newlines();
    }
    if (is_operator(first, "(")) {
        const DepthGuard guard = enter(first.span.begin);
        add_condition_word(command, std::move(first));
        Token close = parse_condition(command);
        if (!is_operator(close, ")")) {
            unexpected(close, "')'");
        }
        add_condition_word(command, std::move(close));
        return next_after_newlines();
    }
    if (first.kind != TokenKind::Word || is_condition_end(first)) {
        unexpected(first, "a condition");
    }
    const bool unary = first.literal && is_condition_unary_operator(first.text);
    add_condition_word(command, std::move(first));
    Token second = next();
    if (!unary) {
        if (is_condition_end(second) || is_operator(second, "&&") || is_operator(second, "||") ||
            is_operator(second, ")")) {
            return second;
        }
        const bool binary = second.kind == TokenKind::Operator
                                ? second.text == "<" || second.text == ">"
                                : second.kind == TokenKind::Word && second.literal &&
                                      is_condition_binary_operator(second.text);
        if (!binary) {
            unexpected(second, "a binary operator");
        }
        const bool regular_expression = second.text == "=~";
        expect_test_pattern_ = second.text.find('=') != std::string_view::npos &&
                               (!regular_expression || !rules_.zsh_regex);
        add_condition_word(command, std::move(second));
        second = regular_expression ? next_regular_expression() : next();
        expect_test_pattern_ = false;
    }
    if (second.kind != TokenKind::Word || is_condition_end(second)) {
        unexpected(second, "an operand");
    }
    add_condition_word(command, std::move(second));
    return next_after_newlines();
}

// Read a regular expression as one word. It can contain | and balanced parentheses, and a
// blank or an operator inside the parentheses. The text between its parts is literal.
Parser::Token Parser::next_regular_expression() {
    Token result = next();
    const bool zsh_regex = rules_.zsh_regex;
    const auto starts_part = [this, zsh_regex](const Token& token) {
        return token.kind == TokenKind::Word ||
               (token.kind == TokenKind::Operator &&
                (token.text == "(" || (!zsh_regex && is_one_of(token.text, {"|", "||"}))));
    };
    if (!starts_part(result) || is_condition_end(result)) {
        return result;
    }
    std::vector<WordPart> parts;
    // Add the text of an operator or a blank as literal parts, without line continuations.
    const auto add_literal = [&](size_t begin, size_t end) {
        while (begin < end) {
            const size_t stop = std::min(source_.find("\\\n", begin), end);
            if (stop > begin) {
                WordPart part;
                part.span = {begin, stop};
                parts.push_back(std::move(part));
            }
            begin = stop + 2;
        }
    };
    const auto add_token = [&](Token& token) {
        if (token.kind == TokenKind::Word) {
            std::move(token.word.parts.begin(), token.word.parts.end(), std::back_inserter(parts));
        } else {
            add_literal(token.span.begin, token.span.end);
        }
    };
    add_token(result);
    size_t depth = result.kind == TokenKind::Operator && result.text == "(" ? 1 : 0;
    result.kind = TokenKind::Word;
    result.literal = false;
    for (;;) {
        in_regex_group_ = depth != 0;
        if (depth == 0 && (peek().span.begin != result.span.end || !starts_part(peek()))) {
            break;
        }
        Token part = next();
        in_regex_group_ = false;
        if (part.kind == TokenKind::End) {
            unexpected(part, "')'");
        }
        if (zsh_regex && depth != 0 && part.kind == TokenKind::Operator &&
            !is_one_of(part.text, {"(", ")", "|", "||"})) {
            unexpected(part, "a regular expression");
        }
        if (part.kind == TokenKind::Operator && part.text == "(") {
            ++depth;
        } else if (part.kind == TokenKind::Operator && part.text == ")") {
            --depth;
        }
        add_literal(result.span.end, part.span.begin);
        add_token(part);
        result.span.end = part.span.end;
    }
    result.word.parts = std::move(parts);
    return result;
}

std::optional<Command> Parser::parse_arithmetic_command() {
    Token open = std::move(*peeked_);
    peeked_.reset();
    WordPart expression;
    expression.kind = WordPartKind::Arithmetic;
    if (try_arithmetic(open.span.begin, paren_at(open.span.end) + 1, true,
                       &std::get<WordPart::Parts>(expression.payload))) {
        Command command;
        command.kind = CommandKind::Arithmetic;
        command.span = expression.span = {open.span.begin, pos_};
        command.words.push_back({expression.span, {std::move(expression)}});
        return command;
    }
    // Not arithmetic: read (( ... ) ... ) again as nested subshells.
    pos_ = open.span.end;
    peeked_ = std::move(open);
    return std::nullopt;
}

namespace {

// True when an unquoted here-document line ends with a line continuation: an odd
// number of backslashes before the newline.
bool ends_with_continuation(std::string_view text, bool quoted) {
    if (quoted || text.empty() || text.back() != '\n') {
        return false;
    }
    size_t backslashes = 0;
    while (backslashes + 1 < text.size() && text[text.size() - 2 - backslashes] == '\\') {
        ++backslashes;
    }
    return backslashes % 2 == 1;
}

}  // namespace

bool CompletenessCheck::complete(std::string_view text, const GrammarRules& rules) {
    if (rules_ && !same_grammar(*rules_, rules)) {
        reset();
    }
    rules_ = rules;
    // Inside an open here-document body, only the delimiter line can end the body.
    if (open_document_ && text.size() > open_document_->size) {
        OpenDocument& open = *open_document_;
        const HereDocument& body = open.bodies[open.index];
        std::string_view line = text.substr(open.size);
        if (line.find('\n') == line.size() - 1) {
            const bool continued = ends_with_continuation(line, body.quoted);
            line.remove_suffix(continued ? 2 : 1);
            if (continued) {
                if (!open.partial_line) {
                    open.partial_line.emplace();
                }
                open.partial_line->append(line);
                open.size = text.size();
                return false;
            }
            if (open.partial_line) {
                open.partial_line->append(line);
                line = *open.partial_line;
            }
            if (body.strip_tabs) {
                line.remove_prefix(std::min(line.find_first_not_of('\t'), line.size()));
            }
            const bool delimiter = line == body.delimiter;
            open.partial_line.reset();
            if (!delimiter || ++open.index < open.bodies.size()) {
                open.size = text.size();
                return false;
            }
        }
    }
    open_document_.reset();
    Parser parser(text, with_runtime_extensions(rules));
    parser.resume_ = &resume_;
    empty_ = true;
    try {
        while (parser.next_complete_command()) {
            empty_ = false;
        }
    } catch (const SyntaxError& error) {
        empty_ = false;
        // An error before the end of the text stays when more lines come. An
        // unexpected newline is such an error, also when it ends the text.
        const bool stays = parser.pos_ < text.size() || parser.newline_error_ == error.offset();
        // A resume point can split an operator across a line continuation, as in
        // |\<newline>|. Read the whole text again before such an error decides.
        if (stays && !fresh_parse_) {
            resume_ = {};
            fresh_parse_ = true;
            const bool result = complete(text, rules);
            fresh_parse_ = false;
            return result;
        }
        // A trailing continuation means the parser can still correct this error.
        return stays && parser.continuation_end_ != text.size();
    }
    if (parser.open_group_) {
        return false;
    }
    if (parser.open_here_document_) {
        if (!parser.open_bodies_.empty() && !text.empty() && text.back() == '\n') {
            open_document_ = OpenDocument{text.size(), std::move(parser.open_bodies_), 0,
                                          std::move(parser.open_body_line_)};
        }
        return false;
    }
    // A line continuation at the end joins the next line to this one.
    return parser.continuation_end_ != text.size();
}

List parse_program(std::string_view source, const GrammarRules& rules) {
    Parser parser(source, rules);
    List program;
    program.span = {0, source.size()};
    while (auto command = parser.next_complete_command()) {
        append_items(program, std::move(*command));
    }
    return program;
}

}  // namespace syntax
