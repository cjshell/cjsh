/*
  zsh_prefixes.cpp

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

#include <cstddef>
#include <set>
#include <string>
#include <vector>

#include "builtin.h"
#include "dialect/modules/zsh/zsh_dialect.h"
#include "dialect_builtins.h"
#include "dialect_prefixes.h"
#include "interpreter.h"
#include "shell.h"
#include "shell_option.h"

namespace {
// Zsh treats the first option as the program name if it cannot parse the option list.
size_t command_options(const std::vector<std::string>& args, size_t first, std::set<char>& flags) {
    size_t i = first;
    for (; i < args.size(); ++i) {
        const auto& option = args[i];
        if (option.size() < 2 || option.front() != '-' || option == "--") {
            break;
        }
        if (option.find_first_not_of("pvV", 1) != std::string::npos) {
            flags.clear();
            return first;
        }
        flags.insert(option.begin() + 1, option.end());
    }
    // Only a lookup accepts several option words.
    if (i > first + 1 && !flags.count('v') && !flags.count('V')) {
        flags.clear();
        return first;
    }
    return i < args.size() && args[i] == "--" ? i + 1 : i;
}

PrefixScope prefix_scope(Shell& owner, const std::vector<std::string>& args, size_t first,
                         size_t* program) {
    const auto* interpreter = owner.get_interpreter();
    if (first >= args.size() || (interpreter && interpreter->resolves_to_function(args[first]))) {
        return PrefixScope::Shell;
    }
    const auto* builtins = owner.get_builtins();
    bool require_builtin = false;
    while (first < args.size()) {
        if (program) {
            *program = first;
        }
        const auto& name = args[first++];
        if (!builtins || !builtins->is_builtin_or_runtime_command(name)) {
            return require_builtin ? PrefixScope::MissingBuiltin : PrefixScope::Command;
        }
        if (builtin_has_flag(name, kFlagBuiltinPrefix)) {
            if (first == args.size()) {
                return PrefixScope::Assignment;
            }
            require_builtin = true;
            continue;
        }
        require_builtin = false;
        if (builtin_has_flag(name, kFlagExec) && first < args.size() &&
            (args[first] != "-" || first + 1 < args.size())) {
            return PrefixScope::Command;
        }
        if (!builtin_has_flag(name, kFlagCommandPrefix)) {
            return PrefixScope::Shell;
        }
        std::set<char> flags;
        first = command_options(args, first, flags);
        if (flags.count('v') || flags.count('V')) {
            return PrefixScope::Shell;
        }
        if (first == args.size()) {
            return PrefixScope::Empty;
        }
        if (!owner.get_shell_option(ShellOption::PosixBuiltins)) {
            if (program) {
                *program = first;
            }
            return PrefixScope::Command;
        }
    }
    return PrefixScope::Shell;
}

}  // namespace

constexpr DialectPrefixes config::zsh_prefixes{command_options, prefix_scope};
