/*
  parser.h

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

#ifndef CJSH_CORE_SRC_EXPANSION_PARSER_H
#define CJSH_CORE_SRC_EXPANSION_PARSER_H

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "function_ref.h"
#include "variable_expander.h"

class Shell;

enum class CommandRedirectionType : std::uint8_t {
    Input,
    ReadWrite,
    Output,
    Append,
    ForceAppend,
    ForceOutput,
    StderrOutput,
    Duplicate,
    Close,
    BothOutput,
    HereDoc,
    HereString,
    FdInput,
    FdOutput
};

struct CommandRedirection {
    CommandRedirectionType type;
    int fd{-1};
    int target_fd{-1};
    std::string value;
    bool input_duplicate = false;
    // An ordered here-document can read descriptors that earlier redirections changed.
    std::function<std::string()> expand_document;

    int destination_fd() const;
};

enum class ProcessSubstitutionDestination : std::uint8_t {
    Argument,
    Redirection
};

struct ProcessSubstitution {
    std::string spelling;
    std::function<int()> execute;
    ProcessSubstitutionDestination destination = ProcessSubstitutionDestination::Argument;
    size_t index = 0;
    size_t byte_offset = 0;
    // A Zsh argument can borrow a stream from before the stage connected its pipes.
    std::optional<int> caller_stream;
};

struct Command {
    std::vector<std::string> args;
    // Count only assignment words from the syntax tree.
    size_t assignment_word_count = 0;
    // Exit status from command substitutions when a simple command expands to no command name.
    int empty_command_status = 0;
    std::string original_text;
    // A dialect can omit all words in an assignment from the job listing.
    std::optional<std::string> job_text;
    // The action sees the command after the executor resolves process substitutions.
    std::function<int(Command&)> tree_action;
    // Word expansion and redirection expansion can use different input streams.
    using ConnectPipes = cjsh::FunctionRef<void(Command&)>;
    std::function<int(Command&, ConnectPipes)> prepare_in_child;
    bool simple_command = false;
    bool subshell_job = false;
    // The stage is a ( ... ) subshell: a forked stage child can run it without another fork.
    bool subshell_stage = false;
    size_t source_line = 0;
    bool background = false;
    bool disowned = false;
    bool auto_background_on_stop = false;
    bool auto_background_on_stop_silent = false;
    bool negate_pipeline = false;
    // The final command of a forked subshell can replace that process directly with exec.
    bool tail_exec = false;
    // A declaration can consume assignment operands before dispatch.
    bool traced = false;
    // A Zsh prefix can contain numbered assignments that do not enter the environment.
    struct ZshTrace {
        std::string prefix;
        std::string declaration;
        size_t program = 0;
    };
    std::shared_ptr<ZshTrace> command_trace;
    bool login_name = false;
    bool pipeline_input = false;
    bool pipeline_output = false;

    std::vector<CommandRedirection> redirection_order;
    std::vector<ProcessSubstitution> process_substitutions;
    std::function<void()> rollback_named_fds;
    std::vector<int> named_fds;  // the descriptors that {name}>file selected

    size_t collect_env_assignments(
        std::vector<std::pair<std::string, std::string>>& assignments) const;

    void add_redirection(CommandRedirectionType type, std::string value = "", int fd = -1,
                         int target_fd = -1);

    bool redirects_fd(int fd) const;
};

class Parser {
   public:
    struct HistoryExpansionResult {
        bool has_error = false;
        bool was_expanded = false;
        bool should_echo = false;
        bool print_only = false;
        std::string expanded_command;
        std::string error_message;
    };

    HistoryExpansionResult perform_history_expansion(const std::string& command) const;

    // With REQUIRE_OPTION, expand aliases only when the expand_aliases option is on.
    std::string expand_aliases(const std::string& source, bool require_option = true,
                               std::string* error = nullptr) const;
    bool has_aliases() const;
    std::unordered_map<std::string, std::string>& get_aliases();
    void expand_env_vars(std::string& arg, const PromptLiterals* literals = nullptr);

    void set_aliases(const std::unordered_map<std::string, std::string>& new_aliases);

    void set_shell(Shell* new_shell);

   private:
    void ensure_parsers_initialized();
    std::unordered_map<std::string, std::string> aliases;
    Shell* shell = nullptr;
    std::unique_ptr<VariableExpander> variableExpander;
};

#endif  // CJSH_CORE_SRC_EXPANSION_PARSER_H
