/*
  dialect_policy.h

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

#ifndef CJSH_CORE_SRC_DIALECT_DIALECT_POLICY_H
#define CJSH_CORE_SRC_DIALECT_DIALECT_POLICY_H

#include "shell_option.h"

namespace config {

struct DialectPolicy {
    struct Builtin {
        bool allow_empty_builtin = false;
        bool arithmetic_exit = false;
        bool arithmetic_shift = false;
        bool command_any_match = false;
        bool compact_umask = false;
        bool directory_stack_options = false;
        bool discard_special_assignments = false;
        bool echo_escapes = false;
        bool extended_aliases = false;
        bool extended_printf_formats = false;
        bool extended_read = false;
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
        bool show_errexit_severity = false;
        bool signal_table = false;
        bool smart_cd = false;
        bool strict_return = false;
        bool strict_test_operands = false;
        bool top_level_local = false;
        bool truncate_printf_nul = false;
        bool unset_functions_by_default = false;
        bool unset_status_zero = false;
        bool verbose_eval = false;
        bool whence_options = false;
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
        bool namerefs = false;
        bool one_based_arrays = false;
        bool pipestatus_array = false;
        bool positional_parameters = false;
        bool readonly_pipeline_lookup = false;
        bool readonly_pipestatus = false;
        bool readonly_ppid = false;
        bool report_missing_subscript = false;
        bool reports_bad_subscripts = false;
        bool shell_option_variables = false;
        bool short_machine_names = false;
        bool supplies_pipestatus = true;
        bool terminal_parameters = false;
        bool trace_array_source = false;
        bool typeset_attributes = false;
    } variables;

    struct Expansion {
        bool array_conditions = false;
        bool assignment_tilde = false;
        bool brace_expansion = false;
        bool default_word_split = true;
        bool equals_expansion = false;
        bool expand_command_aliases = false;
        bool expand_declaration_words = false;
        bool expand_redirect_globs = false;
        bool extended_brace_ranges = false;
        ShellOption extended_glob_option = ShellOption::Extglob;
        bool extended_patterns = false;
        bool floating_arithmetic = false;
        bool globignore = false;
        bool implicit_condition_extglob = true;
        bool join_arrays_with_ifs = false;
        bool late_braces = false;
        bool literal_tilde_separator = false;
        bool nomatch_errors = false;
        bool nul_ifs = false;
        bool parameter_transforms = false;
        bool preserve_substitution_quotes = false;
        bool retain_empty_fields = false;
        bool retain_nul = false;
        bool split_positional_empty_ifs = false;
        bool qualified_globs = false;
    } expansion;

    struct Execution {
        bool allexport_functions = false;
        bool allow_clobber_empty = false;
        bool argv0 = false;
        bool assignment_failure_aborts_list = false;
        bool check_hash_option = false;
        bool clear_substitution_errexit = false;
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
        bool list_installed_traps_only = false;
        bool multiline_functions = false;
        bool parse_eval_as_unit = false;
        bool pipeline_words_first = false;
        bool posix_job_notices = false;
        bool posix_signal_defaults = false;
        bool prefix_signal_names = false;
        bool print_job_syntax = false;
        bool quote_function_names = false;
        bool redirect_before_assignment = false;
        bool require_append_target = false;
        bool scoped_traps = false;
        bool skip_readonly_prefix = false;
        bool stop_failed_expansion = false;
        bool stop_readonly_assignment = false;
        bool tail_exec_groups = false;
        bool trace_redirections = false;
        bool try_blocks = false;
        bool validate_descriptors = false;
    } execution;

    struct Startup {
        bool check_window_option = false;
        bool home_from_passwd = false;
        bool interactive_aliases_only = false;
        bool interactive_huponexit = false;
        bool pre_execution_prompt = false;
        bool suppress_first_boot = false;
    } startup;

    struct Errors {
        bool parameter_error_127 = false;
        int invocation_error_status = 2;
        bool source_error_context = false;
        int sourced_syntax_error_status = 2;
        int syntax_error_status = 2;
    } errors;
};

}  // namespace config

#endif  // CJSH_CORE_SRC_DIALECT_DIALECT_POLICY_H
