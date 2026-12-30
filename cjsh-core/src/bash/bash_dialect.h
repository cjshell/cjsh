/*
  bash_dialect.h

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

#ifndef CJSH_CORE_SRC_BASH_BASH_DIALECT_H
#define CJSH_CORE_SRC_BASH_BASH_DIALECT_H

#include "dialect.h"
#include "dialect_profile.h"
#include "shell_option.h"

namespace config {

constexpr DialectProfile bash_profile(DialectProfile profile) {
    profile.enable_extensions();
    profile.enable(
        {DialectFeature::BashBuiltins, DialectFeature::BashOptions, DialectFeature::CdableVars});
    auto& policy = profile.policy;
    policy.runtime = DialectRuntime::Bash;
    policy.assignment_failure_aborts_list = true;
    policy.pipestatus_array = true;
    policy.bash_dynamic_vars = true;
    policy.dynamic_random = true;
    policy.dynamic_comp_wordbreaks = true;
    policy.reports_bad_subscripts = true;
    policy.posix_job_notices = true;
    policy.interactive_aliases_only = true;
    profile.grammar.condition_extended_glob = true;
    profile.grammar.require_assignment_builtin = true;
    profile.enable({ShellOption::Promptvars, ShellOption::Checkwinsize,
                    ShellOption::PatsubReplacement, ShellOption::Cmdhist, ShellOption::Progcomp,
                    ShellOption::Hostcomplete, ShellOption::InteractiveComments});
    return profile;
}

}  // namespace config

#endif  // CJSH_CORE_SRC_BASH_BASH_DIALECT_H
