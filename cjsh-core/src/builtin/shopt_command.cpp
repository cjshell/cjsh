/*
  shopt_command.cpp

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

#include "shopt_command.h"

#include <algorithm>
#include <cstddef>
#include <iomanip>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "builtin_help.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"
#include "string_utils.h"

int shopt_command(const std::vector<std::string>& args, Shell* shell) {
    if (builtin_handle_help(
            args,
            {"Usage: shopt [-pqsu] [-o] [OPTNAME ...]",
             "Set, unset, or display shell behavior options.", "  -s  enable each OPTNAME",
             "  -u  disable each OPTNAME", "  -q  suppress output (query via exit status)",
             "  -p  print reusable shopt commands", "  -o  operate on set -o option names"})) {
        return 0;
    }
    bool reusable = false, quiet = false, set_options = false;
    std::optional<bool> change;
    size_t first = 1;
    for (; first < args.size(); ++first) {
        const auto& arg = args[first];
        if (arg == "--") {
            ++first;
            break;
        }
        if (arg.size() < 2 || arg.front() != '-') {
            break;
        }
        for (size_t i = 1; i < arg.size(); ++i) {
            switch (arg[i]) {
                case 'p':
                    reusable = true;
                    break;
                case 'q':
                    quiet = true;
                    break;
                case 'o':
                    set_options = true;
                    break;
                case 's':
                case 'u':
                    if (change && *change != (arg[i] == 's')) {
                        std::cerr
                            << "cjsh: shopt: cannot set and unset shell options simultaneously\n";
                        return 1;
                    }
                    change = arg[i] == 's';
                    break;
                default:
                    std::cerr << "cjsh: shopt: -" << arg[i] << ": invalid option\n";
                    return 2;
            }
        }
    }

    auto print_option_line = [&](std::string_view name, bool enabled) {
        if (quiet) {
            return;
        }
        if (reusable) {
            std::cout << (set_options ? "set " : "shopt ")
                      << (set_options ? (enabled ? "-o " : "+o ") : (enabled ? "-s " : "-u "))
                      << name << '\n';
        } else {
            std::cout << std::left << std::setw(20) << name << '\t' << (enabled ? "on" : "off")
                      << '\n';
        }
    };

    struct SelectedOption {
        std::string_view name;
        std::optional<ShellOption> option;
        bool is_posix_pseudo = false;
    };
    std::vector<SelectedOption> selected;
    const auto available = [set_options](const ShellOptionDescriptor& descriptor) {
        return descriptor.shopt == !set_options &&
               (!descriptor.bash_only || config::is_bash_mode()) &&
               (!descriptor.zsh_only || config::is_zsh_mode());
    };
    int status = 0;
    if (first == args.size()) {
        for (const auto& descriptor : get_shell_option_descriptors()) {
            if (available(descriptor) &&
                (!change || shell->get_shell_option(descriptor.option) == *change)) {
                selected.push_back({descriptor.name, descriptor.option, false});
            }
        }
        if (set_options) {
            const bool posix_enabled = config::is_posix_mode();
            if (!change || posix_enabled == *change) {
                selected.push_back({"posix", std::nullopt, true});
            }
        }
        std::sort(selected.begin(), selected.end(),
                  [](const auto& a, const auto& b) { return a.name < b.name; });
    } else {
        for (size_t i = first; i < args.size(); ++i) {
            if (set_options && args[i] == "posix") {
                selected.push_back({"posix", std::nullopt, true});
                continue;
            }
            const auto& descriptors = get_shell_option_descriptors();
            const auto found =
                std::find_if(descriptors.begin(), descriptors.end(),
                             [&](const auto& d) { return available(d) && args[i] == d.name; });
            if (found == descriptors.end()) {
                std::cerr << "cjsh: shopt: " << args[i] << ": invalid shell option name\n";
                status = 1;
            } else {
                selected.push_back({found->name, found->option, false});
            }
        }
    }
    for (const auto& entry : selected) {
        if (entry.is_posix_pseudo) {
            if (change && first < args.size()) {
                config::set_posix_mode(*change);
                continue;
            }
            const bool enabled = config::is_posix_mode();
            if (first < args.size() && !enabled) {
                status = 1;
            }
            print_option_line("posix", enabled);
            continue;
        }
        if (change && first < args.size()) {
            shell->set_shell_option(*entry.option, *change);
            continue;
        }
        const bool enabled = shell->get_shell_option(*entry.option);
        if (first < args.size() && !enabled) {
            status = 1;
        }
        print_option_line(entry.name, enabled);
    }
    return status;
}

namespace {
constexpr ZshOption zsh_options[] = {
    {"aliases", ShellOption::ExpandAliases, 0, true},
    {"allexport", ShellOption::Allexport, 'a'},
    {"appendcreate", ShellOption::AppendCreate},
    {"autocd", ShellOption::Autocd, 'J'},
    {"autolist", ShellOption::AutoList, '9', true},
    {"badpattern", ShellOption::BadPattern, '2', true, false, true},
    {"beep", ShellOption::Beep, 'B', true, false, true},
    {"bgnice", ShellOption::BgNice, '6', true},
    {"caseglob", ShellOption::Nocaseglob, 0, true, true},
    {"cdablevars", ShellOption::CdableVars, 'T'},
    {"clobber", ShellOption::Noclobber, 'C', true, true},
    {"clobberempty", ShellOption::ClobberEmpty},
    {"errexit", ShellOption::Errexit, 'e'},
    {"exec", ShellOption::Noexec, 'n', true, true},
    {"extendedglob", ShellOption::Extglob},
    {"functionargzero", ShellOption::FunctionArgZero, 0, true},
    {"glob", ShellOption::Noglob, 'F', true, true},
    {"globdots", ShellOption::Dotglob, '4'},
    {"globsubst", ShellOption::GlobSubst},
    {"hashcmds", ShellOption::Hashall, 0, true},
    {"hashdirs", ShellOption::HashDirs, 0, true},
    {"ignorebraces", ShellOption::BraceExpand, 'I', false, true, true},
    {"ksharrays", ShellOption::KshArrays},
    {"kshglob", ShellOption::KshGlob},
    {"listtypes", ShellOption::ListTypes, 'X', true},
    {"monitor", ShellOption::Monitor, 'm'},
    {"nomatch", ShellOption::Failglob, '3', true, false, true},
    {"notify", ShellOption::Notify, '5', true},
    {"nullglob", ShellOption::Nullglob, 'G'},
    {"pipefail", ShellOption::Pipefail},
    {"pushdsilent", ShellOption::PushdSilent, 'E'},
    {"rcs", ShellOption::Rcs, 'f', true, false, true},
    {"shwordsplit", ShellOption::ShWordSplit, 'y'},
    {"unset", ShellOption::Nounset, 'u', true, true},
    {"verbose", ShellOption::Verbose, 'v'},
    {"xtrace", ShellOption::Xtrace, 'x'}};
}  // namespace

std::optional<ZshOption> zsh_option(char flag) {
    for (auto entry : zsh_options) {
        if (entry.flag == flag && flag != 0) {
            entry.inverted = entry.flag_inverted;
            return entry;
        }
    }
    return std::nullopt;
}

std::string zsh_option_flags(const Shell& owner) {
    std::string flags;
    for (const auto& entry : zsh_options) {
        if (entry.flag && owner.get_shell_option(entry.option) != entry.flag_inverted) {
            flags += entry.flag;
        }
    }
    if (owner.get_interactive_mode()) {
        flags += 'i';
    }
    if (config::commands_from_stdin) {
        flags += 's';
    }
    std::sort(flags.begin(), flags.end());
    return flags;
}

std::optional<ZshOption> zsh_option(const std::string& name) {
    auto key = string_utils::to_lower_copy(name);
    key.erase(std::remove(key.begin(), key.end(), '_'), key.end());
    for (auto entry : zsh_options) {
        if (key == entry.name) {
            return entry;
        }
        if (key.size() == entry.name.size() + 2 && key.compare(0, 2, "no") == 0 &&
            std::string_view(key).substr(2) == entry.name) {
            entry.inverted = !entry.inverted;
            return entry;
        }
    }
    return std::nullopt;
}

void print_zsh_options(const Shell& owner, bool reusable) {
    for (const auto& entry : zsh_options) {
        const std::string name = (entry.default_on ? "no" : "") + std::string(entry.name);
        const bool changed =
            (owner.get_shell_option(entry.option) != entry.inverted) != entry.default_on;
        if (reusable) {
            std::cout << (changed ? "set -o " : "set +o ") << name << '\n';
        } else {
            std::cout << name << std::string(22 - std::min(name.size(), size_t{21}), ' ')
                      << (changed ? "on" : "off") << '\n';
        }
    }
}

bool zsh_option_enabled(const std::string& name, Shell* shell) {
    const auto entry = zsh_option(name);
    return entry && shell && shell->get_shell_option(entry->option) != entry->inverted;
}

int setopt_command(const std::vector<std::string>& args, Shell* shell) {
    const bool enable = args.front() == "setopt";
    if ((enable && builtin_handle_help(
                       args, {"Usage: setopt [OPTION ...]",
                              "Enable Zsh options. Without operands, list enabled options."})) ||
        (!enable && builtin_handle_help(
                        args, {"Usage: unsetopt [OPTION ...]",
                               "Disable Zsh options. Without operands, list disabled options."}))) {
        return 0;
    }
    if (args.size() == 1) {
        for (const auto& entry : zsh_options) {
            const bool enabled = shell->get_shell_option(entry.option) != entry.inverted;
            if ((enabled != entry.default_on) == enable) {
                std::cout << (entry.default_on ? "no" : "") << entry.name << '\n';
            }
        }
    }
    int status = 0;
    for (size_t i = 1; i < args.size(); ++i) {
        if (const auto entry = zsh_option(args[i])) {
            shell->set_shell_option(entry->option, enable != entry->inverted);
        } else {
            std::cerr << "cjsh: " << args.front() << ": no such option: " << args[i] << '\n';
            status = 1;
        }
    }
    return status;
}
