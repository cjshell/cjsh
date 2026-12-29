/*
  tree_posix_validation.cpp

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
#include <cctype>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

#include "shell_dialect.h"
#include "syntax_tree.h"
#include "tree_executor_internal.h"

namespace cjsh::tree_detail {

std::optional<PosixTreeIssue> posix_pipeline_issue(const syntax::Pipeline& pipeline,
                                                   std::string_view source, bool check_execution,
                                                   bool check_builtins) {
    const auto check_part = [&](const auto& self, const syntax::WordPart& part,
                                bool allow_runtime) -> std::optional<PosixTreeIssue> {
        if (part.kind == syntax::WordPartKind::Literal) {
            return std::nullopt;
        }
        const auto part_text = source.substr(part.span.begin, part.span.end - part.span.begin);
        if (part.kind == syntax::WordPartKind::Parameter &&
            parameter_open_brace(part_text) != std::string_view::npos &&
            !posix_parameter_supported(parameter_name(part_text)) &&
            (allow_runtime || part_text.find('[') == std::string_view::npos ||
             part_text[part_text.size() - 2] != ']')) {
            return PosixTreeIssue{"POSIX014", "Parameter expansion is disabled in POSIX mode"};
        }
        if (part.kind == syntax::WordPartKind::ProcessSubstitution) {
            return PosixTreeIssue{"POSIX003", "Process substitution is disabled in POSIX mode"};
        }
        if (part.kind == syntax::WordPartKind::ArrayLiteral) {
            return PosixTreeIssue{"POSIX005", "Arrays are disabled in POSIX mode"};
        }
        for (const auto& child : part.parts()) {
            if (const auto issue = self(self, child, allow_runtime)) {
                return issue;
            }
        }
        if (const auto* substitution = std::get_if<syntax::WordPart::Substitution>(&part.payload)) {
            const auto body_source = part.kind == syntax::WordPartKind::Backquote
                                         ? std::string_view(substitution->text)
                                         : source;
            if (const auto issue = posix_tree_issue(*substitution->body, body_source, false)) {
                return issue;
            }
        }
        return std::nullopt;
    };
    const auto check_word = [&](const syntax::Word& word,
                                bool allow_runtime) -> std::optional<PosixTreeIssue> {
        for (const auto& part : word.parts) {
            if (auto issue = check_part(check_part, part, allow_runtime)) {
                return issue;
            }
        }
        return std::nullopt;
    };
    const auto check_command = [&](const auto& self, const syntax::Command& command,
                                   bool allow_runtime) -> std::optional<PosixTreeIssue> {
        switch (command.kind) {
            case syntax::CommandKind::Test:
                return PosixTreeIssue{"POSIX001", "'[[' conditionals are disabled in POSIX mode"};
            case syntax::CommandKind::Arithmetic:
            case syntax::CommandKind::ArithmeticFor:
                return PosixTreeIssue{
                    "POSIX015", "Arithmetic commands and C-style loops are disabled in POSIX mode"};
            case syntax::CommandKind::Select:
                return PosixTreeIssue{"POSIX016", "'select' is disabled in POSIX mode"};
            default:
                break;
        }

        const auto text = source.substr(command.span.begin, command.span.end - command.span.begin);
        if (command.kind == syntax::CommandKind::Function && text.substr(0, 8) == "function" &&
            text.size() > 8 && std::isspace(static_cast<unsigned char>(text[8]))) {
            return PosixTreeIssue{"POSIX002", "The 'function' keyword is disabled in POSIX mode"};
        }
        if (check_builtins && allow_runtime && command.kind == syntax::CommandKind::Simple &&
            !command.words.empty()) {
            const auto word =
                source.substr(command.words.front().span.begin,
                              command.words.front().span.end - command.words.front().span.begin);
            if (word == "source") {
                return PosixTreeIssue{"POSIX009", "'source' is disabled in POSIX mode"};
            }
            if (word == "local" && command.words.size() > 1) {
                const auto span = command.words[1].span;
                if (config::rejects_local_option(
                        config::shell_dialect(),
                        source.substr(span.begin, span.end - span.begin))) {
                    return PosixTreeIssue{"POSIX010", "'local' options are disabled in POSIX mode"};
                }
            }
            if (word == "declare" || word == "typeset") {
                return PosixTreeIssue{"POSIX011",
                                      "'" + std::string(word) + "' is disabled in POSIX mode"};
            }
        }
        for (const auto& redirection : command.redirections) {
            if (redirection.op == "<<<") {
                return PosixTreeIssue{"POSIX004", "Here-strings are disabled in POSIX mode"};
            }
            if (redirection.op.rfind("&>", 0) == 0) {
                return PosixTreeIssue{"POSIX008", "'&>' redirections are disabled in POSIX mode"};
            }
            if (const auto issue = check_word(redirection.target, allow_runtime)) {
                return issue;
            }
        }
        for (const auto& word : command.assignments) {
            if (const auto issue = check_word(word, allow_runtime)) {
                return issue;
            }
        }
        for (const auto& word : command.words) {
            if (const auto issue = check_word(word, allow_runtime)) {
                return issue;
            }
        }
        for (const auto& item : command.items) {
            if (item.terminator == ";;&") {
                return PosixTreeIssue{"POSIX013",
                                      "case pattern continuation (;;&) is disabled in POSIX mode"};
            }
            if (item.body) {
                if (const auto issue = posix_tree_issue(*item.body, source, false)) {
                    return issue;
                }
            }
        }
        for (const auto& child : command.children) {
            if (const auto issue = self(self, child, false)) {
                return issue;
            }
        }
        // The block checks its body under its own dialect after the caller handles redirections.
        if (command.kind == syntax::CommandKind::Dialect) {
            return std::nullopt;
        }
        for (const auto& nested : command.lists) {
            if (const auto issue = posix_tree_issue(nested, source, false)) {
                return issue;
            }
        }
        return std::nullopt;
    };

    if (pipeline.auto_background != syntax::AutoBackground::None) {
        return PosixTreeIssue{"POSIX012",
                              "'&^' auto-background operators are disabled in POSIX mode"};
    }
    if (std::find(pipeline.operators.begin(), pipeline.operators.end(), "|&") !=
        pipeline.operators.end()) {
        return PosixTreeIssue{"POSIX007", "'|&' pipelines are disabled in POSIX mode"};
    }
    for (const auto& command : pipeline.commands) {
        if (const auto issue = check_command(check_command, command, check_execution)) {
            return issue;
        }
    }
    return std::nullopt;
}

std::optional<PosixTreeIssue> posix_tree_issue(const syntax::List& list, std::string_view source,
                                               bool check_execution) {
    for (const auto& item : list.items) {
        if (background_terminator(item, source).size() > 1) {
            return PosixTreeIssue{"POSIX012",
                                  "'&^' auto-background operators are disabled in POSIX mode"};
        }
        for (const auto& pipeline : item.and_or.pipelines) {
            if (auto issue = posix_pipeline_issue(pipeline, source, check_execution)) {
                return issue;
            }
        }
    }
    return std::nullopt;
}

}  // namespace cjsh::tree_detail
