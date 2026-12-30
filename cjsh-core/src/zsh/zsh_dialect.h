/*
  zsh_dialect.h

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

#ifndef CJSH_CORE_SRC_ZSH_ZSH_DIALECT_H
#define CJSH_CORE_SRC_ZSH_ZSH_DIALECT_H

#include "dialect.h"
#include "dialect_profile.h"
#include "shell_option.h"

namespace config {

constexpr DialectProfile zsh_profile(DialectProfile profile) {
    profile.enable_extensions();
    profile.enable(
        {DialectFeature::ZshBuiltins, DialectFeature::ZshOptions, DialectFeature::CdableVars});
    auto& policy = profile.policy;
    policy.runtime = DialectRuntime::Zsh;
    policy.one_based_arrays = true;
    policy.default_word_split = false;
    policy.nomatch_errors = true;
    policy.zsh_globbing = true;
    policy.supplies_pipestatus = false;
    policy.zsh_dynamic_vars = true;
    policy.dynamic_random = true;
    policy.posix_signal_defaults = true;
    policy.home_from_passwd = true;
    policy.extended_glob_option = ShellOption::KshGlob;
    policy.syntax_error_status = 1;
    policy.sourced_syntax_error_status = 126;

    auto& grammar = profile.grammar;
    grammar.background_separator = true;
    grammar.check_zsh_substitutions = true;
    grammar.short_loops = true;
    grammar.zsh_loops = true;
    grammar.zsh_groups = true;
    grammar.zsh_background = true;
    grammar.zsh_functions = true;
    grammar.zsh_parameters = true;
    grammar.zsh_assignments = true;
    grammar.zsh_globs = true;
    grammar.zsh_redirections = true;
    grammar.zsh_regex = true;

    profile.enable(
        {ShellOption::Lastpipe,   ShellOption::Rcs,           ShellOption::BadPattern,
         ShellOption::ShortLoops, ShellOption::PromptPercent, ShellOption::AppendHistory,
         ShellOption::Multibyte,  ShellOption::Multios,       ShellOption::FunctionArgZero,
         ShellOption::CaseMatch,  ShellOption::Equals,        ShellOption::GlobalExport,
         ShellOption::BgNice,     ShellOption::CheckJobs,     ShellOption::CheckRunningJobs,
         ShellOption::AutoList,   ShellOption::AutoMenu,      ShellOption::ListAmbiguous,
         ShellOption::Beep,       ShellOption::ListTypes,     ShellOption::Notify,
         ShellOption::Globstar,   ShellOption::Huponexit});
    return profile;
}

}  // namespace config

#endif  // CJSH_CORE_SRC_ZSH_ZSH_DIALECT_H
