/*
  bash_dialect.h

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

#ifndef CJSH_CORE_SRC_DIALECT_MODULES_BASH_BASH_DIALECT_H
#define CJSH_CORE_SRC_DIALECT_MODULES_BASH_BASH_DIALECT_H

#include <optional>
#include <string>
#include <string_view>
#include "dialect.h"
#include "dialect_profile.h"
#include "shell_option.h"

namespace config {

void complete_bash_host(ic_completion_env_s* cenv, const std::string& prefix);
std::optional<std::string> bash_prompt_callback(const std::string& text);
std::optional<std::string_view> bash_help_options(std::string_view name);

constexpr DialectProfile bash_profile(DialectProfile profile) {
    profile.enable_extensions();
    profile.enable_shell_parameters();
    profile.prompt_callback = bash_prompt_callback;
    profile.complete_word = complete_bash_host;
    profile.help_options = bash_help_options;
    profile.enable({DialectFeature::ExtensionBuiltins, DialectFeature::ShoptOptions,
                    DialectFeature::CdableVars});
    auto& policy = profile.policy;
    policy.builtin.allow_empty_builtin = true;
    policy.builtin.command_any_match = true;
    policy.builtin.discard_coprocess_output = true;
    policy.builtin.discard_special_assignments = true;
    policy.builtin.extended_printf_formats = true;
    policy.builtin.force_exit = true;
    policy.builtin.job_error_status_one = true;
    policy.builtin.last_type_format = true;
    policy.builtin.list_functions_with_set = true;
    policy.builtin.local_option_snapshot = true;
    policy.builtin.multiple_limits = true;
    policy.builtin.numbered_history = true;
    policy.builtin.option_error_status_two = true;
    policy.builtin.print_all_declarations = true;
    policy.builtin.print_export_declarations = true;
    policy.builtin.quiet_shift = true;
    policy.builtin.reject_alias_paths = true;
    policy.builtin.reject_dash_paths = true;
    policy.builtin.reject_errexit_severity = true;
    policy.builtin.require_indexed_read = true;
    policy.builtin.reusable_symbolic_mask = true;
    policy.builtin.shopt_use_set_option_errors = true;
    policy.builtin.signal_table = true;
    policy.builtin.strict_exit = true;
    policy.builtin.strict_return = true;
    policy.builtin.truncate_printf_nul = true;
    policy.builtin.unset_functions_by_default = true;
    policy.builtin.verbose_eval = true;
    policy.errors.parameter_error_127 = true;
    policy.execution.assignment_failure_aborts_list = true;
    policy.execution.stale_hash = StaleHash::CheckOption;
    policy.execution.substitution_errexit = SubstitutionErrexit::ClearUnlessRequested;
    policy.execution.eval_caller_line = true;
    policy.execution.exit_disables_running_trap = true;
    policy.execution.exit_trap_in_function = true;
    policy.execution.fatal_assignment_errors = true;
    policy.execution.inherit_substitution_traps = true;
    policy.execution.list_installed_traps_only = true;
    policy.execution.posix_job_notices = true;
    policy.execution.prefix_signal_names = true;
    policy.execution.print_job_syntax = true;
    policy.execution.skip_readonly_prefix = true;
    policy.expansion.assignment_tilde = true;
    policy.expansion.expand_declaration_words = true;
    policy.expansion.expand_redirect_globs = true;
    policy.expansion.literal_tilde_separator = true;
    policy.expansion.split_positional_empty_ifs = true;
    policy.startup.check_window_option = true;
    policy.startup.interactive_aliases_only = true;
    policy.startup.pre_execution_prompt = true;
    policy.startup.suppress_first_boot = true;
    policy.variables.dynamic_comp_wordbreaks = true;
    policy.variables.dynamic_random = true;
    policy.variables.export_shadowed_globals = true;
    policy.variables.hash_order = true;
    policy.variables.inherit_local_attributes = true;
    policy.variables.list_append_reads_old_map = true;
    policy.variables.local_nameref = true;
    policy.variables.local_unset = true;
    policy.variables.pipestatus_array = true;
    policy.variables.readonly_pipeline_lookup = true;
    policy.variables.readonly_ppid = true;
    policy.variables.report_missing_subscript = true;
    policy.variables.reports_bad_subscripts = true;
    policy.variables.trace_array_source = true;
    profile.regex.report_errors = true;
    profile.grammar.condition_extended_glob = true;
    profile.grammar.dollar_quotes_in_quoted_operand = true;
    profile.grammar.require_assignment_builtin = true;
    profile.enable({ShellOption::Promptvars, ShellOption::Checkwinsize,
                    ShellOption::PatsubReplacement, ShellOption::Cmdhist, ShellOption::Progcomp,
                    ShellOption::Hostcomplete, ShellOption::InteractiveComments});
    return profile;
}

inline constexpr auto bash_dialect = bash_profile(
    {ShellDialect::Bash, "bash", "Bash", "Use experimental Bash 5.3 script semantics"});

}  // namespace config

#endif  // CJSH_CORE_SRC_DIALECT_MODULES_BASH_BASH_DIALECT_H
