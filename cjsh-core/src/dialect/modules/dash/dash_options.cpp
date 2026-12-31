/*
  dash_options.cpp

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

#include "dash_dialect.h"

#include <iostream>
#include <iterator>
#include <optional>
#include <string>

#include "dialect_options.h"
#include "flags.h"
#include "shell.h"
#include "shell_env.h"

namespace {

constexpr DialectOption options[] = {
    {"errexit", ShellOption::Errexit, 'e'},
    {"noglob", ShellOption::Noglob, 'f'},
    {"ignoreeof", ShellOption::Ignoreeof, 'I'},
    {"interactive", ShellOption::Count, 'i'},
    {"monitor", ShellOption::Monitor, 'm'},
    {"noexec", ShellOption::Noexec, 'n'},
    {"stdin", ShellOption::Count, 's'},
    {"xtrace", ShellOption::Xtrace, 'x'},
    {"verbose", ShellOption::Verbose, 'v'},
    {"vi", ShellOption::Vi, 'V'},
    {"emacs", ShellOption::Emacs, 'E'},
    {"noclobber", ShellOption::Noclobber, 'C'},
    {"allexport", ShellOption::Allexport, 'a'},
    {"notify", ShellOption::Notify, 'b'},
    {"nounset", ShellOption::Nounset, 'u'},
    {"privileged", ShellOption::Count, 'p'},
    {"nolog", ShellOption::Nolog},
    {"debug", ShellOption::Count},
};

std::optional<DialectOption> by_name(const std::string& name) {
    for (auto entry : options) {
        if (entry.name == name) {
            return entry;
        }
    }
    return std::nullopt;
}

std::optional<DialectOption> by_flag(char flag) {
    for (auto entry : options) {
        if (entry.flag == flag && flag) {
            if (flag == 'V') {
                entry.excludes = ShellOption::Emacs;
            } else if (flag == 'E') {
                entry.excludes = ShellOption::Vi;
            }
            return entry;
        }
    }
    return std::nullopt;
}

bool enabled(const Shell& owner, const DialectOption& option) {
    const bool initial = (option.flag == 's' && config::commands_from_stdin) ||
                         (option.flag == 'i' && owner.get_interactive_mode());
    return option.enabled(owner, initial);
}

std::string flags_for(const Shell& owner) {
    std::string result;
    for (auto it = std::rbegin(options); it != std::rend(options); ++it) {
        if (it->flag && enabled(owner, *it)) {
            result += it->flag;
        }
    }
    return result;
}

template <class ReadOption>
void write_options(bool reusable, ReadOption read) {
    if (!reusable) {
        std::cout << "Current option settings\n";
    }
    for (const auto& entry : options) {
        const bool value = read(entry);
        if (reusable) {
            std::cout << (value ? "set -o " : "set +o ") << entry.name << '\n';
        } else {
            std::cout << entry.name << std::string(16 - entry.name.size(), ' ')
                      << (value ? "on" : "off") << '\n';
        }
    }
}

void print_options(const Shell& owner, bool reusable) {
    write_options(reusable, [&](const auto& option) { return enabled(owner, option); });
}

void startup_query(const flags::ParseResult& result, bool reusable) {
    // An invocation query precedes the selection of defaults. Unspecified options display as on.
    write_options(reusable, [&](const auto& option) {
        if (option.flag == 'i') {
            return result.interactive.value_or(true);
        }
        if (option.flag == 's') {
            return result.read_stdin.value_or(true);
        }
        for (auto it = result.shell_options.rbegin(); it != result.shell_options.rend(); ++it) {
            if (it->first == option.name) {
                return it->second;
            }
        }
        return true;
    });
}

}  // namespace

constexpr DialectOptions config::dash_options = [] {
    DialectOptions mapping{std::begin(options), std::end(options), by_name, by_flag,
                           flags_for,           print_options,     nullptr};
    mapping.exclusive = true;
    mapping.separate_arguments = true;
    mapping.apply_in_order = true;
    mapping.startup_query = startup_query;
    return mapping;
}();
