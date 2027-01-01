/*
  syntax_parser.h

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

#ifndef CJSH_CORE_SRC_PARSING_SYNTAX_PARSER_H
#define CJSH_CORE_SRC_PARSING_SYNTAX_PARSER_H

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "grammar_rules.h"
#include "syntax_tree.h"

namespace syntax {

struct ArrayElementKey {
    size_t close;   // the offset of ]
    size_t equals;  // the offset of =
};

std::optional<ArrayElementKey> array_element_key(const Word& element, std::string_view source);

// Copy the word parts before the source offset. Gaps between parts contain line continuations.
std::string join_word_prefix(const Word& word, std::string_view source, size_t end);

struct SubstitutionError;

struct UnexpectedToken {
    Span span;
    std::string symbol;  // The normalized operator or keyword. Ordinary words have no symbol.
    bool redirection = false;
};

class SyntaxError : public std::runtime_error {
   public:
    SyntaxError(const std::string& message, size_t offset, const std::string& expected = {},
                size_t opener_offset = static_cast<size_t>(-1),
                std::shared_ptr<const SubstitutionError> substitution = {})
        : std::runtime_error(message),
          token_{{offset, offset}, {}},
          expected_(expected),
          opener_offset_(opener_offset),
          substitution_(std::move(substitution)) {
    }
    SyntaxError(const std::string& message, UnexpectedToken token, const std::string& expected,
                size_t opener_offset)
        : std::runtime_error(message),
          token_(std::move(token)),
          expected_(expected),
          opener_offset_(opener_offset) {
    }
    size_t offset() const {
        return token_.span.begin;
    }
    size_t token_size() const {
        return token_.span.end - token_.span.begin;
    }
    const UnexpectedToken& token() const {
        return token_;
    }
    const std::string& expected() const {
        return expected_;
    }
    size_t opener_offset() const {
        return opener_offset_;
    }
    const SubstitutionError* substitution() const {
        return substitution_.get();
    }

   private:
    UnexpectedToken token_;
    std::string expected_;
    size_t opener_offset_;
    std::shared_ptr<const SubstitutionError> substitution_;
};

// A backquote has its own input. Escapes can change both the bytes and the line numbers.
struct SubstitutionError {
    std::string source;
    SyntaxError cause;
};

// The grammar rejected the input. The text executor must not reinterpret it.
class FatalSyntaxError : public SyntaxError {
   public:
    using SyntaxError::SyntaxError;
};

// The interrupt check returned true. The parse stopped before the end of the input.
class ParseInterrupted : public std::runtime_error {
   public:
    ParseInterrupted() : std::runtime_error("parse interrupted") {
    }
};

// The here-documents that wait for their bodies, in order. A copy shares the list,
// so a resume point saves and restores it in constant time. Only an append to a
// list that another copy already made longer copies the elements.
class PendingDocuments {
   public:
    using Item = std::shared_ptr<HereDocument>;

    size_t size() const {
        return size_;
    }
    bool empty() const {
        return size_ == 0;
    }
    const Item& operator[](size_t index) const {
        return (*items_)[index];
    }
    const Item& back() const {
        return (*items_)[size_ - 1];
    }
    void push_back(Item item) {
        if (!items_) {
            items_ = std::make_shared<std::vector<Item>>();
        } else if (items_->size() != size_) {
            items_ = std::make_shared<std::vector<Item>>(
                items_->begin(), items_->begin() + static_cast<std::ptrdiff_t>(size_));
        }
        items_->push_back(std::move(item));
        ++size_;
    }
    void append(const PendingDocuments& other) {
        for (size_t i = 0; i < other.size(); ++i) {
            push_back(other[i]);
        }
    }
    // Keep only the first count elements.
    void truncate(size_t count) {
        size_ = std::min(size_, count);
    }
    void clear() {
        *this = {};
    }

   private:
    std::shared_ptr<std::vector<Item>> items_;
    size_t size_ = 0;
};

// The places where a completeness check starts to read again. Each key is an offset
// and a kind (list, and-or list, pipeline, simple command, or for word list). Each
// value is the offset after the last line of that construct that more text cannot
// change.
struct ResumePoints {
    std::unordered_map<size_t, size_t> offsets;
    // For a simple command: its first word, and one entry for its assignments and one
    // for its redirections, when it has them. They decide how the next words read.
    std::unordered_map<size_t, Command> commands;
    // The here-documents that wait for their bodies at each resume offset.
    std::unordered_map<size_t, PendingDocuments> pending;
};

// The commands of a prompt template. The template has one character for each prompt escape,
// but the commands in it need the text of some escapes.
class TemplateCommands {
   public:
    virtual ~TemplateCommands() = default;
    // The command text from the template offset BEGIN to the end of the template.
    virtual std::string text(size_t begin) const = 0;
    // The template offset of END, which is an offset in text(BEGIN).
    virtual size_t template_offset(size_t begin, size_t end) const = 0;
};

// One lexer and recursive-descent parser for the shell grammar. Each byte of the
// source is read a constant number of times, except that a $(( that is not
// arithmetic is read again as a command substitution.
class Parser {
   public:
    using InterruptCheck = std::function<bool()>;

    Parser(std::string_view source, GrammarRules rules, InterruptCheck interrupted = {});

    // Parse the next complete command: the list up to the next unquoted newline,
    // with the bodies of its here-documents. Return std::nullopt at the end of the
    // source. Throw SyntaxError or ParseInterrupted.
    std::optional<List> next_complete_command();

    // Read one unquoted here-document body after joining its continued lines.
    // With PROMPT_TEMPLATE, backquotes follow the quote rules of TemplateQuotes.
    // COMMANDS gives the text of the command substitutions in the template.
    Word here_document_word(bool prompt_template = false,
                            const TemplateCommands* commands = nullptr);

    // Read the whole source as words that DELIMITERS separate. Quotes, escapes, and
    // expansions keep their meaning. Every other character is literal.
    std::vector<Word> word_list(std::string_view delimiters);

    // Only dollar expansions in the prompt template contain shell syntax.
    std::vector<WordPart> prompt_expansions();

    // The 1-based line number of a source offset.
    size_t line_of(size_t offset) const;

    // The offset where the text of the next complete command starts. After
    // next_complete_command, it is after the newline and here-document bodies
    // of the command.
    size_t offset() const {
        return peeked_ ? peeked_->span.begin : pos_;
    }

    // The number of calls to the interrupt check.
    size_t interrupt_checks() const {
        return interrupt_checks_;
    }

    // Read the source as tokens with a tolerant lexer. Unclosed quotes and
    // substitutions end at the end of the source. The dialect rules decide how
    // the lexer reads an extension, and give no error. Do not throw.
    static WordScan scan(std::string_view source, const GrammarRules& rules,
                         bool keep_tokens = true);

    // Read an unquoted here-document body with the tolerant lexer. Return the regions of
    // its expansions, with offsets of the body.
    static std::vector<Region> scan_here_document(std::string_view body, const GrammarRules& rules);

   private:
    friend class CompletenessCheck;

    enum class TokenKind : std::uint8_t {
        Word,
        Operator,
        Newline,
        End
    };

    struct Token {
        TokenKind kind = TokenKind::End;
        int fd = -1;
        Span span;
        std::string_view text;  // the operator, or the text of a word without quotes
        bool literal = false;   // the word has only unquoted characters
        Word word;
    };

    // Decrements the nesting depth at the end of a scope.
    struct DepthGuard {
        size_t* depth;
        DepthGuard(const DepthGuard&) = delete;
        DepthGuard& operator=(const DepthGuard&) = delete;
        ~DepthGuard() {
            --*depth;
        }
    };

    Parser(std::string_view source, const GrammarRules& rules, InterruptCheck interrupted,
           size_t depth);

    // Lexer.
    const Token& peek();
    Token next();
    Token lex();
    int take_descriptor_prefix();
    void tick();
    void check_interrupt();
    void skip_blanks();
    size_t skip_continuations(size_t pos) const;
    size_t paren_at(size_t pos) const;
    std::string_view match_operator(size_t& end);
    void finish_word(Word& word) const;
    Word scan_word();
    size_t compact_literal_end(size_t begin, size_t& braces) const;
    void scan_word_discard_ast(Token& token);
    bool after_assignment_operator(size_t begin, size_t literal_end) const;
    bool at_zsh_glob_group() const;
    bool at_zsh_qualifier(size_t begin) const;
    size_t skip_expansion_group(size_t begin) const;
    // Find the ] of a subscript. Outside an array literal, = or += must follow it on the same line.
    std::optional<size_t> find_subscript_close(size_t open_bracket, bool array_element) const;
    static void append_literal(Word& word, size_t begin, size_t end);
    WordPart scan_single_quoted(size_t begin, WordPartKind kind);
    WordPart scan_double_quoted();
    std::optional<WordPart> scan_dollar(bool in_double_quotes);
    void scan_nested_construct(std::vector<WordPart>& parts, bool in_double_quotes);
    WordPart scan_braced_parameter(size_t begin, size_t body, bool in_double_quotes);
    bool try_arithmetic(size_t begin, size_t body, bool command,
                        std::vector<WordPart>* parts = nullptr);
    bool scan_arithmetic(std::vector<WordPart>* parts = nullptr, bool substitution = false);
    WordPart scan_backquote(bool in_double_quotes);
    WordPart scan_nested_list(size_t begin, size_t body_begin, WordPartKind kind);
    WordPart scan_nofork_substitution(size_t begin, size_t body_begin, bool reply_capture);
    // Read a command substitution of a template with SCAN, or return std::nullopt outside one.
    std::optional<WordPart> scan_template_command(size_t begin,
                                                  const std::function<WordPart(Parser&)>& scan);
    WordPart scan_array_literal(size_t begin);
    WordPart scan_extended_glob(size_t begin);
    void read_here_documents();
    bool read_here_document(HereDocument& document, std::optional<std::string>& partial_line);

    // Tolerant scan.
    void record(RegionKind kind, Span span, bool closed = true, bool literal = false);
    static void sort_regions(std::vector<Region>& regions);
    bool unterminated(const std::string& message, size_t begin);
    void add_here_document(std::string_view op, const Word& target);
    bool scan_tokens(std::vector<ScanToken>* tokens, bool substitution);

    // Parser.
    List parse_list(bool top_level);
    List parse_compound_list(std::string_view closer);
    AndOr parse_and_or();
    Pipeline parse_pipeline();
    Command parse_command();
    void parse_pipeline_tail(Pipeline& pipeline);
    Command parse_coprocess();
    bool at_compound_command();
    Command parse_simple_command(std::optional<Word> first = std::nullopt);
    bool is_assignment(const Word& word) const;
    void reject_array_literal(const Word& word) const;
    Redirection parse_redirection();
    void parse_trailing_redirections(Command& command);
    Command parse_dialect_block(size_t begin, const Token& name);
    Command parse_function(size_t begin, const Token* name, bool keyword,
                           std::vector<Word> names = {});
    Command parse_subshell();
    Command parse_group(bool allow_always = true);
    bool at_zsh_group();
    Command begin_keyword_command(CommandKind kind);
    Command parse_if();
    void parse_short_body(Command& command);
    Command parse_repeat();
    void parse_do_group(Command& command);
    Command parse_loop(CommandKind kind);
    Command parse_for(CommandKind kind);
    Command parse_case();
    Command parse_test();
    static bool is_condition_end(const Token& token);
    static void add_condition_word(Command& command, Token token);
    Token next_after_newlines();
    Token parse_condition(Command& command);
    Token parse_condition_term(Command& command);
    Token next_regular_expression();
    std::optional<Command> parse_arithmetic_command();
    void skip_newlines();
    bool peek_keyword(std::string_view keyword);
    bool peek_operator(std::string_view op);
    size_t expect_keyword(std::string_view keyword);
    enum class Keywords : std::uint8_t {
        Recognize,
        Ignore
    };
    size_t expect_operator(std::string_view op, Keywords keywords = Keywords::Recognize);
    bool at_list_end();
    bool at_redirection();
    [[noreturn]] void unexpected(const Token& token, const std::string& expected = {},
                                 Keywords keywords = Keywords::Recognize);
    [[noreturn]] void fail(const std::string& message, size_t offset,
                           std::shared_ptr<const SubstitutionError> substitution = {}) const;
    [[noreturn]] void not_available(const std::string& what, size_t offset) const;
    void check_posix_parameter(size_t begin, size_t body) const;
    DepthGuard enter(size_t offset);

    template <typename T>
    struct RestoreValue {
        T& value;
        T previous;
        ~RestoreValue() {
            value = previous;
        }
    };
    using RestoreFlag = RestoreValue<bool>;

    std::string_view source_;
    GrammarRules rules_;
    bool in_double_bracket_ = false;
    bool expect_test_pattern_ = false;
    bool allow_zsh_glob_word_ = false;
    bool in_regex_group_ = false;  // # is text inside the parentheses of a regular expression
    bool allow_assignment_subscript_spaces_ = false;
    bool literal_delimiter_ = false;
    // A continuation in $name joins the name, except in a word list, as in Bash.
    bool join_names_ = true;
    // In "${name-$'text'}", the operand decodes $'...'. In a here-document, a prompt, or a word
    // list, it stays literal, as in Bash.
    bool decode_quoted_operands_ = true;
    bool array_element_ = false;  // the next word is an element of an array literal
    bool compact_function_brace_body_ = false;
    bool nofork_body_ = false;  // the tokens are in the body of a ${ list; } substitution
    bool reserved_ok_ = false;  // in that body, a reserved word can be the next token
    bool function_body_group_ = false;
    bool open_group_ = false;
    // The text that ${name@P} expands is quoted, but it has no opening quote. A backquote
    // command removes the backslash of \" only inside double quotes that open in the text.
    // Double quotes open in a pattern, a replacement, a subscript, a slice, or arithmetic.
    // In another operand, such as the word of ${name:-word}, they stay inside the outer quotes.
    enum class TemplateQuotes : std::uint8_t {
        Off,     // the text is not a template
        Outer,   // a double quote does not open quotes
        Operand  // a double quote opens quotes
    };
    TemplateQuotes template_quotes_ = TemplateQuotes::Off;
    const TemplateCommands* template_commands_ = nullptr;
    class TemplateQuotesScope {
       public:
        TemplateQuotesScope(Parser& parser, TemplateQuotes quotes)
            : quotes_(parser.template_quotes_),
              saved_(std::exchange(parser.template_quotes_, quotes)) {
        }
        ~TemplateQuotesScope() {
            quotes_ = saved_;
        }
        TemplateQuotesScope(const TemplateQuotesScope&) = delete;
        TemplateQuotesScope& operator=(const TemplateQuotesScope&) = delete;

       private:
        TemplateQuotes& quotes_;
        TemplateQuotes saved_;
    };
    // The state inside an operand where a double quote opens quotes.
    TemplateQuotes operand_quotes() const {
        return template_quotes_ == TemplateQuotes::Off ? TemplateQuotes::Off
                                                       : TemplateQuotes::Operand;
    }
    bool too_deep_ = false;            // the input passed the nesting limit
    bool open_here_document_ = false;  // a here-document body ended at the end of the source
    InterruptCheck interrupted_;
    size_t pos_ = 0;
    size_t depth_ = 0;
    std::vector<size_t> opener_offsets_;
    size_t ticks_ = 0;
    size_t interrupt_checks_ = 0;
    std::optional<Token> peeked_;
    Span last_word_;
    PendingDocuments pending_here_documents_;
    std::unordered_set<size_t> not_arithmetic_;  // offsets of (( that are not arithmetic
    // A tolerant scan records regions here. A strict parse leaves it null.
    WordScan* scan_ = nullptr;
    // True inside scan_tokens so lexing skips WordPart AST heap allocations.
    bool discard_ast_ = false;
    std::unordered_set<size_t> not_list_;  // offsets of $( that the grammar did not accept
    // The regions of each backquote body, by the offset of the backquote. A retry of
    // an enclosing substitution reads the body again, so keep the first result.
    std::unordered_map<size_t, std::vector<Region>> backquote_regions_;
    // The text of literal words split by line continuations. A deque keeps each
    // string at the same address, so a token can keep a view of it.
    std::deque<std::string> joined_words_;
    // A completeness check reads these.
    enum class ResumeKind : std::uint8_t {
        List,
        AndOr,
        Pipeline,
        Command,
        ForWords,
        CaseItems,  // before the next item of a case
        IfBranches  // before an elif
    };
    bool resume_at(size_t offset, ResumeKind kind);
    bool save_resume(size_t offset, ResumeKind kind, size_t position,
                     const PendingDocuments& pending);
    bool save_resume_after_continuation(size_t offset, ResumeKind kind, size_t end);
    void read_for_words(Command& command);
    ResumePoints* resume_ = nullptr;
    // The here-documents that wait for their bodies at the end of the source, in order.
    // The first one ended at the end of the source, and the others have no body yet.
    std::vector<HereDocument> open_bodies_;
    std::optional<std::string> open_body_line_;
    mutable size_t continuation_end_ = 0;  // the offset after the last line continuation
    std::optional<size_t> newline_error_;  // the offset of an unexpected newline
};

// Tells when a text that grows one line at a time holds complete commands. Each
// check reads the new lines and jumps over the complete lines of each open list,
// so the total time stays linear in the text.
class CompletenessCheck {
   public:
    // True when the text holds only complete commands, or has a syntax error that
    // more input cannot correct. The text must start with the text of the last check.
    bool complete(std::string_view text, const GrammarRules& rules);

    // True when the text of the last check has no command, only blanks and comments.
    bool empty() const {
        return empty_;
    }

    // Forget the last text. Call this before the text of a new command.
    void reset() {
        resume_ = {};
        open_document_.reset();
    }

   private:
    ResumePoints resume_;
    bool fresh_parse_ = false;  // true while an error reads the text without resume points
    std::optional<GrammarRules> rules_;
    // After a check that ended inside a here-document body: the size of the text, the
    // here-documents that wait, and the index of the one that reads the next line. A
    // line that cannot end the last body needs no new parse.
    struct OpenDocument {
        size_t size = 0;
        std::vector<HereDocument> bodies;
        size_t index = 0;
        std::optional<std::string> partial_line;
    };
    std::optional<OpenDocument> open_document_;
    bool empty_ = true;
};

// Parse the whole source. Throw SyntaxError.
List parse_program(std::string_view source, const GrammarRules& rules);

}  // namespace syntax

#endif
