/*
  tree_word_values.cpp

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

#include <pwd.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstddef>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <iostream>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

#include "builtin.h"
#include "cjsh_filesystem.h"
#include "dialect_syntax.h"
#include "error_out.h"
#include "exec.h"
#include "flags.h"
#include "function_ref.h"
#include "grammar_rules.h"
#include "interpreter.h"
#include "interpreter_error.h"
#include "job_control.h"
#include "numeric_utils.h"
#include "parameter_utils.h"
#include "parser.h"
#include "parser_utils.h"
#include "pipeline_status_utils.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"
#include "string_utils.h"
#include "syntax_parser.h"
#include "syntax_tree.h"
#include "trap_command.h"
#include "tree_executor_internal.h"
#include "variable_manager.h"
#include "word_scanner.h"

using namespace cjsh::tree_detail;

namespace {

// A backquote body and a here-document body are copies of a part of their source text. When
// the aliases of the source text are expanded, the aliases of the copy are expanded, too.
class ExpandedAliasCopy {
   public:
    ExpandedAliasCopy(const char*& expanded_source, std::string_view source, std::string_view copy)
        : expanded_source_(expanded_source), previous_(expanded_source) {
        if (!copy.empty() && source.data() == expanded_source) {
            expanded_source_ = copy.data();
        }
    }
    ~ExpandedAliasCopy() {
        expanded_source_ = previous_;
    }
    ExpandedAliasCopy(const ExpandedAliasCopy&) = delete;
    ExpandedAliasCopy& operator=(const ExpandedAliasCopy&) = delete;

   private:
    const char*& expanded_source_;
    const char* previous_;
};

bool is_expansion_region(const syntax::Region& region, std::string_view text) {
    switch (region.kind) {
        case syntax::RegionKind::Parameter:
        case syntax::RegionKind::CommandSubstitution:
        case syntax::RegionKind::Backquote:
        case syntax::RegionKind::ProcessSubstitution:
            return true;
        case syntax::RegionKind::Arithmetic:
            // The (( )) command is literal text. Only $(( )) expands.
            return text[region.span.begin] == '$';
        default:
            return false;
    }
}

[[noreturn]] void throw_unclosed_expansion(const syntax::Region& region) {
    switch (region.kind) {
        case syntax::RegionKind::Parameter:
            throw syntax::SyntaxError("unterminated parameter expansion: missing '}'",
                                      region.span.begin);
        case syntax::RegionKind::Backquote:
            throw syntax::SyntaxError("unterminated backquote", region.span.begin);
        default:
            throw syntax::SyntaxError("unexpected end of file (expected ')')", region.span.begin);
    }
}

// Return TEXT with the unclosed quote or escape at BEGIN closed as bash closes it in
// shell-expand-line. Bash drops the last character of an unclosed '...' or "...".
// After a literal $, it keeps the text, and the $ stays literal. A backslash at the
// end escapes nothing and goes away.
std::string close_unclosed_region(const std::string& text, const syntax::Region& region,
                                  bool literal_dollar) {
    const size_t begin = region.span.begin;
    switch (region.kind) {
        case syntax::RegionKind::Escape:
            return text.substr(0, begin);
        case syntax::RegionKind::SingleQuoted: {
            std::string content = text.substr(begin + 1);
            if (!content.empty()) {
                content.pop_back();
            }
            return text.substr(0, begin + 1) + content + "'";
        }
        case syntax::RegionKind::DollarSingleQuoted:
            // The $ becomes literal, and the next ' starts a plain single quote.
            if (text.find('\'', begin + 2) == std::string::npos) {
                return text.substr(0, begin) + "\\" + text.substr(begin) + "'";
            }
            return text.substr(0, begin) + "\\" + text.substr(begin);
        default: {
            std::string content = text.substr(begin + 1);
            if (!literal_dollar && !content.empty()) {
                content.pop_back();
            }
            const size_t last = content.find_last_not_of('\\');
            const size_t backslashes = content.size() - (last == std::string::npos ? 0 : last + 1);
            if (backslashes % 2 != 0) {
                content.pop_back();
            }
            std::string closed =
                literal_dollar ? text.substr(0, begin - 1) + "\\$" : text.substr(0, begin);
            closed += '"' + content + '"';
            // A construct that the quote cuts or leaves open is an error, as in bash.
            for (const auto& inner : syntax::scan_words(closed).regions) {
                if (inner.span.begin > closed.size() - content.size() - 2 && !inner.closed &&
                    is_expansion_region(inner, closed)) {
                    throw_unclosed_expansion(inner);
                }
            }
            return closed;
        }
    }
}

// Return the line as the source of one word, as bash reads it in shell-expand-line.
// Each character outside quotes and expansions becomes literal. With TILDE_PREFIX, a ~
// at the start stays a tilde prefix. Throw syntax::SyntaxError for an unclosed expansion.
std::string literal_word_source(std::string text, bool tilde_prefix) {
    for (;;) {
        std::string word;
        size_t pos = 0;
        const auto append_literal = [&](size_t end) {
            for (; pos < end; ++pos) {
                const auto ch = static_cast<unsigned char>(text[pos]);
                if (ch == '\n') {
                    word += "'\n'";
                } else if (std::isalnum(ch) != 0 || ch >= 0x80 ||
                           (ch == '~' && pos == 0 && tilde_prefix)) {
                    word += static_cast<char>(ch);
                } else {
                    word += '\\';
                    word += static_cast<char>(ch);
                }
            }
        };
        std::optional<std::string> rewritten;
        for (const auto& region : syntax::scan_words(text).regions) {
            const size_t begin = region.span.begin;
            if (begin < pos) {
                continue;
            }
            const bool expansion = is_expansion_region(region, text);
            const bool quote = region.kind == syntax::RegionKind::Escape ||
                               region.kind == syntax::RegionKind::SingleQuoted ||
                               region.kind == syntax::RegionKind::DollarSingleQuoted ||
                               region.kind == syntax::RegionKind::DoubleQuoted;
            const bool literal_dollar = region.kind == syntax::RegionKind::DoubleQuoted &&
                                        begin > pos && text[begin - 1] == '$';
            if (!region.closed && expansion) {
                throw_unclosed_expansion(region);
            }
            if (!region.closed && quote) {
                rewritten = close_unclosed_region(text, region, literal_dollar);
                break;
            }
            if (region.kind == syntax::RegionKind::Comment) {
                // In one word, # is literal and the rest of the line expands.
                append_literal(begin + 1);
                return word + literal_word_source(text.substr(pos), false);
            }
            if (!expansion && !quote) {
                // The inner regions of the other constructs still expand.
                continue;
            }
            // As in bash, $"..." expands as "...".
            append_literal(literal_dollar ? begin - 1 : begin);
            word.append(text, begin, region.span.end - begin);
            pos = region.span.end;
        }
        if (rewritten) {
            text = std::move(*rewritten);
            continue;
        }
        append_literal(text.size());
        return word;
    }
}

std::optional<std::string> home_of_prefix(std::string_view prefix) {
    if (prefix == "~") {
        if (cjsh_env::shell_variable_is_set("HOME")) {
            return cjsh_env::get_shell_variable_value("HOME");
        }
        if (config::dialect_policy().expansion.literal_home) {
            return std::nullopt;
        }
        const auto& home = cjsh_filesystem::g_user_home_path();
        return home.empty() ? std::nullopt : std::optional<std::string>(home.string());
    }
    if (!config::is_posix_mode() && (prefix == "~+" || prefix == "~-")) {
        const char* name = prefix == "~+" ? "PWD" : "OLDPWD";
        if (cjsh_env::shell_variable_is_set(name)) {
            return cjsh_env::get_shell_variable_value(name);
        }
        return std::nullopt;
    }
    // As in Bash, ~N and ~+N count from the start of the directory stack, and ~-N from the end.
    const size_t sign = prefix.size() > 1 && (prefix[1] == '+' || prefix[1] == '-') ? 2 : 1;
    int index = 0;
    if (!config::is_posix_mode() && prefix.size() > sign && std::isdigit(prefix[sign]) != 0 &&
        numeric_utils::parse_int_strict(prefix.substr(sign), index)) {
        const auto& stack = shell->get_directory_stack();
        const auto entry = static_cast<size_t>(index);
        if (entry > stack.size()) {
            return std::nullopt;
        }
        // The current directory comes first. The last element of the stack follows it.
        const size_t below = prefix[1] == '-' ? entry : stack.size() - entry;
        return below == stack.size() ? shell->get_builtins()->get_current_directory()
                                     : stack[below];
    }
    if (prefix.size() > 1) {
        if (const passwd* entry = getpwnam(std::string(prefix.substr(1)).c_str())) {
            return entry->pw_dir;
        }
    }
    return std::nullopt;
}

// True when a parameter can select its operand, as ${parameter-word} and ${parameter+word} do.
// Only such an expansion calls its operand callback.
bool may_select_operand(std::string_view text) {
    return text.find_first_of("+-") != std::string_view::npos;
}

// True when a parameter can select an operand that holds a tilde. In an assignment value, only
// such an operand needs the callback: each colon of the operand can start a tilde prefix.
bool operand_may_hold_tilde(std::string_view text) {
    return text.find('~') != std::string_view::npos && may_select_operand(text);
}

}  // namespace

namespace cjsh::tree_detail {

// False for an operation that tests the parameter: + - = ? with or without a colon.
bool is_array_transform(std::string_view operation) {
    if (operation.empty()) {
        return false;
    }
    const size_t symbol = operation.front() == ':' ? 1 : 0;
    return symbol == operation.size() ||
           std::string_view("+-=?").find(operation[symbol]) == std::string_view::npos;
}

// The text of an array where the shell does not split fields, as in an assignment.
std::string join_array(const std::vector<std::string>& values, const ArrayFields& array,
                       bool quoted, bool space_joined) {
    const bool positional = array.name == "@" || array.name == "*";
    const std::string ifs = cjsh_env::get_ifs_delimiters();
    bool space = false;

    // Bash puts a space between the values of an @ form, or the first IFS character. Its
    // choice depends on the operation. Other shells use the IFS character for $@.
    if (!space && !array.star && !array.prefix_names &&
        (!positional || config::dialect_policy().expansion.split_positional_empty_ifs)) {
        const bool plain = !array.keys && !is_array_transform(array.operation);
        const bool by_quotes =
            array.keys || (!plain && std::string_view("^,~/:").find(array.operation.front()) !=
                                         std::string_view::npos);
        space = plain || (by_quotes && !quoted) ||
                ((ifs.empty() || space_joined) && !config::active_profile().expansion);
    }
    return string_utils::join_strings(values, space ? " " : cjsh_env::ifs_separator(ifs));
}

std::vector<std::string> array_values(const VariableManager& variables, const ArrayFields& array) {
    if (array.nested || (array.name.empty() && !array.prefix_names)) {
        return {};
    }
    if (!array.operation.empty() && array.operation.front() == '[') {
        return {};  // A Zsh subscript reads only the selected range.
    }
    if (array.parameter_type) {
        auto type = variables.parameter_type(array.name.substr(0, array.name.find('[')));
        return type.empty() ? std::vector<std::string>{}
                            : std::vector<std::string>{std::move(type)};
    }
    if (array.implicit_element) {
        return {variables.get_variable_value(array.name)};
    }
    if (array.prefix_names) {
        std::vector<std::string> matches;
        auto names = variables.get_variable_names();
        for (const std::string_view name : VariableManager::dynamic_names()) {
            if (std::find(names.begin(), names.end(), name) == names.end()) {
                names.emplace_back(name);
            }
        }
        for (const auto& candidate : names) {
            if (candidate.rfind(array.name, 0) == 0 && cjsh_env::is_valid_env_name(candidate) &&
                (variables.variable_is_set(candidate) || variables.is_indexed_array(candidate) ||
                 variables.is_associative_array(candidate))) {
                matches.push_back(candidate);
            }
        }
        std::sort(matches.begin(), matches.end());
        return matches;
    }
    if (array.name == "@" || array.name == "*") {
        return flags::get_positional_parameters();
    }
    if (variables.is_nameref(array.name) &&
        variables.resolve_nameref_reference(array.name).find('[') != std::string::npos) {
        return {};  // an element or name[@] has no elements
    }
    std::vector<std::string> values;
    auto entries = variables.get_array_entries(array.name);
    if (entries.empty() && !variables.is_indexed_array(array.name) &&
        !variables.is_associative_array(array.name) && variables.variable_is_set(array.name)) {
        entries.emplace_back("0", variables.get_variable_value(array.name));
    }
    values.reserve(entries.size() * (array.key_values ? 2 : 1));
    for (auto& [key, value] : entries) {
        if (array.key_values) {
            values.push_back(std::move(key));
        }
        values.push_back(std::move(array.keys ? key : value));
    }
    return values;
}

// Remove leading tabs for <<- and join continued lines in unquoted bodies.
std::string here_document_body(std::string_view source, const syntax::HereDocument& document) {
    std::string body;
    std::string_view rest =
        source.substr(document.body.begin, document.body.end - document.body.begin);
    bool joined = false;  // a line continuation joined this line to the last one
    while (!rest.empty()) {
        const size_t newline = rest.find('\n');
        std::string_view line = rest.substr(0, newline);
        const bool has_newline = newline != std::string_view::npos;
        rest.remove_prefix(line.size() + (has_newline ? 1 : 0));
        if (document.strip_tabs && !joined) {
            line.remove_prefix(std::min(line.find_first_not_of('\t'), line.size()));
        }
        size_t backslashes = 0;
        while (!document.quoted && backslashes < line.size() &&
               line[line.size() - backslashes - 1] == '\\') {
            ++backslashes;
        }
        joined = has_newline && backslashes % 2 == 1;
        if (joined) {
            line.remove_suffix(1);
        }
        body.append(line);
        // Bash also terminates the last body line at EOF unless a backslash escapes the newline.
        if (backslashes % 2 == 0 &&
            (has_newline || config::active_profile().grammar.terminate_here_line)) {
            body.push_back('\n');
        }
    }
    return body;
}

CommandRedirectionType tree_redirection_type(const syntax::Redirection& redirect) {
    using Type = CommandRedirectionType;
    if (redirect.here_document) {
        return Type::HereDoc;
    }
    const int fd = redirect.fd;
    if (redirect.op == "<") {
        return fd == -1 || fd == STDIN_FILENO ? Type::Input : Type::FdInput;
    }
    if (redirect.op == ">") {
        return fd == -1 || fd == STDOUT_FILENO ? Type::Output
               : fd == STDERR_FILENO           ? Type::StderrOutput
                                               : Type::FdOutput;
    }
    if (redirect.op == ">>" || redirect.op == "&>>") {
        return Type::Append;
    }
    if (redirect.op == ">>|" || redirect.op == "&>>|") {
        return Type::ForceAppend;
    }
    if (redirect.op == ">|" || redirect.op == "&>|") {
        return Type::ForceOutput;
    }
    if (redirect.op == "<>") {
        return Type::ReadWrite;
    }
    if (redirect.op == "&>") {
        return Type::BothOutput;
    }
    if (redirect.op == "<<<") {
        return Type::HereString;
    }
    if (redirect.op == ">&" || redirect.op == "<&") {
        return Type::Duplicate;
    }
    throw InterpreterError("unsupported redirection: " + redirect.op);
}

std::optional<TildePrefix> tilde_prefix(const syntax::Word& word, std::string_view source) {
    // In Bash, a colon ends the prefix in each word. POSIX has this rule only for assignments.
    const std::string_view prefix_end =
        config::dialect_policy().expansion.assignment_tilde ? "/:" : "/";
    if (word.parts.empty() || word.parts.front().kind != syntax::WordPartKind::Literal) {
        return std::nullopt;
    }
    const auto part_literal = [&](const syntax::WordPart& part) -> std::string_view {
        return !part.generated_text().empty()
                   ? part.generated_text()
                   : source.substr(part.span.begin, part.span.end - part.span.begin);
    };
    const auto first = part_literal(word.parts.front());
    if (first.empty() || first.front() != '~') {
        return std::nullopt;
    }
    if (!config::is_posix_mode() && word.parts.front().generated_text().empty()) {
        const std::string_view raw = source.substr(word.parts.front().span.begin,
                                                   word.span.end - word.parts.front().span.begin);
        const size_t continuation = raw.find("\\\n");
        const size_t slash = raw.find('/');
        if (continuation != std::string_view::npos &&
            (slash == std::string_view::npos || continuation < slash) &&
            (continuation != 1 || continuation + 2 >= raw.size() || raw[continuation + 2] != '/')) {
            return std::nullopt;
        }
    }
    TildePrefix prefix;
    bool native_continuation = false;
    for (size_t i = 0; i < word.parts.size(); ++i) {
        const auto& part = word.parts[i];
        const auto text = part.kind == syntax::WordPartKind::Literal
                              ? part_literal(part)
                              : source.substr(part.span.begin, part.span.end - part.span.begin);
        if (part.kind == syntax::WordPartKind::Literal) {
            if (native_continuation && (text.empty() || text.front() != '/')) {
                return std::nullopt;
            }
            native_continuation = false;
            const size_t slash = text.find_first_of(prefix_end);
            const size_t end = slash == std::string_view::npos ? text.size() : slash;
            prefix.text.append(text.substr(0, end));
            if (slash != std::string_view::npos) {
                if (!part.generated_text().empty()) {
                    return std::nullopt;
                }
                prefix.suffix_part = i;
                prefix.suffix_offset = part.span.begin + slash;
                return prefix;
            }
            continue;
        }
        if (part.kind == syntax::WordPartKind::Escape && text == "\\\n" &&
            (config::is_posix_mode() || prefix.text == "~")) {
            native_continuation = !config::is_posix_mode();
            continue;
        }
        // Only the native dialect ends the prefix at an escaped slash. Bash keeps ~\/.
        if (part.kind == syntax::WordPartKind::Escape && text == "\\/" &&
            !config::is_posix_mode() &&
            !config::dialect_policy().expansion.literal_tilde_separator) {
            prefix.suffix_part = i;
            prefix.suffix_offset = part.span.begin;
            return prefix;
        }
        return std::nullopt;
    }
    prefix.suffix_part = word.parts.size();
    prefix.suffix_offset = word.span.end;
    return prefix;
}

syntax::Word word_after_tilde_prefix(const syntax::Word& word, const TildePrefix& prefix) {
    syntax::Word rest;
    rest.span = {prefix.suffix_offset, word.span.end};
    for (size_t i = prefix.suffix_part; i < word.parts.size(); ++i) {
        if (word.parts[i].span.end <= prefix.suffix_offset) {
            continue;
        }
        rest.parts.push_back(word.parts[i]);
        if (i == prefix.suffix_part && rest.parts.back().span.begin < prefix.suffix_offset) {
            rest.parts.back().span.begin = prefix.suffix_offset;
        }
    }
    return rest;
}

// POSIX.1-2024: before a slash, a home that ends with a slash loses that slash.
std::optional<std::string> tilde_home(std::string_view prefix, bool slash_follows) {
    auto home = home_of_prefix(prefix);
    if (home && slash_follows && config::is_posix_mode() &&
        !config::dialect_policy().expansion.literal_home && !home->empty() && home->back() == '/') {
        home->pop_back();
    }
    return home;
}

std::optional<std::string> tilde_home(const TildePrefix& prefix, std::string_view source) {
    return tilde_home(prefix.text,
                      prefix.suffix_offset < source.size() && source[prefix.suffix_offset] == '/');
}

}  // namespace cjsh::tree_detail

std::string ShellScriptInterpreter::expand_substitutions(std::string text) {
    expand_here_document(text);
    return text;
}

std::string ShellScriptInterpreter::expand_prompt_substitutions(std::string text, bool diagnose) {
    const auto saved = pending_assignment_exit_status;
    const pipeline_status_utils::ScopedStatus status;
    try {
        expand_here_document(text);
    } catch (const syntax::SyntaxError& error) {
        if (diagnose) {
            (void)print_dialect_syntax_error(error, text);
        }
    } catch (const std::runtime_error& error) {
        if (diagnose) {
            print_error({ErrorType::RUNTIME_ERROR, "", error.what(), {}});
        }
    }
    pending_assignment_exit_status = saved;
    return text;
}

std::optional<std::string> ShellScriptInterpreter::expand_line_as_word(std::string_view line) {
    std::string source;
    syntax::List list;
    try {
        source = ": " + literal_word_source(std::string(line), true);
        list = syntax::parse_program(source, syntax::current_grammar_rules());
    } catch (const syntax::SyntaxError& error) {
        print_error({ErrorType::SYNTAX_ERROR, "", error.what(), {}});
        set_last_status(1);
        return std::nullopt;
    }
    if (list.items.size() != 1 || list.items.front().and_or.pipelines.size() != 1 ||
        list.items.front().and_or.pipelines.front().commands.size() != 1) {
        return std::nullopt;
    }
    const syntax::Command& command = list.items.front().and_or.pipelines.front().commands.front();
    if (command.kind != syntax::CommandKind::Simple || command.words.size() != 2 ||
        !command.assignments.empty() || !command.redirections.empty()) {
        return std::nullopt;
    }

    // The printf arguments give each process substitution the path of its pipe.
    Command printf_command;
    printf_command.args = {"builtin", "printf", "%s\\0"};
    const size_t first_field = printf_command.args.size();
    {
        struct NoglobScope {
            bool previous;
            ~NoglobScope() {
                shell->set_shell_option(ShellOption::Noglob, previous);
            }
        } noglob{shell->get_shell_option(ShellOption::Noglob)};
        shell->set_shell_option(ShellOption::Noglob, true);
        pending_assignment_exit_status.reset();
        try {
            expand_word_fields(command.words[1], source, printf_command.args,
                               &printf_command.process_substitutions);
        } catch (const std::runtime_error& error) {
            // Report the error as a command with this word reports it.
            set_last_status(handle_runtime_exception(error));
            return std::nullopt;
        }
    }
    // As in bash, $? is the status of the last command substitution.
    if (pending_assignment_exit_status) {
        set_last_status(*std::exchange(pending_assignment_exit_status, std::nullopt));
    }

    std::vector<std::string> fields(printf_command.args.begin() + first_field,
                                    printf_command.args.end());
    if (!printf_command.process_substitutions.empty()) {
        // As in bash, each process substitution runs, and its path replaces it.
        const auto captured = exec_utils::execute_with_stdout_capture(
            [&] { return shell->executor->execute_pipeline({printf_command}); }, false);
        if (captured.exit_code != 0) {
            return std::nullopt;
        }
        fields.clear();
        for (size_t begin = 0; begin < captured.output.size();) {
            const size_t end = captured.output.find('\0', begin);
            if (end == std::string::npos) {
                break;
            }
            fields.push_back(captured.output.substr(begin, end - begin));
            begin = end + 1;
        }
    }
    std::string expanded;
    for (const auto& field : fields) {
        if (&field != &fields.front()) {
            expanded += ' ';
        }
        expanded += field;
    }
    return expanded;
}

std::vector<ShellScriptInterpreter::PromptExpansion> ShellScriptInterpreter::expand_prompt(
    std::string_view text) {
    std::vector<PromptExpansion> values;
    const auto saved_status = pending_assignment_exit_status;
    const int last_status = pipeline_status_utils::last_status();
    try {
        syntax::Parser reader(text,
                              syntax::with_runtime_extensions(syntax::current_grammar_rules()));
        for (const auto& part : reader.prompt_expansions()) {
            std::string value;
            if (!expand_value_part(part, text, true, value)) {
                break;
            }
            values.push_back({part.span, std::move(value)});
        }
    } catch (const std::runtime_error&) {
        // Keep invalid expressions visible so the user can correct PS1.
    }
    pending_assignment_exit_status = saved_status;
    (void)set_last_status(last_status);
    return values;
}

void ShellScriptInterpreter::expand_here_document(std::string& body, std::string_view source) {
    if (body.find_first_of("$`\\") == std::string::npos) {
        return;
    }
    const ExpandedAliasCopy copy(expanded_alias_source, source, body);
    const ValueJoinScope join(*this, true);
    syntax::Parser reader(body, syntax::with_runtime_extensions(syntax::current_grammar_rules()));
    const auto word = reader.here_document_word();
    std::string expanded;
    expanded.reserve(body.size());
    for (const auto& part : word.parts) {
        if (!expand_value_part(part, body, true, expanded)) {
            if (parameter_expansion_failed()) {
                return;
            }
            throw InterpreterError("invalid here-document expansion");
        }
    }
    body = std::move(expanded);
}

namespace {
// Append the expansions of PART that stand after BEGIN, where a slash divides PART.
// Each divided double quote gives one quoted part that starts on the character before its text.
// Return the position after the outermost divided quote.
size_t append_split_suffix(const syntax::WordPart& part, size_t begin,
                           syntax::WordPart::Parts& suffix) {
    syntax::WordPart::Parts parts;
    size_t pos = begin;
    for (const auto& child : part.parts()) {
        if (child.span.begin < begin && child.span.end > begin) {
            pos = append_split_suffix(child, begin, parts);
        } else if (child.span.begin >= pos) {
            parts.push_back(child);
        }
    }
    if (part.kind == syntax::WordPartKind::SingleQuoted ||
        part.kind == syntax::WordPartKind::DollarSingleQuoted) {
        // expand_split_quote gives the text of these quotes.
        return part.span.end;
    }
    if (part.kind == syntax::WordPartKind::CommandSubstitution ||
        part.kind == syntax::WordPartKind::Arithmetic) {
        // expand_split_quote gives the text of these parts too.
        return part.span.end;
    }
    if (part.kind != syntax::WordPartKind::DoubleQuoted) {
        suffix.insert(suffix.end(), parts.begin(), parts.end());
        return pos;
    }
    const auto inside = std::find_if(parts.begin(), parts.end(),
                                     [pos](const auto& item) { return item.span.begin >= pos; });
    suffix.insert(suffix.end(), parts.begin(), inside);
    auto& rest = suffix.emplace_back();
    rest.kind = part.kind;
    rest.span = {pos - 1, part.span.end};
    rest.payload = syntax::WordPart::Parts(inside, parts.end());
    return part.span.end;
}
}  // namespace

// Run the COMMANDS that a divided backquote leaves in a replacement, and then report its open end.
void ShellScriptInterpreter::run_split_commands(const std::vector<std::string>& commands) {
    for (const auto& command : commands) {
        syntax::Word word;
        try {
            word = syntax::Parser(command,
                                  syntax::with_runtime_extensions(syntax::current_grammar_rules()))
                       .here_document_word();
        } catch (const syntax::SyntaxError& error) {
            print_error({ErrorType::SYNTAX_ERROR, "", error.what(), {}});
            throw InterpreterError("parse error in command substitution",
                                   InterpreterError::Kind::InputAbort);
        }
        std::string output;
        (void)expand_value_part(word.parts.front(), command, true, output);
    }
    throw InterpreterError("failed to find end of command substitution",
                           InterpreterError::Kind::InputAbort);
}

// Expand the text after BEGIN in a quote or a substitution that a slash divides. If the slash also
// divides a backquote, run COMMANDS.
std::string ShellScriptInterpreter::expand_split_quote(
    const syntax::WordPart& part, std::string_view source, bool quoted, size_t begin,
    const std::optional<std::vector<std::string>>& commands) {
    if (part.kind == syntax::WordPartKind::SingleQuoted ||
        part.kind == syntax::WordPartKind::DollarSingleQuoted) {
        const auto text = source.substr(begin, part.span.end - 1 - begin);
        if (!quoted) {
            std::string value;
            for (size_t i = 0; i < text.size(); ++i) {
                // The rest of $'...' has no opening quote, so Zsh keeps the other escapes.
                const bool escaped = part.kind == syntax::WordPartKind::DollarSingleQuoted &&
                                     text[i] == '\\' && i + 1 < text.size() &&
                                     (text[i + 1] == '\\' || text[i + 1] == '\'');
                value += text[escaped ? ++i : i];
            }
            return value;
        }
        // Inside double quotes, a single quote is an ordinary character. A double quote in the
        // text closes or opens the outer quotes, so Zsh removes it.
        bool closed = true;
        for (size_t i = part.span.begin; i < part.span.end; ++i) {
            closed = source[i] == '"' ? !closed : closed;
            i += source[i] == '\\' ? 1 : 0;
        }
        const auto read = [&closed](std::string_view input) {
            try {
                return syntax::Parser(
                           input, syntax::with_runtime_extensions(syntax::current_grammar_rules()))
                    .here_document_word();
            } catch (const syntax::SyntaxError&) {
                closed = false;
                return syntax::Word();
            }
        };
        // Zsh reads the complete quote before it expands the text.
        (void)read(source.substr(part.span.begin, part.span.end - part.span.begin));
        if (!closed) {
            throw InterpreterError("unmatched \"", InterpreterError::Kind::InputAbort);
        }
        if (commands) {
            run_split_commands(*commands);
        }
        std::string value;
        for (const auto& item : read(text).parts) {
            if (item.kind != syntax::WordPartKind::Literal) {
                (void)expand_value_part(item, text, true, value);
                continue;
            }
            for (size_t i = item.span.begin; i < item.span.end; ++i) {
                const bool escaped = text[i] == '\\' && i + 1 < item.span.end && text[i + 1] == '"';
                i += escaped ? 1 : 0;
                if (escaped || text[i] != '"') {
                    value += text[i];
                }
            }
        }
        return value + '\'';
    }
    if (part.kind == syntax::WordPartKind::CommandSubstitution) {
        // The rest of $(...) has no opening text, so it is not a command.
        return std::string(source.substr(begin, part.span.end - begin));
    }
    if (part.kind == syntax::WordPartKind::Arithmetic) {
        // Zsh replaces only the expansions in the rest of $((...)).
        const auto text = source.substr(begin, part.span.end - begin);
        syntax::Word word;
        try {
            word = syntax::Parser(text,
                                  syntax::with_runtime_extensions(syntax::current_grammar_rules()))
                       .here_document_word();
        } catch (const syntax::SyntaxError&) {
            return std::string(text);
        }
        std::string value;
        for (const auto& item : word.parts) {
            if (item.kind == syntax::WordPartKind::Literal) {
                value += text.substr(item.span.begin, item.span.end - item.span.begin);
            } else {
                (void)expand_value_part(item, text, true, value);
            }
        }
        return value;
    }
    for (const auto& child : part.parts()) {
        if (child.span.begin < begin && child.span.end > begin) {
            return expand_split_quote(child, source,
                                      quoted || part.kind == syntax::WordPartKind::DoubleQuoted,
                                      begin, commands);
        }
    }
    return {};
}

std::string ShellScriptInterpreter::expand_parameter_operand(
    const syntax::WordPart& part, std::string_view source, bool quoted, syntax::Span span,
    const std::function<void(const syntax::Word&, const std::optional<std::string>&)>& emit_default,
    bool pattern, bool unescape_all_backslashes) {
    const ValueJoinScope join(*this, space_joined_values_ || pattern || unescape_all_backslashes);
    const size_t begin = span.begin;
    const size_t end = span.end;
    auto child = std::find_if(part.parts().begin(), part.parts().end(),
                              [&](const auto& item) { return item.span.begin >= begin; });
    auto last_child = part.parts().end();
    const bool mark_patsub_amp = unescape_all_backslashes && !config::is_posix_mode() &&
                                 shell != nullptr &&
                                 shell->get_shell_option(ShellOption::PatsubReplacement);
    const bool command = !quoted && !pattern && !unescape_all_backslashes && begin < end &&
                         source[begin] == '=' &&
                         config::dialect_policy().expansion.equals_expansion &&
                         shell->get_shell_option(ShellOption::Equals);
    const bool divided_before = child != part.parts().begin() && std::prev(child)->span.end > begin;
    if (!emit_default && !mark_patsub_amp && !command && !divided_before &&
        (child == last_child || child->span.begin >= end)) {
        const std::string_view raw = source.substr(begin, end - begin);
        if (raw.find_first_of("\\'\"~`") == std::string_view::npos) {
            return std::string(raw);
        }
    }
    syntax::Word word;
    word.span = {begin, end};
    size_t pos = begin;
    // Zsh splits at the first slash, also when it stands inside a quote or an expansion.
    syntax::SplitPattern split;
    syntax::WordPart::Parts suffix;
    std::string quoted_suffix;
    if (const auto* syntax = config::active_profile().grammar.parameter_syntax) {
        if (pattern && end < source.size() && source[end] == '/') {
            const auto divided = std::find_if(child, last_child, [end](const auto& item) {
                return item.span.begin < end && end < item.span.end;
            });
            if (divided != last_child) {
                split = syntax->split_pattern(*divided, source, span);
            }
            if (split.literal) {
                // A backslash quotes only a pattern character here. Before other text, it is text.
                std::string text;
                bool alternatives = false;
                for (size_t i = begin; i < end; ++i) {
                    text += source[i];
                    alternatives = alternatives || source[i] == '|';
                    if (source[i] == '\\' && i + 1 < end) {
                        const bool quotes =
                            std::string_view("\\/<>()|^#~[]*?=-!").find(source[i + 1]) !=
                            std::string_view::npos;
                        text += quotes ? "" : "\\";
                        text += source[++i];
                    }
                }
                // Each | separates alternatives here, also outside a group.
                if (alternatives && PatternMatcher::supports_groups()) {
                    const size_t anchor = text.front() == '#' || text.front() == '%' ? 1 : 0;
                    text = text.substr(0, anchor) + '(' + text.substr(anchor) + ')';
                }
                return text;
            }
            if (!split.error.empty() && !split.expand) {
                throw InterpreterError(split.error, InterpreterError::Kind::InputAbort);
            }
        } else if (unescape_all_backslashes && child != part.parts().begin() && begin != 0 &&
                   source[begin - 1] == '/' && std::prev(child)->span.end > begin) {
            const auto& divided = *std::prev(child);
            pos = append_split_suffix(divided, begin, suffix);
            suffix.insert(suffix.end(), child, last_child);
            child = suffix.begin();
            last_child = suffix.end();
            const auto commands = syntax->split_commands(part, source, begin, quoted);
            quoted_suffix = expand_split_quote(divided, source, quoted, begin, commands);
            if (commands) {
                run_split_commands(*commands);
            }
            if (child != last_child && child->span.begin < begin) {
                // Drop an empty rest of the quote, so a tilde after it can start the word.
                pos = child->span.end == begin + 1 ? child->span.end : child->span.begin;
                child += child->span.end == begin + 1 ? 1 : 0;
            }
        }
    }
    // A replacement expands a tilde prefix and its own quotes, even inside double quotes. Zsh reads
    // a double-quoted replacement as double-quoted text.
    const bool own_quotes =
        !quoted || (unescape_all_backslashes && config::active_profile().expansion == nullptr);
    while (pos < end) {
        // The rest of an outer quote starts on the closing character of an inner quote.
        if (child != last_child && child->span.begin <= pos) {
            if (child->span.end > end) {
                if (child->kind == syntax::WordPartKind::ExtendedGlob && pattern) {
                    // The matcher needs the text of an open group to report it.
                    const auto& group = child->parts();
                    child = group.begin();
                    last_child = group.end();
                    continue;
                }
                if (!split.error.empty()) {
                    break;
                }
                throw InterpreterError("invalid parameter operand");
            }
            word.parts.push_back(*child);
            if (!own_quotes && child->kind == syntax::WordPartKind::SingleQuoted) {
                word.parts.back().kind = syntax::WordPartKind::Literal;
            }
            pos = child->span.end;
            ++child;
            continue;
        }
        const size_t limit = child == last_child ? end : std::min(end, child->span.begin);
        const size_t start = pos++;
        syntax::WordPart segment;
        if (source[start] == '\\' && pos < limit &&
            (own_quotes ||
             std::string_view("$\x60\"\\}\n").find(source[pos]) != std::string_view::npos)) {
            segment.kind = syntax::WordPartKind::Escape;
            ++pos;
        } else {
            while (pos < limit && source[pos] != '\\') {
                ++pos;
            }
        }
        segment.span = {start, pos};
        word.parts.push_back(std::move(segment));
    }
    if (!split.error.empty()) {
        // Expand the complete parts before the error, once and in order.
        (void)expand_match_word(word, source, true, false, true);
        for (const auto* item : split.parts) {
            std::string value;
            (void)expand_value_part(*item, source, false, value);
        }
        throw InterpreterError(split.error, InterpreterError::Kind::InputAbort);
    }
    if (command) {
        return expand_match_word(word, source, false, true);
    }
    std::optional<std::string> home;
    if (own_quotes && quoted_suffix.empty() && !word.parts.empty()) {
        const auto tilde = tilde_prefix(word, source);
        if (tilde && (tilde->suffix_part == word.parts.size() ||
                      word.parts[tilde->suffix_part].kind == syntax::WordPartKind::Literal)) {
            home = tilde_home(*tilde, source);
            if (home) {
                word = word_after_tilde_prefix(word, *tilde);
            }
        }
    }
    if (pattern) {
        const bool escape_slash =
            (config::active_profile().expansion != nullptr) && begin && source[begin - 1] == '/';
        return home.value_or("") + expand_match_word(word, source, true, false, escape_slash);
    }
    if (emit_default) {
        emit_default(word, home);
        return {};
    }
    std::string result = home.value_or("");
    auto append_marked = [&](std::string_view piece, bool quote_ampersand) {
        if (!mark_patsub_amp) {
            result.append(piece);
            return;
        }
        for (size_t i = 0; i < piece.size(); ++i) {
            // A backslash in the value of an expansion quotes & and itself, as in bash.
            const bool escaped = !quote_ampersand && piece[i] == '\\' && i + 1 < piece.size() &&
                                 (piece[i + 1] == '&' || piece[i + 1] == '\\');
            const char ch = piece[escaped ? ++i : i];
            if (ch == '\x1F' || ((quote_ampersand || escaped) && ch == '&')) {
                result.push_back('\x1F');
            }
            result.push_back(ch);
        }
    };
    append_marked(quoted_suffix, true);
    for (const auto& item : word.parts) {
        const bool part_quoted =
            quoted && (!own_quotes || item.kind != syntax::WordPartKind::DollarSingleQuoted);
        if (!mark_patsub_amp) {
            (void)expand_value_part(item, source, part_quoted, result);
            continue;
        }
        std::string piece;
        (void)expand_value_part(item, source, part_quoted, piece);
        const bool literal_amp = item.kind == syntax::WordPartKind::Escape ||
                                 item.kind == syntax::WordPartKind::SingleQuoted ||
                                 item.kind == syntax::WordPartKind::DoubleQuoted ||
                                 item.kind == syntax::WordPartKind::DollarSingleQuoted;
        append_marked(piece, literal_amp);
    }
    return result;
}

// Expand a parameter to one value, without field splitting. EMIT_DEFAULT receives the word
// that ${parameter-word} or ${parameter+word} selects.
bool ShellScriptInterpreter::expand_parameter_value(
    const syntax::WordPart& part, std::string_view source, bool quoted,
    const std::function<void(const syntax::Word&, const std::optional<std::string>&)>& emit_default,
    std::string& out) {
    if (const auto* value = plain_parameter_value(variable_manager, part, source)) {
        out += *value;
        return !parameter_expansion_failed();
    }
    const std::string_view text = source.substr(part.span.begin, part.span.end - part.span.begin);
    const auto joined = joined_parameter_source(text);
    const std::string_view logical_text = joined ? std::string_view(joined->text) : text;
    const std::string_view name = parameter_name(logical_text);
    std::optional<IndirectParameter> indirect;
    const auto array = parameter_array(part, source, logical_text, indirect);
    const IndirectParameter* parameter = indirect ? &*indirect : nullptr;
    if (array) {
        auto values = is_array_slice(array->operation) ? std::vector<std::string>{}
                                                       : array_values(variable_manager, *array);
        const auto operand =
            apply_array_operation(part, source, quoted, *array, parameter, values, true);
        out += operand ? expand_parameter_operand(part, source, quoted, *operand, emit_default)
                       : join_array(values, *array, quoted, space_joined_values_);
        return !parameter_expansion_failed();
    }
    if ((parameter_open_brace(logical_text) != std::string_view::npos ||
         config::active_profile().expansion) &&
        (!is_plain_parameter(name) || !part.parts().empty())) {
        out += expand_tree_parameter(part, source, quoted, emit_default, nullptr, parameter);
        return !parameter_expansion_failed();
    }
    check_parameter_set(name);
    if (scalar_special_parameter(name)) {
        out += parameter_utils::get_special_parameter_value(std::string(name), shell.get());
        return true;
    }
    out += is_dynamic_parameter(name) ? cjsh_env::get_shell_variable_value(std::string(name))
                                      : expand_parameter_expression(std::string(name));
    return !parameter_expansion_failed();
}

bool ShellScriptInterpreter::expand_value_part(const syntax::WordPart& part,
                                               std::string_view source, bool quoted,
                                               std::string& out, bool escape_slash) {
    if (&part == skipped_part_) {
        return true;
    }
    const std::string_view text = source.substr(part.span.begin, part.span.end - part.span.begin);
    switch (part.kind) {
        case syntax::WordPartKind::Literal:
            out.append(text);
            return true;
        case syntax::WordPartKind::Escape:
            out.append(escape_value(text));
            return true;
        case syntax::WordPartKind::SingleQuoted:
            if (escape_slash) {
                for (size_t i = 1; i + 1 < text.size(); ++i) {
                    if (text[i] == '\\' && text[i + 1] == '/') {
                        ++i;
                    }
                    out += text[i];
                }
                return true;
            }
            out.append(text.substr(1, text.size() - 2));
            return true;
        case syntax::WordPartKind::DollarSingleQuoted:
            if (quoted && !part.decode_in_quotes) {
                return false;
            }
            out.append(decode_dollar_quotes(text));
            return true;
        case syntax::WordPartKind::DoubleQuoted: {
            // The text between the expansions keeps each backslash that does not
            // quote $, `, ", \, or a newline.
            size_t pos = part.span.begin + 1;
            const size_t end = part.span.end - 1;
            const auto& children = part.parts();
            size_t next_part = 0;
            while (pos < end) {
                if (next_part < children.size() && children[next_part].span.begin == pos) {
                    if (!expand_value_part(children[next_part], source, true, out)) {
                        return false;
                    }
                    pos = children[next_part++].span.end;
                    continue;
                }
                const char ch = source[pos];
                if (ch == '\\' && pos + 1 < end &&
                    ((escape_slash && source[pos + 1] == '/') ||
                     std::string_view("$`\"\\\n").find(source[pos + 1]) !=
                         std::string_view::npos)) {
                    if (source[pos + 1] != '\n') {
                        out += source[pos + 1];
                    }
                    pos += 2;
                    continue;
                }
                out += ch;
                ++pos;
            }
            return true;
        }
        case syntax::WordPartKind::ExtendedGlob: {
            out += '(';
            size_t pos = part.span.begin + 1;
            const size_t end = part.span.end - 1;
            for (const auto& child : part.parts()) {
                out.append(source.substr(pos, child.span.begin - pos));
                if (!expand_value_part(child, source, quoted, out)) {
                    return false;
                }
                pos = child.span.end;
            }
            out.append(source.substr(pos, end - pos));
            out += ')';
            return true;
        }
        case syntax::WordPartKind::Parameter:
            return expand_parameter_value(part, source, quoted, {}, out);
        case syntax::WordPartKind::Arithmetic: {
            long long value = 0;
            std::string decimal;
            if (!evaluate_arithmetic_part(part, source, value, false, &decimal)) {
                return false;
            }
            if (!decimal.empty()) {
                out += decimal;
                return true;
            }
            char buffer[32];
            const auto [ptr, ec] = std::to_chars(buffer, buffer + sizeof(buffer), value);
            if (ec == std::errc{}) {
                out.append(buffer, static_cast<size_t>(ptr - buffer));
            } else {
                out += std::to_string(value);
            }
            return true;
        }
        case syntax::WordPartKind::CommandSubstitution:
        case syntax::WordPartKind::Backquote: {
            const auto* substitution = std::get_if<syntax::WordPart::Substitution>(&part.payload);
            if (!substitution) {
                return false;
            }
            const auto record_substitution_status = [this](int status) {
                pending_assignment_exit_status = status;
                // As in bash, $? in the rest of the command is the status of the substitution.
                if (!config::is_posix_mode()) {
                    (void)set_last_status(status);
                }
            };
            const ValueJoinScope join(*this, false);
            const bool backquote = part.kind == syntax::WordPartKind::Backquote;
            const DialectEvaluation evaluation("cmdsubst");
            const std::string_view body_source = backquote ? substitution->text : source;
            const ExpandedAliasCopy copy(expanded_alias_source, source,
                                         backquote ? body_source : std::string_view());
            const size_t body_begin = backquote ? 0 : part.span.begin;
            const size_t active_line =
                backquote && config::dialect_policy().expansion.backquote_line_reset
                    ? 1
                    : ActiveLineScope::line_at(source, part.span.begin);
            const std::string_view body_text = substitution_text(part, source);
            const SubstitutionRead body_read = substitution_read(*substitution->body, body_text);
            const auto run_body = [&] {
                return run_substitution_body(body_read, *substitution->body, body_source,
                                             body_begin, active_line ? active_line - 1 : 0,
                                             body_text);
            };
            if (!backquote && substitution->no_fork) {
                std::string value;
                const int status = execute_nofork_substitution(*substitution, run_body, value);
                check_expansion_signals();
                record_substitution_status(status);
                out += value;
                return true;
            }
            // A substitution can run inline even when the language requires a subshell.
            JobManager::instance().prepare_job_slot();
            exec_utils::CommandOutput captured{"", -1, false, ""};
            const bool parsed = body_read == SubstitutionRead::Tree;
            if (parsed && try_input_redirection_substitution(*substitution->body, body_source,
                                                             captured.output, captured.exit_code)) {
                captured.success = true;
            } else if (parsed && !backquote &&
                       !(config::dialect_policy().execution.scoped_traps &&
                         trap_manager_has_active_debug_trap()) &&
                       (try_inline_substitution(*substitution->body, body_source, captured.output,
                                                captured.exit_code) ||
                        try_spawn_substitution(*substitution->body, body_source, captured.output,
                                               captured.exit_code))) {
                captured.success = true;
            } else {
                captured = exec_utils::execute_with_stdout_capture(
                    [&] {
                        shell->set_shell_option(ShellOption::Verbose, false);
                        const auto handling =
                            config::dialect_policy().execution.substitution_errexit;
                        using Mode = Shell::ErrexitScope::Mode;
                        Shell::ErrexitScope errors(
                            shell.get(), handling == config::SubstitutionErrexit::Independent
                                             ? Mode::Independent
                                             : Mode::Inherit);
                        if (handling == config::SubstitutionErrexit::ClearUnlessRequested &&
                            !shell->get_shell_option(ShellOption::InheritErrexit)) {
                            shell->set_shell_option(ShellOption::Errexit, false);
                        }
                        tail_context_ = TailContext::Subshell;
                        ++substitution_depth;
                        const int status = run_body();
                        tail_context_ = TailContext::None;
                        std::cout.flush();
                        std::cerr.flush();
                        std::clog.flush();
                        (void)std::fflush(nullptr);
                        return read_exit_code_or(status);
                    },
                    false);
            }
            check_expansion_signals();
            record_substitution_status(captured.exit_code < 0 ? 1 : captured.exit_code);
            out += substitution_output(std::move(captured.output));
            return true;
        }
        default:
            return false;
    }
}

std::string ShellScriptInterpreter::expand_redirection_target(const syntax::Word& target,
                                                              std::string_view source,
                                                              std::string_view op) {
    if (op == "<<<" || config::is_posix_mode()) {
        const auto tilde = tilde_prefix(target, source);
        const auto home = tilde ? tilde_home(*tilde, source) : std::nullopt;
        // The target expands as a word without its tilde prefix, after the home.
        return home ? *home +
                          expand_match_word(word_after_tilde_prefix(target, *tilde), source, false)
                    : expand_match_word(target, source, false);
    }
    // Like Bash, split the target and expand a glob in it. More than one word is an error.
    // Only Bash also expands a glob after >& and <&. Native mode uses a glob when one path
    // matches. POSIX allows an interactive shell no more than that.
    const bool duplicate = op == ">&" || op == "<&";
    std::vector<std::string> fields;
    expand_word_fields(target, source, fields, nullptr,
                       config::dialect_policy().expansion.expand_redirect_globs ? Pathnames::All
                       : duplicate ? Pathnames::Off
                                   : Pathnames::OneMatch);
    if (fields.size() == 1) {
        return std::move(fields.front());
    }
    if (!parameter_expansion_failed()) {
        throw InterpreterError(
            std::string(source.substr(target.span.begin, target.span.end - target.span.begin)) +
                ": ambiguous redirect",
            InterpreterError::Kind::Command);
    }
    return {};
}

namespace cjsh::tree_detail {
std::optional<std::string> zsh_equals_expansion(std::string_view value, bool delimited) {
    if (value.empty() || (value.size() == 1 && !delimited) || value.front() != '=' ||
        !config::dialect_policy().expansion.equals_expansion ||
        !shell->get_shell_option(ShellOption::Equals)) {
        return std::nullopt;
    }
    const std::string command(value.substr(1));
    auto path = cjsh_filesystem::find_executable_in_path(command);
    if (!path.empty()) {
        return path;
    }
    if (shell->get_shell_option(ShellOption::Failglob)) {
        throw InterpreterError(command + " not found", InterpreterError::Kind::GlobNoMatch);
    }
    return std::nullopt;
}
}  // namespace cjsh::tree_detail

std::string ShellScriptInterpreter::expand_match_word(const syntax::Word& word,
                                                      std::string_view source, bool pattern,
                                                      bool expand_tilde, bool escape_slash) {
    // A lone unquoted literal, such as a case pattern, expands to its own text.
    if (word.parts.size() == 1 && word.parts.front().kind == syntax::WordPartKind::Literal &&
        &word.parts.front() != skipped_part_) {
        const auto& part = word.parts.front();
        const std::string_view text =
            source.substr(part.span.begin, part.span.end - part.span.begin);
        if (!expand_tilde || text.empty() || (text.front() != '~' && text.front() != '=')) {
            return std::string(text);
        }
    }
    std::string result;
    bool in_bracket = false;
    // Zsh groups and operators do not depend on extglob.
    const std::string_view active =
        config::dialect_policy().expansion.extended_patterns ? kZshPatternCharacters : "*?[]\\";
    const auto append = [&](const std::string& value, bool quoted) {
        bool escaped = false;
        for (const char ch : value) {
            if (pattern && quoted &&
                (active.find(ch) != std::string_view::npos ||
                 (in_bracket && std::string_view("-!^:.=").find(ch) != std::string_view::npos) ||
                 (config::extglob_enabled &&
                  std::string_view("+@!()|").find(ch) != std::string_view::npos))) {
                result += '\\';
            }
            result += ch;
            in_bracket = in_bracket || (!quoted && !escaped && ch == '[');
            escaped = !quoted && !escaped && ch == '\\';
        }
    };
    if (expand_tilde) {
        if (const auto prefix = tilde_prefix(word, source)) {
            if (const auto home = tilde_home(*prefix, source)) {
                append(*home, true);
                return result +
                       expand_match_word(word_after_tilde_prefix(word, *prefix), source, pattern);
            }
        }
    }
    const auto append_part = [&](const auto& self, const syntax::WordPart& part) -> void {
        if (part.kind == syntax::WordPartKind::ExtendedGlob) {
            result += '(';
            size_t pos = part.span.begin + 1;
            for (const auto& child : part.parts()) {
                result.append(source.substr(pos, child.span.begin - pos));
                self(self, child);
                pos = child.span.end;
            }
            result.append(source.substr(pos, part.span.end - pos - 1));
            result += ')';
            return;
        }
        std::string value;
        const std::string_view text =
            source.substr(part.span.begin, part.span.end - part.span.begin);
        if (escape_slash && text.find("\\/") != std::string_view::npos &&
            (part.kind == syntax::WordPartKind::Parameter ||
             part.kind == syntax::WordPartKind::Arithmetic ||
             part.kind == syntax::WordPartKind::DoubleQuoted ||
             part.kind == syntax::WordPartKind::DollarSingleQuoted ||
             part.kind == syntax::WordPartKind::CommandSubstitution ||
             part.kind == syntax::WordPartKind::Backquote)) {
            // The slash belongs to the nested syntax after Zsh removes the outer escape.
            std::string nested;
            for (size_t i = 0; i < text.size(); ++i) {
                if (text[i] == '\\' && i + 1 < text.size() && text[i + 1] == '/') {
                    ++i;
                }
                nested += text[i];
            }
            if (part.kind == syntax::WordPartKind::DollarSingleQuoted) {
                append(decode_dollar_quotes(nested), true);
                return;
            }
            syntax::Parser reader(nested,
                                  syntax::with_runtime_extensions(syntax::current_grammar_rules()));
            for (const auto& word_part : reader.word_list({})) {
                result += expand_match_word(word_part, nested, pattern);
            }
            return;
        }
        if (pattern && part.kind == syntax::WordPartKind::Parameter && may_select_operand(text)) {
            (void)expand_parameter_value(
                part, source, false,
                [&](const syntax::Word& operand, const std::optional<std::string>& home) {
                    if (home) {
                        append(*home, true);
                    }
                    result += expand_match_word(operand, source, true);
                },
                value);
        } else {
            (void)expand_value_part(part, source, false, value, escape_slash);
        }
        const bool quoted = part.kind == syntax::WordPartKind::SingleQuoted ||
                            part.kind == syntax::WordPartKind::DoubleQuoted ||
                            part.kind == syntax::WordPartKind::DollarSingleQuoted ||
                            part.kind == syntax::WordPartKind::Escape ||
                            (config::active_profile().expansion && pattern &&
                             !(part.kind == syntax::WordPartKind::Parameter
                                   ? expansion_prefix(parameter_name(text)).glob
                                   : std::nullopt)
                                  .value_or(part.kind == syntax::WordPartKind::Literal ||
                                            shell->get_shell_option(ShellOption::GlobSubst)));
        append(value, quoted);
    };
    for (const auto& part : word.parts) {
        append_part(append_part, part);
    }
    if (expand_tilde && word.span.begin < word.span.end && source[word.span.begin] == '=') {
        if (auto path = zsh_equals_expansion(result)) {
            return std::move(*path);
        }
    }
    return result;
}

bool ShellScriptInterpreter::expand_word_value(const syntax::Word& word, std::string_view source,
                                               size_t begin, std::string& out) {
    // An assignment value expands a tilde prefix at its start and after each
    // unquoted colon (POSIX, Bash 5.3). The prefix ends at / or :.
    const size_t value_start = out.size();
    // A colon ends the command name even when a quote or expansion supplied it.
    // Only a literal equals sign can start a new lookup.
    std::optional<size_t> command_start;
    const auto finish_command = [&](size_t end, bool delimited) {
        if (command_start) {
            const size_t length = end - *command_start;
            if (auto path = zsh_equals_expansion(
                    std::string_view(out).substr(*command_start, length), delimited)) {
                out.replace(*command_start, length, *path);
            }
            command_start.reset();
        }
    };
    // False when an expansion or a quoted part stands directly before the literal. Then the
    // first character of the literal does not start the value or follow an unquoted colon,
    // also when the part before it gave no text: a=${empty}~ keeps the tilde.
    bool literal_before = true;
    const auto append_literal = [&](std::string_view text, bool last_part) {
        if (!command_start && text.find('~') == std::string_view::npos &&
            (!config::dialect_policy().expansion.equals_expansion ||
             text.find('=') == std::string_view::npos)) {
            out.append(text);
            return;
        }
        for (size_t i = 0; i < text.size();) {
            const bool after_colon = i > 0
                                         ? text[i - 1] == ':'
                                         : (literal_before || config::active_profile().expansion) &&
                                               out.size() > value_start && out.back() == ':';
            const bool leading =
                literal_before && out.size() == value_start && skipped_part_ == nullptr;
            if (text[i] == ':' && command_start) {
                finish_command(out.size(), true);
            } else if (text[i] == '=' && (leading || after_colon) &&
                       config::dialect_policy().expansion.equals_expansion) {
                command_start = out.size();
            }
            if (text[i] == '~' && (leading || after_colon)) {
                const size_t stop = text.find_first_of("/:", i);
                const size_t end = stop == std::string_view::npos ? text.size() : stop;
                const auto home =
                    stop != std::string_view::npos || last_part
                        ? tilde_home(text.substr(i, end - i),
                                     stop != std::string_view::npos && text[end] == '/')
                        : std::nullopt;
                if (home) {
                    out += *home;
                    i = end;
                    continue;
                }
            }
            out += text[i++];
        }
    };
    for (size_t index = 0; index < word.parts.size(); ++index) {
        const syntax::WordPart& part = word.parts[index];
        const bool last_part = index + 1 == word.parts.size();
        if (part.span.end <= begin) {
            continue;
        }
        if (part.span.begin < begin) {
            // Only a literal holds the name and = of an assignment.
            if (part.kind != syntax::WordPartKind::Literal) {
                return false;
            }
            append_literal(source.substr(begin, part.span.end - begin), last_part);
            continue;
        }
        const auto part_text = source.substr(part.span.begin, part.span.end - part.span.begin);
        if (part.kind == syntax::WordPartKind::Literal) {
            append_literal(part_text, last_part);
            literal_before = true;
            continue;
        }
        // A line continuation gives no text and joins the literals on its two sides.
        if (part.kind != syntax::WordPartKind::Escape || part_text != "\\\n") {
            literal_before = false;
        }
        const size_t before = out.size();
        const bool expanded =
            part.kind == syntax::WordPartKind::Parameter && &part != skipped_part_ &&
                    operand_may_hold_tilde(
                        source.substr(part.span.begin, part.span.end - part.span.begin))
                ? expand_parameter_value(
                      part, source, false,
                      [&](const syntax::Word& operand, const std::optional<std::string>& home) {
                          // The operand is a part of the value, so each colon can start a prefix.
                          out += home.value_or("");
                          (void)expand_word_value(operand, source, operand.span.begin, out);
                      },
                      out)
                : expand_value_part(part, source, false, out);
        if (!expanded) {
            return false;
        }
        if (command_start) {
            const auto colon = out.find(':', before);
            if (colon != std::string::npos) {
                finish_command(colon, true);
            }
        }
    }
    finish_command(out.size(), false);
    return true;
}
