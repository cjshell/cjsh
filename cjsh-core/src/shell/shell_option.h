/*
  shell_option.h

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

#ifndef CJSH_CORE_SRC_SHELL_SHELL_OPTION_H
#define CJSH_CORE_SRC_SHELL_SHELL_OPTION_H

#include <cstdint>

enum class ShellOption : std::uint8_t {
    Errexit,
    Noclobber,
    Nounset,
    Xtrace,
    Verbose,
    Noexec,
    Noglob,
    Globstar,
    Allexport,
    Huponexit,
    Pipefail,
    Monitor,
    Hashall,
    Notify,
    Ignoreeof,
    Nolog,
    Vi,
    Emacs,
    Extglob,
    KshGlob,
    ExpandAliases,
    BraceExpand,
    HistExpand,
    Autocd,
    Errtrace,
    Nullglob,
    Failglob,
    Dotglob,
    Nocaseglob,
    Nocasematch,
    Globskipdots,
    InheritErrexit,
    Promptvars,
    Checkwinsize,
    Functrace,
    Physical,
    History,
    PatsubReplacement,
    Globasciiranges,
    Lastpipe,
    Cmdhist,
    Histappend,
    InteractiveComments,
    Sourcepath,
    Progcomp,
    AssocExpandOnce,
    Extdebug,
    XpgEcho,
    Execfail,
    ShiftVerbose,
    CdableVars,
    LoginShell,
    VarredirClose,
    Hostcomplete,
    Checkhash,
    LocalvarInherit,
    LocalvarUnset,
    ShortLoops,
    ShortRepeat,
    ShWordSplit,
    GlobSubst,
    BraceCcl,
    NumericGlobSort,
    CaseMatch,
    Equals,
    PrintEightBit,
    RcExpandParam,
    BadPattern,
    AppendCreate,
    AppendHistory,
    ExtendedHistory,
    IncAppendHistory,
    IncAppendHistoryTime,
    ClobberEmpty,
    KshArrays,
    KshZeroSubscript,
    AliasFuncDef,
    FunctionArgZero,
    Rcs,
    Beep,
    CheckJobs,
    CheckRunningJobs,
    AutoContinue,
    AutoList,
    AlwaysToEnd,
    AutoMenu,
    CompleteInWord,
    ListAmbiguous,
    MenuComplete,
    BgNice,
    ListTypes,
    HashDirs,
    PathDirs,
    PushdSilent,
    Interactive,
    Zle,
    LocalOptions,
    LocalPatterns,
    LocalTraps,
    PosixAliases,
    PosixBuiltins,
    GlobalExport,
    ShGlob,
    PromptSubst,
    PromptPercent,
    PromptBang,
    Multibyte,
    Multios,
    ShNullCmd,
    CshNullCmd,
    Count
};

#endif  // CJSH_CORE_SRC_SHELL_SHELL_OPTION_H
