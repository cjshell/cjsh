/*
  cjsh_dialect.h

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

#ifndef CJSH_CORE_SRC_DIALECT_MODULES_CJSH_CJSH_DIALECT_H
#define CJSH_CORE_SRC_DIALECT_MODULES_CJSH_CJSH_DIALECT_H

#include "dialect.h"
#include "dialect_profile.h"
#include "shell_option.h"

namespace config {

constexpr DialectProfile cjsh_profile(DialectProfile profile) {
    profile.enable_extensions();
    profile.enable_shell_parameters();
    auto& policy = profile.policy;
    policy.builtin.force_exit = true;
    policy.builtin.intercept_builtin_help = true;
    policy.builtin.recover_failed_exec = true;
    policy.builtin.reject_extra_unalias_operands = true;
    policy.builtin.require_indexed_read = true;
    policy.builtin.scoped_eval_and_source = true;
    policy.builtin.show_errexit_severity = true;
    policy.builtin.smart_cd = true;
    policy.builtin.strict_exit = true;
    policy.builtin.strict_return = true;
    policy.errors.invocation_error_status = 1;
    policy.errors.parameter_error_127 = true;
    policy.execution.exit_disables_running_trap = true;
    policy.execution.exit_trap_in_function = true;
    policy.expansion.aliases = AliasExpansion::Pipeline;
    policy.expansion.preserve_substitution_quotes = true;
    policy.startup.home_from_passwd = true;
    policy.startup.interactive_huponexit = true;
    policy.variables.export_shadowed_globals = true;
    policy.variables.list_append_reads_old_map = true;
    policy.variables.reports_bad_subscripts = true;
    profile.enable({DialectFeature::ExtensionBuiltins});
    profile.grammar.reject_in_loop_variable = true;
    profile.grammar.auto_background = true;
    profile.grammar.dollar_quotes_in_quoted_operand = true;
    profile.grammar.compact_function_body = true;
    profile.grammar.relaxed_compound_lists = true;
    profile.enable({ShellOption::Autocd, ShellOption::InteractiveComments});
    return profile;
}

inline constexpr auto cjsh_dialect =
    cjsh_profile({ShellDialect::Cjsh, "cjsh", "cjsh", "Use native cjsh semantics"});

}  // namespace config

#endif  // CJSH_CORE_SRC_DIALECT_MODULES_CJSH_CJSH_DIALECT_H
