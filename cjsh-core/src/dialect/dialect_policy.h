/*
  dialect_policy.h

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

#ifndef CJSH_CORE_SRC_DIALECT_DIALECT_POLICY_H
#define CJSH_CORE_SRC_DIALECT_DIALECT_POLICY_H

#include <cstdint>

#include "shell_option.h"

namespace config {

// A shell can read each substitution separately, read the entire command at once,
// or expand aliases when it executes a pipeline.
enum class AliasExpansion : std::uint8_t {
    SeparateSubstitutions,
    CompleteCommand,
    Pipeline
};

enum class SubstitutionErrexit : std::uint8_t {
    Inherit,
    ClearUnlessRequested,
    Independent
};
enum class StaleHash : std::uint8_t {
    Rescan,
    CheckOption,
    ResumeSearch
};
enum class DescriptorValidation : std::uint8_t {
    Default,
    Distinct,
    All
};
enum class SubstitutionNul : std::uint8_t {
    Warn,
    Discard,
    Retain
};

struct DialectPolicy {
    struct Builtin {
        bool allow_empty_builtin = false;
        bool arithmetic_exit = false;
        bool arithmetic_shift = false;
        bool catch_script_errors = false;
        bool command_any_match = false;
        bool compact_umask = false;
        bool directory_stack_options = false;
        bool discard_coprocess_output = false;
        bool discard_special_assignments = false;
        bool echo_escapes = false;
        bool extended_escapes = true;
        bool extended_aliases = false;
        bool extended_printf_formats = false;
        bool fatal_option_errors = false;
        bool force_exit = false;
        bool intercept_builtin_help = false;
        bool job_error_status_one = false;
        bool last_type_format = false;
        bool list_functions_with_set = false;
        bool literal_builtin_operand = false;
        bool literal_eval_operands = false;
        bool local_getopts = false;
        bool local_option_snapshot = false;
        bool login_exec = false;
        bool loop_error_status_two = false;
        bool multibyte_printf = false;
        bool multiple_limits = false;
        bool numbered_history = false;
        bool option_error_status_two = false;
        bool optional_posix_builtins = false;
        bool print_all_declarations = false;
        bool print_export_declarations = false;
        bool quiet_shift = false;
        bool recover_failed_exec = false;
        bool reject_alias_paths = false;
        bool reject_dash_paths = false;
        bool reject_errexit_severity = false;
        bool reject_extra_unalias_operands = false;
        bool require_indexed_read = false;
        bool reusable_symbolic_mask = false;
        bool scoped_eval_and_source = false;
        bool shopt_use_set_option_errors = false;
        bool show_errexit_severity = false;
        bool signal_table = false;
        bool smart_cd = false;
        // exit with too many operands ends the input line, or the shell for -c and a subshell.
        bool strict_exit = false;
        bool strict_return = false;
        bool strict_test_operands = false;
        bool top_level_local = false;
        bool truncate_printf_nul = false;
        bool unset_functions_by_default = false;
        bool unset_status_zero = false;
        bool verbose_eval = false;
    } builtin;

    struct Variables {
        bool dense_arrays = false;
        bool dynamic_comp_wordbreaks = false;
        bool dynamic_random = false;
        bool export_shadowed_globals = false;
        bool extended_assignments = false;
        bool extended_dynamic_vars = false;
        bool group_parameters = false;
        bool hash_order = false;
        bool inherit_local_attributes = false;
        bool local_nameref = false;
        bool local_unset = false;
        bool keep_local_shadow = false;
        bool retain_local_export = false;
        // Restore attributes with temporary prefixes. Use normal variable writes for persistent
        // ones.
        bool scope_prefix_attributes = false;
        // In map=([key]+=value), += reads the value that the map had before the assignment.
        bool list_append_reads_old_map = false;
        bool namerefs = false;
        bool one_based_arrays = false;
        bool pipestatus_array = false;
        bool positional_parameters = false;
        bool preserve_pipeline_binding = false;
        bool readonly_pipeline_lookup = false;
        bool readonly_pipestatus = false;
        bool readonly_ppid = false;
        bool report_missing_subscript = false;
        bool reports_bad_subscripts = false;
        bool shell_option_variables = false;
        bool short_machine_names = false;
        bool dynamic_lineno = true;
        bool track_last_argument = true;
        bool supplies_pipestatus = true;
        bool terminal_parameters = false;
        bool trace_array_source = false;
        bool typeset_attributes = false;
    } variables;

    struct Expansion {
        bool array_conditions = false;
        bool assignment_tilde = false;
        bool brace_expansion = false;
        bool backquote_line_reset = false;
        bool byte_strings = false;
        bool caret_negates = true;
        bool portable_bracket_classes = false;
        bool default_word_split = true;
        bool equals_expansion = false;
        AliasExpansion aliases = AliasExpansion::SeparateSubstitutions;
        bool expand_declaration_words = false;
        bool expand_redirect_globs = false;
        bool extended_brace_ranges = false;
        ShellOption extended_glob_option = ShellOption::Extglob;
        bool extended_arithmetic = true;
        bool extended_patterns = false;
        bool floating_arithmetic = false;
        bool globignore = false;
        bool implicit_condition_extglob = true;
        bool join_arrays_with_ifs = false;
        bool late_braces = false;
        bool literal_tilde_separator = false;
        bool literal_home = false;
        bool identifier_assignments_only = false;
        bool skip_unset_patterns = false;
        bool split_after_expansion = false;
        bool split_positional_separately = false;
        bool nomatch_errors = false;
        bool nul_ifs = false;
        bool parameter_transforms = false;
        bool preserve_substitution_quotes = false;
        bool retain_empty_fields = false;
        SubstitutionNul substitution_nul = SubstitutionNul::Warn;
        bool joined_positional_length = false;
        bool split_positional_empty_ifs = false;
        bool qualified_globs = false;
    } expansion;

    struct Execution {
        bool allexport_functions = false;
        bool allow_clobber_empty = false;
        bool argv0 = false;
        bool assignment_failure_aborts_list = false;
        StaleHash stale_hash = StaleHash::Rescan;
        bool functions_replace_hash = false;
        SubstitutionErrexit substitution_errexit = SubstitutionErrexit::Inherit;
        bool detach_async_input = false;
        bool eval_caller_line = false;
        bool evaluation_stack = false;
        bool explicit_path_errors = false;
        bool fatal_assignment_errors = false;
        bool function_arg_zero = false;
        bool function_relative_lines = false;
        bool hash_paths = false;
        bool implicit_redirect_command = false;
        bool inherit_substitution_traps = false;
        bool inherit_trap_status = false;
        bool interpret_executable_text = false;
        bool list_installed_traps_only = false;
        bool multiline_functions = false;
        bool parse_eval_as_unit = false;
        bool pipeline_words_first = false;
        bool posix_job_notices = false;
        bool posix_signal_defaults = false;
        bool preserve_ignored_signals = false;
        bool defer_foreground_interrupt = false;
        bool exit_trap_in_function = false;
        bool exit_trap_on_signal = true;
        // An exit in the action of a DEBUG, ERR, or RETURN trap keeps that trap from running again.
        bool exit_disables_running_trap = false;
        bool prefix_signal_names = false;
        bool print_job_syntax = false;
        bool quote_function_names = false;
        bool redirect_before_assignment = false;
        // Start each stage with its own pipe and the previous reader.
        bool incremental_pipes = false;
        // Expand each document and save only the descriptors that the next operation replaces.
        bool incremental_redirections = false;
        bool ignore_file_fd_limit = false;
        // Some shells expose their saved descriptors to nested duplications.
        bool private_redirection_backups = false;
        bool require_append_target = false;
        bool scoped_traps = false;
        bool skip_readonly_prefix = false;
        bool stop_failed_expansion = false;
        bool stop_readonly_assignment = false;
        bool tail_exec_groups = false;
        bool reuse_tail_subshell = false;
        bool trace_after_assignments = false;
        bool trace_redirections = false;
        bool quote_trace = true;
        bool verbose_input_verbatim = false;
        bool try_blocks = false;
        DescriptorValidation validate_descriptors = DescriptorValidation::Default;
    } execution;

    struct Startup {
        bool plus_invocation = false;
        bool read_after_command = false;
        int script_descriptor_minimum = 0;
        bool buffer_script_input = false;
        bool closed_input_is_eof = false;
        bool recover_interactive_input = false;
        bool check_window_option = false;
        bool interactive_editor_defaults = true;
        bool prompt_redirected_input = false;
        bool exclusive_editor_options = true;
        bool identity_defaults = true;
        bool allow_pwd_dot_segments = false;
        const char* default_path = nullptr;
        bool home_from_passwd = false;
        bool interactive_aliases_only = false;
        bool interactive_huponexit = false;
        bool pre_execution_prompt = false;
        bool suppress_first_boot = false;
        bool preserve_terminal_echo = false;
        bool continuous_line_numbers = false;
        const char* eof_warning = "Use 'exit' to leave the shell.";
        bool newline_on_eof = false;
        unsigned fixed_eof_retries = 0;
    } startup;

    struct Errors {
        // A non-null message makes failure to open a pipeline or substitution fatal.
        const char* fatal_pipe_error = nullptr;
        int redirection_status = 1;
        int source_error_status = 1;
        bool parameter_error_127 = false;
        int invocation_error_status = 2;
        bool source_error_context = false;
        int sourced_syntax_error_status = 2;
        int syntax_error_status = 2;
    } errors;
};

}  // namespace config

#endif  // CJSH_CORE_SRC_DIALECT_DIALECT_POLICY_H
