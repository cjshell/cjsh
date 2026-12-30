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
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "builtin_help.h"
#include "interpreter.h"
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
        return descriptor.shopt == !set_options && descriptor.available();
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
    {"aliasfuncdef", ShellOption::AliasFuncDef},
    {"allexport", ShellOption::Allexport, 'a'},
    {"alwaystoend", ShellOption::AlwaysToEnd},
    {"appendcreate", ShellOption::AppendCreate},
    {"appendhistory", ShellOption::AppendHistory, 0, true},
    {"autocd", ShellOption::Autocd, 'J'},
    {"autocontinue", ShellOption::AutoContinue},
    {"autolist", ShellOption::AutoList, '9', true},
    {"automenu", ShellOption::AutoMenu, 0, true},
    {"badpattern", ShellOption::BadPattern, '2', true, false, true},
    {"beep", ShellOption::Beep, 'B', true, false, true},
    {"bgnice", ShellOption::BgNice, '6', true},
    {"braceccl", ShellOption::BraceCcl},
    {"caseglob", ShellOption::Nocaseglob, 0, true, true},
    {"casematch", ShellOption::CaseMatch, 0, true},
    {"cdablevars", ShellOption::CdableVars, 'T'},
    {"checkjobs", ShellOption::CheckJobs, 0, true},
    {"checkrunningjobs", ShellOption::CheckRunningJobs, 0, true},
    {"clobber", ShellOption::Noclobber, 'C', true, true},
    {"clobberempty", ShellOption::ClobberEmpty},
    {"completeinword", ShellOption::CompleteInWord},
    {"cshnullcmd", ShellOption::CshNullCmd},
    {"emacs", ShellOption::Emacs},
    {"equals", ShellOption::Equals, 0, true},
    {"errexit", ShellOption::Errexit, 'e'},
    {"exec", ShellOption::Noexec, 'n', true, true},
    {"extendedglob", ShellOption::Extglob},
    {"extendedhistory", ShellOption::ExtendedHistory},
    {"functionargzero", ShellOption::FunctionArgZero, 0, true},
    {"glob", ShellOption::Noglob, 'F', true, true},
    {"globalexport", ShellOption::GlobalExport, 0, true},
    {"globdots", ShellOption::Dotglob, '4'},
    {"globsubst", ShellOption::GlobSubst},
    {"hashcmds", ShellOption::Hashall, 0, true},
    {"hashdirs", ShellOption::HashDirs, 0, true},
    {"ignorebraces", ShellOption::BraceExpand, 'I', false, true, true},
    {"hup", ShellOption::Huponexit, 0, true},
    {"incappendhistory", ShellOption::IncAppendHistory},
    {"incappendhistorytime", ShellOption::IncAppendHistoryTime},
    {"interactive", ShellOption::Interactive},
    {"interactivecomments", ShellOption::InteractiveComments},
    {"ksharrays", ShellOption::KshArrays},
    {"kshglob", ShellOption::KshGlob},
    {"kshzerosubscript", ShellOption::KshZeroSubscript},
    {"listambiguous", ShellOption::ListAmbiguous, 0, true},
    {"listtypes", ShellOption::ListTypes, 'X', true},
    {"localoptions", ShellOption::LocalOptions},
    {"localpatterns", ShellOption::LocalPatterns},
    {"localtraps", ShellOption::LocalTraps},
    {"monitor", ShellOption::Monitor, 'm'},
    {"menucomplete", ShellOption::MenuComplete, 'Y'},
    {"multibyte", ShellOption::Multibyte, 0, true},
    {"multios", ShellOption::Multios, 0, true},
    {"nomatch", ShellOption::Failglob, '3', true, false, true},
    {"notify", ShellOption::Notify, '5', true},
    {"nullglob", ShellOption::Nullglob, 'G'},
    {"numericglobsort", ShellOption::NumericGlobSort},
    {"pathdirs", ShellOption::PathDirs, 'Q'},
    {"pipefail", ShellOption::Pipefail},
    {"posixaliases", ShellOption::PosixAliases},
    {"posixbuiltins", ShellOption::PosixBuiltins},
    {"printeightbit", ShellOption::PrintEightBit},
    {"promptbang", ShellOption::PromptBang},
    {"promptpercent", ShellOption::PromptPercent, 0, true},
    {"promptsubst", ShellOption::PromptSubst},
    {"pushdsilent", ShellOption::PushdSilent, 'E'},
    {"rcexpandparam", ShellOption::RcExpandParam, 'P'},
    {"rcs", ShellOption::Rcs, 'f', true, false, true},
    {"shglob", ShellOption::ShGlob},
    {"shnullcmd", ShellOption::ShNullCmd},
    {"shortloops", ShellOption::ShortLoops, 0, true},
    {"shortrepeat", ShellOption::ShortRepeat},
    {"shwordsplit", ShellOption::ShWordSplit, 'y'},
    {"unset", ShellOption::Nounset, 'u', true, true},
    {"verbose", ShellOption::Verbose, 'v'},
    {"vi", ShellOption::Vi},
    {"xtrace", ShellOption::Xtrace, 'x'},
    {"zle", ShellOption::Zle}};

bool emulation_default(const ZshOption& entry, std::string_view mode) {
    const bool sh = mode == "sh" || mode == "ksh";
    switch (entry.option) {
        case ShellOption::AliasFuncDef:
        case ShellOption::AppendCreate:
        case ShellOption::InteractiveComments:
        case ShellOption::KshArrays:
        case ShellOption::PosixAliases:
        case ShellOption::PosixBuiltins:
        case ShellOption::PromptSubst:
        case ShellOption::ShGlob:
        case ShellOption::ShNullCmd:
        case ShellOption::ShWordSplit:
            return sh;
        case ShellOption::CshNullCmd:
            return mode == "csh";
        case ShellOption::BadPattern:
        case ShellOption::BgNice:
        case ShellOption::Failglob:
        case ShellOption::ShortLoops:
        case ShellOption::FunctionArgZero:
        case ShellOption::PromptPercent:
            return !sh;
        case ShellOption::Equals:
        case ShellOption::GlobalExport:
            return mode == "zsh";
        case ShellOption::BraceExpand:
            return mode == "sh";
        case ShellOption::GlobSubst:
            return mode != "zsh";
        case ShellOption::KshGlob:
        case ShellOption::LocalOptions:
        case ShellOption::LocalTraps:
        case ShellOption::PromptBang:
            return mode == "ksh";
        case ShellOption::CheckJobs:
        case ShellOption::CheckRunningJobs:
        case ShellOption::Huponexit:
        case ShellOption::Multios:
        case ShellOption::Notify:
            return mode == "zsh";
        case ShellOption::Nounset:
            return mode != "csh";
        default:
            return entry.default_on;
    }
}

bool reset_option(ShellOption option, bool all) {
    switch (option) {
        case ShellOption::Interactive:
        case ShellOption::Zle:
        case ShellOption::Monitor:
            return false;
        case ShellOption::Emacs:
        case ShellOption::Vi:
        case ShellOption::AutoContinue:
        case ShellOption::AutoList:
        case ShellOption::Beep:
        case ShellOption::ClobberEmpty:
        case ShellOption::Hashall:
        case ShellOption::HashDirs:
        case ShellOption::InteractiveComments:
        case ShellOption::ListTypes:
        case ShellOption::AppendHistory:
        case ShellOption::IncAppendHistory:
        case ShellOption::IncAppendHistoryTime:
        case ShellOption::Multibyte:
        case ShellOption::Nocaseglob:
        case ShellOption::Notify:
        case ShellOption::PrintEightBit:
        case ShellOption::PromptBang:
        case ShellOption::PromptPercent:
        case ShellOption::PromptSubst:
        case ShellOption::PushdSilent:
        case ShellOption::Rcs:
        case ShellOption::Verbose:
        case ShellOption::Xtrace:
            return all;
        default:
            return true;
    }
}

void apply_emulation(Shell& owner, const ZshEmulation& mode) {
    owner.zsh.options.emulation = mode.name;
    for (const auto& entry : zsh_options) {
        if (reset_option(entry.option, mode.reset)) {
            const bool value = emulation_default(entry, mode.name) != entry.inverted;
            if (owner.get_shell_option(entry.option) != value) {
                owner.set_shell_option(entry.option, value);
            }
        }
    }
    for (const auto& [option, value] : mode.overrides) {
        owner.set_shell_option(option, value);
    }
}
}  // namespace

Shell::ZshOptionScope::ZshOptionScope(Shell& owner,
                                      const std::shared_ptr<const ZshEmulation>& sticky)
    : owner(owner),
      emulation(owner.zsh.options.emulation),
      previous(owner.zsh.options.sticky),
      values(owner.shell_options),
      explicit_values(owner.explicit_shell_options),
      restore(sticky && sticky != previous) {
    if (restore) {
        owner.zsh.options.sticky = sticky;
        apply_emulation(owner, *sticky);
    }
}

Shell::ZshOptionScope::~ZshOptionScope() {
    owner.zsh.options.sticky = previous;
    if (restore || owner.get_shell_option(ShellOption::LocalOptions)) {
        owner.zsh.options.emulation = emulation;
        const size_t vi = static_cast<size_t>(ShellOption::Vi);
        if (owner.shell_options[vi] != values[vi]) {
            owner.set_shell_option(ShellOption::Vi, values[vi]);
        }
        for (const auto& entry : zsh_options) {
            const size_t index = static_cast<size_t>(entry.option);
            if (entry.option == ShellOption::Monitor &&
                owner.shell_options[index] != values[index]) {
                owner.set_shell_option(entry.option, values[index]);
            }
            owner.shell_options[index] = values[index];
            owner.explicit_shell_options[index] = explicit_values[index];
        }
        if (config::is_zsh_mode()) {
            config::extglob_enabled = owner.get_shell_option(ShellOption::KshGlob);
        }
    } else {
        for (auto option :
             {ShellOption::LocalOptions, ShellOption::LocalPatterns, ShellOption::Xtrace}) {
            const size_t index = static_cast<size_t>(option);
            owner.shell_options[index] = values[index];
            owner.explicit_shell_options[index] = explicit_values[index];
        }
    }
}

namespace {
char option_letter(const ZshOption& entry, std::string_view mode) {
    if (mode != "sh" && mode != "ksh") {
        return entry.flag;
    }
    if (entry.option == ShellOption::Noglob) {
        return 'f';
    }
    if (entry.option == ShellOption::Notify) {
        return 'b';
    }
    return std::string_view("aCemnuvx").find(entry.flag) != std::string_view::npos ? entry.flag : 0;
}
}  // namespace

std::optional<ZshOption> zsh_option(char flag) {
    for (auto entry : zsh_options) {
        if (flag != 0 &&
            option_letter(entry, shell ? shell->zsh.options.emulation : "zsh") == flag) {
            entry.inverted = entry.flag_inverted;
            return entry;
        }
    }
    return std::nullopt;
}

std::string zsh_option_flags(const Shell& owner) {
    std::string flags;
    for (const auto& entry : zsh_options) {
        const char flag = option_letter(entry, owner.zsh.options.emulation);
        if (flag && owner.get_shell_option(entry.option) != entry.flag_inverted) {
            flags += flag;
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

std::vector<std::string_view> zsh_option_names() {
    std::vector<std::string_view> names;
    for (const auto& option : zsh_options) {
        names.push_back(option.name);
    }
    return names;
}

std::optional<ZshOption> zsh_option(const std::string& name) {
    auto key = string_utils::to_lower_copy(name);
    key.erase(std::remove(key.begin(), key.end(), '_'), key.end());
    if (key == "histappend" || key == "nohistappend") {
        key.replace(key.size() - 10, 10, "appendhistory");
    }
    if (key == "dotglob" || key == "nodotglob") {
        key.replace(key.size() - 7, 7, "globdots");
    }
    if (key == "login" || key == "nologin") {
        return ZshOption{"login", ShellOption::LoginShell, 0, false, key == "nologin"};
    }
    if (key == "braceexpand" || key == "nobraceexpand") {
        return ZshOption{"braceexpand", ShellOption::BraceExpand, 0, true, key == "nobraceexpand"};
    }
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
        const bool default_on = emulation_default(entry, owner.zsh.options.emulation);
        const std::string name = (default_on ? "no" : "") + std::string(entry.name);
        const bool changed = (owner.get_shell_option(entry.option) != entry.inverted) != default_on;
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

namespace {

// setopt applies changes immediately. emulate saves the changes for its new option scope.
int read_zsh_options(const std::vector<std::string>& args, size_t& i, Shell& owner,
                     ZshEmulation* mode, bool& command) {
    int status = 0;
    const auto apply = [&](const std::optional<ZshOption>& entry, const std::string& name,
                           bool enable) {
        if (!entry) {
            std::cerr << "cjsh: " << args.front() << ": no such option: " << name << '\n';
            status = 1;
            return;
        }
        const bool value = enable != entry->inverted;
        if ((entry->option == ShellOption::Interactive && value != owner.get_interactive_mode()) ||
            (entry->option == ShellOption::Zle && value && !owner.get_interactive_mode())) {
            std::cerr << "cjsh: " << args.front() << ": cannot change option: " << name << '\n';
            if (!mode) {
                status = 1;
            }
        } else if (mode) {
            mode->overrides.emplace_back(entry->option, value);
        } else {
            owner.set_shell_option(entry->option, value);
        }
    };
    bool options = true;
    const bool enable = args.front() != "unsetopt";
    while (i < args.size()) {
        const auto& arg = args[i];
        if (!options || arg.size() < 2 || (arg[0] != '+' && arg[0] != '-')) {
            if (mode) {
                break;
            }
            apply(zsh_option(arg), arg, enable);
            ++i;
            continue;
        }
        ++i;
        if (arg == "--") {
            options = false;
            continue;
        }
        const bool turn_on = (arg[0] == '-') == enable;
        for (size_t j = 1; j < arg.size(); ++j) {
            if (mode && arg[j] == 'c') {
                command = turn_on;
            } else if (arg[j] == 'o') {
                if (j + 1 == arg.size() && i == args.size()) {
                    std::cerr << "cjsh: " << args.front() << ": expected an option name\n";
                    return 1;
                }
                const auto name = j + 1 == arg.size() ? args[i++] : arg.substr(j + 1);
                apply(zsh_option(name), name, turn_on);
                break;
            } else {
                apply(zsh_option(arg[j]), std::string(1, arg[j]), turn_on);
            }
        }
    }
    return status;
}

}  // namespace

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
            const bool default_on = emulation_default(entry, shell->zsh.options.emulation);
            if ((enabled != default_on) == enable) {
                std::cout << (default_on ? "no" : "") << entry.name << '\n';
            }
        }
    }
    size_t i = 1;
    bool command = false;
    return read_zsh_options(args, i, *shell, nullptr, command);
}

int emulate_command(const std::vector<std::string>& args, Shell* shell) {
    if (builtin_handle_help(
            args, {"Usage: emulate [-LR] [SHELL [-o OPTION ...] [-c CODE]]",
                   "Select Zsh emulation options. Omit SHELL to print the current name.",
                   "Use -L for local options and traps. Use -R to reset all settable options."})) {
        return 0;
    }
    if (args.size() == 1) {
        std::cout << shell->zsh.options.emulation << '\n';
        return 0;
    }
    const auto error = [](const std::string& message) {
        std::cerr << "cjsh: emulate: " << message << '\n';
        return 1;
    };
    ZshEmulation mode;
    bool local = false;
    size_t i = 1;
    while (i < args.size() && args[i].size() > 1 && args[i][0] == '-') {
        const auto& arg = args[i++];
        if (arg == "--") {
            break;
        }
        for (size_t j = 1; j < arg.size(); ++j) {
            if (arg[j] == 'L') {
                local = true;
            } else if (arg[j] == 'R') {
                mode.reset = true;
            } else {
                return error("invalid option: " + arg);
            }
        }
    }
    if (i == args.size()) {
        return error("expected a shell name");
    }
    std::string_view name = args[i++];
    if (!name.empty() && name.front() == 'r') {
        name.remove_prefix(1);
    }
    if (!name.empty() && (name.front() == 's' || name.front() == 'b')) {
        mode.name = "sh";
    } else if (!name.empty() && name.front() == 'k') {
        mode.name = "ksh";
    } else if (!name.empty() && name.front() == 'c') {
        mode.name = "csh";
    }
    bool command = false;
    if (read_zsh_options(args, i, *shell, &mode, command) != 0) {
        return 1;
    }
    if (command) {
        if (local || i + 1 != args.size()) {
            return error(local ? "cannot combine -L and -c" : "expected one command after -c");
        }
        const Shell::ZshOptionScope scope(*shell, std::make_shared<ZshEmulation>(mode));
        return shell->get_interpreter()->execute_eval(args[i]);
    }
    if (i != args.size()) {
        return error("invalid argument: " + args[i]);
    }
    apply_emulation(*shell, mode);
    if (local) {
        shell->set_shell_option(ShellOption::LocalOptions, true);
        shell->set_shell_option(ShellOption::LocalPatterns, true);
        shell->set_shell_option(ShellOption::LocalTraps, true);
    }
    return 0;
}
