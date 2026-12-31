/*
  dialect_options.cpp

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

#include "dialect_options.h"

#include <array>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"

namespace {

constexpr auto kShoptOptions = config::DialectFeature::ShoptOptions;
constexpr auto kEmulationOptions = config::DialectFeature::EmulationOptions;

// Startup and set -o share names. Use a separate lookup for shopt.
constexpr std::array<ShellOptionDescriptor, static_cast<size_t>(ShellOption::Count)>
    kShellOptionDescriptors = {
        {{ShellOption::Errexit, 'e', "errexit"},
         {ShellOption::Noclobber, 'C', "noclobber"},
         {ShellOption::Nounset, 'u', "nounset"},
         {ShellOption::Xtrace, 'x', "xtrace"},
         {ShellOption::Verbose, 'v', "verbose"},
         {ShellOption::Noexec, 'n', "noexec"},
         {ShellOption::Noglob, 'f', "noglob"},
         {ShellOption::Globstar, 0, "globstar", true},
         {ShellOption::Allexport, 'a', "allexport"},
         {ShellOption::Huponexit, 0, "huponexit", true},
         {ShellOption::Pipefail, 0, "pipefail"},
         {ShellOption::Monitor, 'm', "monitor"},
         {ShellOption::Hashall, 'h', "hashall"},
         {ShellOption::Notify, 'b', "notify"},
         {ShellOption::Ignoreeof, 0, "ignoreeof"},
         {ShellOption::Nolog, 0, "nolog"},
         {ShellOption::Vi, 0, "vi"},
         {ShellOption::Emacs, 0, "emacs"},
         {ShellOption::Extglob, 0, "extglob", true},
         {ShellOption::KshGlob, 0, "kshglob", true, kEmulationOptions},
         {ShellOption::ExpandAliases, 0, "expand_aliases", true},
         {ShellOption::BraceExpand, 'B', "braceexpand"},
         {ShellOption::HistExpand, 'H', "histexpand"},
         {ShellOption::Autocd, 0, "autocd", true},
         {ShellOption::Errtrace, 'E', "errtrace"},
         {ShellOption::Nullglob, 0, "nullglob", true},
         {ShellOption::Failglob, 0, "failglob", true},
         {ShellOption::Dotglob, 0, "dotglob", true},
         {ShellOption::Nocaseglob, 0, "nocaseglob", true},
         {ShellOption::Nocasematch, 0, "nocasematch", true},
         {ShellOption::Globskipdots, 0, "globskipdots", true},
         {ShellOption::InheritErrexit, 0, "inherit_errexit", true, kShoptOptions},
         {ShellOption::Promptvars, 0, "promptvars", true, kShoptOptions},
         {ShellOption::Checkwinsize, 0, "checkwinsize", true, kShoptOptions},
         {ShellOption::Functrace, 'T', "functrace"},
         {ShellOption::Physical, 'P', "physical"},
         {ShellOption::History, 0, "history"},
         {ShellOption::PatsubReplacement, 0, "patsub_replacement", true, kShoptOptions},
         {ShellOption::Globasciiranges, 0, "globasciiranges", true, kShoptOptions},
         {ShellOption::Lastpipe, 0, "lastpipe", true, kShoptOptions},
         {ShellOption::Cmdhist, 0, "cmdhist", true, kShoptOptions},
         {ShellOption::Histappend, 0, "histappend", true, kShoptOptions},
         {ShellOption::InteractiveComments, 0, "interactive_comments", true, kShoptOptions},
         {ShellOption::Sourcepath, 0, "sourcepath", true, kShoptOptions},
         {ShellOption::Progcomp, 0, "progcomp", true, kShoptOptions},
         {ShellOption::AssocExpandOnce, 0, "assoc_expand_once", true, kShoptOptions},
         {ShellOption::Extdebug, 0, "extdebug", true},
         {ShellOption::XpgEcho, 0, "xpg_echo", true, kShoptOptions},
         {ShellOption::Execfail, 0, "execfail", true, kShoptOptions},
         {ShellOption::ShiftVerbose, 0, "shift_verbose", true, kShoptOptions},
         {ShellOption::CdableVars, 0, "cdable_vars", true, config::DialectFeature::CdableVars},
         {ShellOption::LoginShell, 0, "login_shell", true, kShoptOptions},
         {ShellOption::VarredirClose, 0, "varredir_close", true, kShoptOptions},
         {ShellOption::Hostcomplete, 0, "hostcomplete", true, kShoptOptions},
         {ShellOption::Checkhash, 0, "checkhash", true, kShoptOptions},
         {ShellOption::LocalvarInherit, 0, "localvar_inherit", true, kShoptOptions},
         {ShellOption::LocalvarUnset, 0, "localvar_unset", true, kShoptOptions},
         {ShellOption::ShortLoops, 0, "shortloops", true, kEmulationOptions},
         {ShellOption::ShortRepeat, 0, "shortrepeat", true, kEmulationOptions},
         {ShellOption::ShWordSplit, 0, "shwordsplit", true, kEmulationOptions},
         {ShellOption::GlobSubst, 0, "globsubst", true, kEmulationOptions},
         {ShellOption::BraceCcl, 0, "braceccl", true, kEmulationOptions},
         {ShellOption::NumericGlobSort, 0, "numericglobsort", true, kEmulationOptions},
         {ShellOption::CaseMatch, 0, "casematch", true, kEmulationOptions},
         {ShellOption::Equals, 0, "equals", true, kEmulationOptions},
         {ShellOption::PrintEightBit, 0, "printeightbit", true, kEmulationOptions},
         {ShellOption::RcExpandParam, 0, "rcexpandparam", true, kEmulationOptions},
         {ShellOption::BadPattern, 0, "badpattern", true, kEmulationOptions},
         {ShellOption::AppendCreate, 0, "appendcreate", true, kEmulationOptions},
         {ShellOption::AppendHistory, 0, "appendhistory", true, kEmulationOptions},
         {ShellOption::ExtendedHistory, 0, "extendedhistory", true, kEmulationOptions},
         {ShellOption::IncAppendHistory, 0, "incappendhistory", true, kEmulationOptions},
         {ShellOption::IncAppendHistoryTime, 0, "incappendhistorytime", true, kEmulationOptions},
         {ShellOption::ClobberEmpty, 0, "clobberempty", true, kEmulationOptions},
         {ShellOption::KshArrays, 0, "ksharrays", true, kEmulationOptions},
         {ShellOption::KshZeroSubscript, 0, "kshzerosubscript", true, kEmulationOptions},
         {ShellOption::AliasFuncDef, 0, "aliasfuncdef", true, kEmulationOptions},
         {ShellOption::FunctionArgZero, 0, "functionargzero", true, kEmulationOptions},
         {ShellOption::Rcs, 0, "rcs", true, kEmulationOptions},
         {ShellOption::Beep, 0, "beep", true, kEmulationOptions},
         {ShellOption::CheckJobs, 0, "checkjobs", true, kEmulationOptions},
         {ShellOption::CheckRunningJobs, 0, "checkrunningjobs", true, kEmulationOptions},
         {ShellOption::AutoContinue, 0, "autocontinue", true, kEmulationOptions},
         {ShellOption::AutoList, 0, "autolist", true, kEmulationOptions},
         {ShellOption::AlwaysToEnd, 0, "alwaystoend", true, kEmulationOptions},
         {ShellOption::AutoMenu, 0, "automenu", true, kEmulationOptions},
         {ShellOption::CompleteInWord, 0, "completeinword", true, kEmulationOptions},
         {ShellOption::ListAmbiguous, 0, "listambiguous", true, kEmulationOptions},
         {ShellOption::MenuComplete, 0, "menucomplete", true, kEmulationOptions},
         {ShellOption::BgNice, 0, "bgnice", true, kEmulationOptions},
         {ShellOption::ListTypes, 0, "listtypes", true, kEmulationOptions},
         {ShellOption::HashDirs, 0, "hashdirs", true, kEmulationOptions},
         {ShellOption::PathDirs, 0, "pathdirs", true, kEmulationOptions},
         {ShellOption::PushdSilent, 0, "pushdsilent", true, kEmulationOptions},
         {ShellOption::Interactive, 0, "interactive", true, kEmulationOptions},
         {ShellOption::Zle, 0, "zle", true, kEmulationOptions},
         {ShellOption::LocalOptions, 0, "localoptions", true, kEmulationOptions},
         {ShellOption::LocalPatterns, 0, "localpatterns", true, kEmulationOptions},
         {ShellOption::LocalTraps, 0, "localtraps", true, kEmulationOptions},
         {ShellOption::PosixAliases, 0, "posixaliases", true, kEmulationOptions},
         {ShellOption::PosixBuiltins, 0, "posixbuiltins", true, kEmulationOptions},
         {ShellOption::GlobalExport, 0, "globalexport", true, kEmulationOptions},
         {ShellOption::ShGlob, 0, "shglob", true, kEmulationOptions},
         {ShellOption::PromptSubst, 0, "promptsubst", true, kEmulationOptions},
         {ShellOption::PromptPercent, 0, "promptpercent", true, kEmulationOptions},
         {ShellOption::PromptBang, 0, "promptbang", true, kEmulationOptions},
         {ShellOption::Multibyte, 0, "multibyte", true, kEmulationOptions},
         {ShellOption::Multios, 0, "multios", true, kEmulationOptions},
         {ShellOption::ShNullCmd, 0, "shnullcmd", true, kEmulationOptions},
         {ShellOption::CshNullCmd, 0, "cshnullcmd", true, kEmulationOptions}}};

}  // namespace

const std::array<ShellOptionDescriptor, static_cast<size_t>(ShellOption::Count)>&
get_shell_option_descriptors() {
    return kShellOptionDescriptors;
}

std::optional<ShellOption> parse_shell_option(const std::string& name) {
    for (const auto& descriptor : kShellOptionDescriptors) {
        if (!descriptor.shopt && name == descriptor.name) {
            return descriptor.option;
        }
    }
    return std::nullopt;
}

std::optional<ShellOption> parse_shopt_option(const std::string& name) {
    for (const auto& descriptor : kShellOptionDescriptors) {
        if (descriptor.shopt && name == descriptor.name) {
            return descriptor.option;
        }
    }
    return std::nullopt;
}

std::optional<ShellOption> parse_shell_option_short(char short_flag) {
    for (const auto& descriptor : kShellOptionDescriptors) {
        if (descriptor.short_flag == short_flag && descriptor.short_flag != 0) {
            return descriptor.option;
        }
    }
    return std::nullopt;
}

void DialectOption::set(Shell& owner, bool enable) const {
    const bool value = enable != inverted;
    if (option == ShellOption::Count) {
        owner.dialect_state.options.local_flags[{config::shell_dialect(), std::string(name)}] =
            value;
        return;
    }
    if (value && excludes != ShellOption::Count) {
        owner.set_shell_option(excludes, false);
    }
    owner.set_shell_option(option, value);
}

bool DialectOption::enabled(const Shell& owner, bool fallback) const {
    if (option != ShellOption::Count) {
        return owner.get_shell_option(option) != inverted;
    }
    const auto& values = owner.dialect_state.options.local_flags;
    const auto it = values.find({config::shell_dialect(), std::string(name)});
    return it == values.end() ? fallback : it->second != inverted;
}

Shell::EmulationScope::EmulationScope(Shell& owner,
                                      const std::shared_ptr<const DialectEmulation>& sticky)
    : owner(owner),
      mapping(*config::active_profile().options),
      emulation(owner.dialect_state.options.emulation),
      local_flags(owner.dialect_state.options.local_flags),
      previous(owner.dialect_state.options.sticky),
      values(owner.shell_options),
      explicit_values(owner.explicit_shell_options),
      restore(sticky && sticky != previous) {
    if (restore) {
        owner.dialect_state.options.sticky = sticky;
        mapping.apply(owner, *sticky);
    }
}

Shell::EmulationScope::~EmulationScope() {
    owner.dialect_state.options.sticky = previous;
    if (restore || owner.get_shell_option(ShellOption::LocalOptions)) {
        owner.dialect_state.options.emulation = emulation;
        owner.dialect_state.options.local_flags = std::move(local_flags);
        const size_t vi = static_cast<size_t>(ShellOption::Vi);
        if (owner.shell_options[vi] != values[vi]) {
            owner.set_shell_option(ShellOption::Vi, values[vi]);
        }
        for (const auto& entry : mapping) {
            if (entry.option == ShellOption::Count) {
                continue;
            }
            const size_t index = static_cast<size_t>(entry.option);
            if (entry.option == ShellOption::Monitor &&
                owner.shell_options[index] != values[index]) {
                owner.set_shell_option(entry.option, values[index]);
            }
            owner.shell_options[index] = values[index];
            owner.explicit_shell_options[index] = explicit_values[index];
        }
        if (config::active_profile().options == &mapping) {
            config::extglob_enabled =
                owner.get_shell_option(config::dialect_policy().expansion.extended_glob_option);
        }
    } else {
        for (auto option :
             {ShellOption::LocalOptions, ShellOption::LocalPatterns, ShellOption::Xtrace}) {
            const size_t index = static_cast<size_t>(option);
            owner.shell_options[index] = values[index];
            owner.explicit_shell_options[index] = explicit_values[index];
        }
    }
    // The function can select a dialect that exports option variables.
    owner.sync_exported_options();
}
