/*
  dash_dialect.h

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

#ifndef CJSH_CORE_SRC_DIALECT_MODULES_DASH_DASH_DIALECT_H
#define CJSH_CORE_SRC_DIALECT_MODULES_DASH_DASH_DIALECT_H

#include <cstddef>
#include <optional>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

#include "builtin/dash_builtins.h"
#include "dialect.h"
#include "dialect_jobs.h"
#include "dialect_profile.h"
#include "shell_option.h"

namespace config {

extern const DialectOptions dash_options;
size_t dash_command_offset(const syntax::Command& command, std::string_view source);
size_t dash_ignored_newlines(std::string_view text);
int validate_dash_environment();
size_t dash_word_ending_operator(std::string_view name, std::string_view rest);
void trim_dash_positional(std::vector<std::string>&, const PositionalPattern&);
int dash_command_failure(const std::string& name, int number, bool replace,
                         std::optional<std::string_view> search_path);
int dash_script_open(std::string_view path, int number, int descriptor, bool sourced);
extern const DialectJobs dash_jobs;
extern const DialectSearch dash_search;
std::string dash_job_text(const syntax::Command& value, std::string_view source);
std::string expand_dash_env_path(const std::string& path);
std::string decode_dash_prompt(std::string text, bool interactive);
bool append_dash_message(std::ostream&, const ErrorInfo&, std::string_view, size_t);
std::string dash_syntax_message(const syntax::SyntaxError&, std::string_view, size_t, size_t&);
std::string dash_arithmetic_message(std::string_view, std::string_view);
std::string dash_redirection_message(std::string_view, bool, int);

constexpr DialectProfile dash_profile(DialectProfile profile) {
    profile.builtins = &dash_builtins;
    profile.parse_optind = parse_dash_optind;
    profile.trim_positional = trim_dash_positional;
    profile.quote_value = dash_quote;
    profile.validate_environment = validate_dash_environment;
    profile.options = &dash_options;
    profile.jobs = &dash_jobs;
    profile.search = &dash_search;
    profile.decode_prompt = decode_dash_prompt;
    profile.expand_env_path = expand_dash_env_path;
    profile.diagnostics = {append_dash_message,      dash_syntax_message,  dash_arithmetic_message,
                           dash_redirection_message, dash_script_open,     dash_command_failure,
                           dash_command_offset,      dash_ignored_newlines};

    profile.use_posix_grammar();
    profile.grammar.append_assignment = false;
    profile.grammar.diagnose_extensions = false;
    profile.grammar.dollar_single_quotes = false;
    profile.grammar.case_fallthrough = false;
    profile.grammar.word_ending_operator = dash_word_ending_operator;
    profile.grammar.require_for_separator = true;
    profile.grammar.reserve_clause_keywords = true;
    profile.grammar.repeat_case_word = true;
    profile.grammar.simple_function_body = true;
    profile.grammar.single_digit_descriptors = true;
    profile.grammar.arithmetic_fallback = false;
    profile.grammar.backquote_command_list = true;
    profile.grammar.literal_arithmetic_quotes = true;
    profile.grammar.literal_here_delimiter = true;
    profile.grammar.continued_here_delimiter = false;
    profile.grammar.terminate_here_line = false;
    profile.grammar.ampersand_ends_command = true;
    profile.grammar.reject_local_options = false;

    profile.enable({ShellOption::ExpandAliases});
    profile.fix_options(
        {ShellOption::Pipefail, ShellOption::ExpandAliases, ShellOption::InteractiveComments});
    profile.option_defaults[static_cast<size_t>(ShellOption::Globskipdots)] = false;

    auto& policy = profile.policy;
    policy.builtin.catch_script_errors = true;
    policy.builtin.extended_escapes = false;

    policy.errors.fatal_pipe_error = "Pipe call failed";
    policy.errors.redirection_status = 2;
    policy.errors.source_error_status = 2;

    policy.execution.evaluation_stack = true;
    policy.execution.exit_trap_on_signal = false;
    policy.execution.incremental_pipes = true;
    policy.execution.incremental_redirections = true;
    policy.execution.ignore_file_fd_limit = true;
    policy.execution.private_redirection_backups = true;
    policy.execution.inherit_trap_status = true;
    policy.execution.functions_replace_hash = true;
    policy.execution.interpret_executable_text = true;
    policy.execution.preserve_ignored_signals = true;
    policy.execution.defer_foreground_interrupt = true;
    policy.execution.quote_trace = false;
    policy.execution.reuse_tail_subshell = true;
    policy.execution.stale_hash = StaleHash::ResumeSearch;
    policy.execution.substitution_errexit = SubstitutionErrexit::Independent;
    policy.execution.trace_after_assignments = true;
    policy.execution.validate_descriptors = DescriptorValidation::Distinct;
    policy.execution.verbose_input_verbatim = true;

    policy.expansion.backquote_line_reset = true;
    policy.expansion.aliases = AliasExpansion::CompleteCommand;
    policy.expansion.byte_strings = true;
    policy.expansion.caret_negates = false;
    policy.expansion.extended_arithmetic = false;
    policy.expansion.identifier_assignments_only = true;
    policy.expansion.joined_positional_length = true;
    policy.expansion.literal_home = true;
    policy.expansion.portable_bracket_classes = true;
    policy.expansion.skip_unset_patterns = true;
    policy.expansion.split_after_expansion = true;
    policy.expansion.split_positional_separately = true;
    policy.expansion.substitution_nul = SubstitutionNul::Discard;

    policy.startup.allow_pwd_dot_segments = true;
    policy.startup.buffer_script_input = true;
    policy.startup.closed_input_is_eof = true;
    policy.startup.continuous_line_numbers = true;
    policy.startup.default_path = "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin";
    policy.startup.eof_warning = "Use \"exit\" to leave shell.";
    policy.startup.exclusive_editor_options = false;
    policy.startup.fixed_eof_retries = 50;
    policy.startup.identity_defaults = false;
    policy.startup.interactive_editor_defaults = false;
    policy.startup.newline_on_eof = true;
    policy.startup.plus_invocation = true;
    policy.startup.preserve_terminal_echo = true;
    policy.startup.prompt_redirected_input = true;
    policy.startup.read_after_command = true;
    policy.startup.recover_interactive_input = true;
    policy.startup.script_descriptor_minimum = 10;
    policy.startup.suppress_first_boot = true;

    policy.variables.dynamic_lineno = false;
    policy.variables.keep_local_shadow = true;
    policy.variables.preserve_pipeline_binding = true;
    policy.variables.retain_local_export = true;
    policy.variables.readonly_pipeline_lookup = true;
    policy.variables.scope_prefix_attributes = true;
    policy.variables.supplies_pipestatus = false;
    policy.variables.track_last_argument = false;
    return profile;
}

inline constexpr auto dash_dialect =
    dash_profile({ShellDialect::Dash, "dash", "Dash", "Use experimental Dash script semantics"});

}  // namespace config

#endif  // CJSH_CORE_SRC_DIALECT_MODULES_DASH_DASH_DIALECT_H
