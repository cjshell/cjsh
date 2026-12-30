/*
  posix_dialect.h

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

#ifndef CJSH_CORE_SRC_DIALECT_MODULES_POSIX_POSIX_DIALECT_H
#define CJSH_CORE_SRC_DIALECT_MODULES_POSIX_POSIX_DIALECT_H

#include "dialect.h"
#include "dialect_profile.h"
#include "dialect_syntax.h"
#include "shell_option.h"

namespace config {

extern const syntax::DialectValidation posix_validation;

constexpr DialectProfile posix_profile(DialectProfile profile) {
    // POSIX checks for an external command before it rejects a restricted builtin.
    profile.enable({DialectFeature::ExtensionBuiltins});
    auto& policy = profile.policy;
    policy.builtin.force_exit = true;
    policy.execution.posix_job_notices = true;
    policy.execution.posix_signal_defaults = true;
    profile.grammar.posix = true;
    profile.grammar.validation = &posix_validation;
    policy.startup.interactive_huponexit = true;
    profile.enable({ShellOption::InteractiveComments});
    return profile;
}

inline constexpr auto posix_dialect =
    posix_profile({ShellDialect::Posix, "posix", "POSIX", "Use strict POSIX semantics", "sh"});

}  // namespace config

#endif  // CJSH_CORE_SRC_DIALECT_MODULES_POSIX_POSIX_DIALECT_H
