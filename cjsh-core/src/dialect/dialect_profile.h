/*
  dialect_profile.h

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

#ifndef CJSH_CORE_SRC_DIALECT_DIALECT_PROFILE_H
#define CJSH_CORE_SRC_DIALECT_DIALECT_PROFILE_H

#include <array>
#include <cstddef>
#include <initializer_list>

#include "dialect.h"
#include "grammar_rules.h"
#include "shell_option.h"

namespace config {

struct DialectPolicy {
    DialectRuntime runtime = DialectRuntime::Common;
    bool posix_grammar = false;
    bool extended_assignments = false;
    bool assignment_failure_aborts_list = false;
    bool brace_expansion = false;
    bool one_based_arrays = false;
    bool default_word_split = true;
    bool nomatch_errors = false;
    bool zsh_globbing = false;
    bool supplies_pipestatus = true;
    bool pipestatus_array = false;
    bool extended_dynamic_vars = false;
    bool bash_dynamic_vars = false;
    bool zsh_dynamic_vars = false;
    bool dynamic_random = false;
    bool dynamic_comp_wordbreaks = false;
    bool namerefs = false;
    bool reports_bad_subscripts = false;
    bool posix_job_notices = false;
    bool posix_signal_defaults = false;
    bool home_from_passwd = false;
    bool scoped_eval_and_source = false;
    bool interactive_aliases_only = false;
    bool interactive_huponexit = false;
    int invocation_error_status = 2;
    int syntax_error_status = 2;
    int sourced_syntax_error_status = 2;
    ShellOption extended_glob_option = ShellOption::Extglob;
};

struct DialectProfile {
    ShellDialect id;
    const char* name;
    const char* label;
    const char* description;
    const char* alias = nullptr;
    DialectPolicy policy{};
    syntax::GrammarRules grammar{id};
    std::array<bool, static_cast<size_t>(DialectFeature::Count)> features{};
    std::array<bool, static_cast<size_t>(ShellOption::Count)> option_defaults{};

    constexpr DialectProfile(ShellDialect dialect, const char* selector, const char* display_name,
                             const char* summary, const char* alternate = nullptr)
        : id(dialect), name(selector), label(display_name), description(summary), alias(alternate) {
        enable({ShellOption::Globskipdots, ShellOption::Hashall, ShellOption::Globasciiranges,
                ShellOption::Sourcepath});
    }

    constexpr const char* invocation() const {
        return alias ? alias : name;
    }

    constexpr bool option_default(ShellOption option) const {
        return option_defaults[static_cast<size_t>(option)];
    }

    constexpr void enable(std::initializer_list<DialectFeature> groups) {
        for (const auto group : groups) {
            features[static_cast<size_t>(group)] = true;
        }
    }

    constexpr void enable(std::initializer_list<ShellOption> options) {
        for (const auto option : options) {
            option_defaults[static_cast<size_t>(option)] = true;
        }
    }

    constexpr void enable_extensions() {
        policy.extended_assignments = true;
        policy.brace_expansion = true;
        policy.extended_dynamic_vars = true;
        policy.namerefs = true;
        grammar.enable_extensions();
        grammar.extended_glob = true;
        grammar.time_keyword = true;
        grammar.named_descriptor = true;
        grammar.quotes_in_double_quoted_parameter = true;
        grammar.bracket_arithmetic = true;
        grammar.control_escape_takes_quote = false;
    }
};

constexpr DialectProfile cjsh_profile(DialectProfile profile) {
    profile.enable_extensions();
    profile.policy.runtime = DialectRuntime::Native;
    profile.enable({DialectFeature::BashBuiltins});
    profile.policy.bash_dynamic_vars = true;
    profile.policy.reports_bad_subscripts = true;
    profile.policy.home_from_passwd = true;
    profile.policy.scoped_eval_and_source = true;
    profile.policy.interactive_huponexit = true;
    profile.policy.invocation_error_status = 1;
    profile.grammar.reject_in_loop_variable = true;
    profile.grammar.auto_background = true;
    profile.grammar.compact_function_body = true;
    profile.grammar.relaxed_compound_lists = true;
    profile.enable({ShellOption::Autocd, ShellOption::InteractiveComments});
    return profile;
}

constexpr DialectProfile posix_profile(DialectProfile profile) {
    // POSIX checks for an external command before it rejects a restricted builtin.
    profile.enable({DialectFeature::BashBuiltins});
    profile.policy.posix_grammar = true;
    profile.policy.posix_job_notices = true;
    profile.policy.posix_signal_defaults = true;
    profile.policy.interactive_huponexit = true;
    profile.enable({ShellOption::InteractiveComments});
    return profile;
}

}  // namespace config

#endif  // CJSH_CORE_SRC_DIALECT_DIALECT_PROFILE_H
