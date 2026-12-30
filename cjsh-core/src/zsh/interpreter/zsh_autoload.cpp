/*
  zsh_autoload.cpp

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

#include "interpreter.h"

#include <unistd.h>

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "cjsh_filesystem.h"
#include "error_out.h"
#include "grammar_rules.h"
#include "parser.h"
#include "syntax_parser.h"
#include "syntax_tree.h"
#include "variable_manager.h"
#include "zsh_modules.h"

namespace {

// Keep the bundled function in the same language as the functions on fpath.
constexpr std::string_view add_hook = R"ZSH(
emulate -L zsh
local -a events callbacks loadopts
local action=append choice event table callback
events=(precmd preexec chpwd periodic zshaddhistory zshexit zsh_directory_name)
while getopts 'dDhLUzk' choice; do
    case $choice in
        d) action=remove ;;
        D) action=pattern ;;
        h) action=help ;;
        L) action=list ;;
        U|z|k) loadopts+=("-$choice") ;;
        *) return 1 ;;
    esac
done
shift $((OPTIND - 1))
if [[ $action == list ]]; then
    for event in $events; do
        table=${event}_functions
        if [[ $event == ${~1:-*} ]] && (( ${(P)+table} )); then
            typeset -p "$table"
        fi
    done
    return 0
fi
if [[ $action == help || $# != 2 || ${events[(Ie)$1]} == 0 ]]; then
    local fd=2
    [[ $action == help ]] && fd=1
    print -u$fd 'Usage: add-zsh-hook hook function'
    print -u$fd 'Valid hooks are:'
    print -u$fd '  chpwd precmd preexec periodic zshaddhistory zshexit zsh_directory_name'
    return $(( fd - 1 ))
fi
table=${1}_functions
callback=$2
if (( ${(P)+table} )); then
    callbacks=( "${(@P)table}" )
fi
if [[ $action == append ]]; then
    if (( ! ${callbacks[(I)$callback]} )); then
        typeset -ga "$table"
        set -A "$table" "${callbacks[@]}" "$callback"
    fi
    autoload "${loadopts[@]}" -- "$callback"
    return $?
fi
(( ${(P)+table} )) || return 0
if [[ $action == pattern ]]; then
    callbacks=( "${(@)callbacks:#${~callback}}" )
else
    callbacks=( "${(@)callbacks:#$callback}" )
fi
if (( $#callbacks )); then
    set -A "$table" "${callbacks[@]}"
else
    unset "$table"
fi
)ZSH";

constexpr std::string_view compinit = R"ZSH(
emulate -L zsh
typeset -gAH _comps _services _patcomps _postpatcomps

compdef() {
    emulate -L zsh
    local option mode=command remove=0 keep=0 load=0 fn item name svc widget builtin key rc=0
    while getopts 'andpPNkK' option; do
        case $option in
            a) load=1 ;;
            n) keep=1 ;;
            d) remove=1 ;;
            N) ;;
            p|P|k|K)
                [[ $mode == command ]] || return 1
                mode=$option ;;
            *) return 1 ;;
        esac
    done
    shift $((OPTIND - 1))
    (( $# )) || return 1
    if (( ! remove )) && [[ $1 != *=* ]]; then
        fn=$1
        shift
        if (( load )) && (( ! ${+functions[$fn]} )); then
            autoload -Uz "$fn" || return 1
        fi
    fi
    if [[ $mode == k || $mode == K ]]; then
        if (( remove )); then
            [[ $mode == K ]]
            return $?
        fi
        (( $# >= 2 )) || return 1
        while (( $# )); do
            if [[ $mode == K ]]; then
                (( $# >= 3 )) || return 1
                widget=_${1#_}
                builtin=.${2#.}
                shift 2
            else
                widget=$fn
                builtin=.${1#.}
                shift
            fi
            zle -C "$widget" "$builtin" "$fn"
            for key in "$@"; do
                if (( ! keep )) || [[ $(bindkey -- "$key") == *" undefined-key" ]]; then
                    bindkey -- "$key" "$widget"
                fi
                shift
                [[ $mode == K ]] && break
            done
        done
        return 0
    fi
    for item in "$@"; do
        case $item in
            -p|-P) mode=${item#-}; continue ;;
            -N) mode=command; continue ;;
        esac
        if (( remove )); then
            case $mode in
                p) unset "_patcomps[$item]" ;;
                P) unset "_postpatcomps[$item]" ;;
                command) unset "_comps[$item]" ;;
            esac
            continue
        fi
        name=${item%%=*}
        svc=${item#*=}
        if [[ $mode == p || $mode == P ]]; then
            local value=$fn
            [[ $item == *=* ]] && value="=$svc=$fn"
            if [[ $mode == p ]]; then
                _patcomps[$name]=$value
            else
                _postpatcomps[$name]=$value
            fi
        elif (( ! keep || ! ${+_comps[$item]} )); then
            if [[ $item == *=* ]]; then
                if [[ -z $fn ]]; then
                    if (( ! ${+_comps[$svc]} )); then
                        print -u2 -r -- "compdef: unknown command or service: $svc"
                        rc=1
                        continue
                    fi
                    _comps[$name]=${_comps[$svc]}
                    _services[$name]=${_services[$svc]:-$svc}
                    continue
                fi
                _services[$name]=$svc
            fi
            _comps[$name]=$fn
        fi
    done
    return $rc
}

_files() {
    local dir=''
    [[ $PREFIX == */* ]] && dir=${${(Q)PREFIX}%/*}/
    [[ ${PREFIX##*/} == .* ]] && setopt LOCAL_OPTIONS GLOB_DOTS
    if [[ $1 == -/ ]]; then
        compadd -f -- "$dir"*(/N)
    else
        compadd -f -- "$dir"*(N)
    fi
}
_directories() { _files -/ }
_cd() { _directories }
_ls() { _files }
_pattern_complete() {
    local fn=$1 service=$service
    if [[ $fn == \=*=* ]]; then
        fn=${fn#=}
        service=${fn%%=*}
        fn=${fn#*=}
    fi
    "$fn"
}
_complete() {
    local cmd=${(Q)words[1]} pat _compskip='' rc=1
    local service=${_services[$cmd]:-$cmd}
    if (( CURRENT > 1 )); then
        for pat in "${(@k)_patcomps}"; do
            if [[ $cmd == ${~pat} ]]; then
                _pattern_complete "${_patcomps[$pat]}" && rc=0
                [[ $_compskip == all ]] && return $rc
                [[ $_compskip == *patterns* ]] && break
            fi
        done
        if (( ${+_comps[$cmd]} )); then
            _compskip=patterns
            "${_comps[$cmd]}" && rc=0
        fi
        [[ $_compskip == all || $_compskip == *patterns* ]] && return $rc
        for pat in "${(@k)_postpatcomps}"; do
            if [[ $cmd == ${~pat} ]]; then
                _compskip=default
                "${_postpatcomps[$pat]}" && rc=0
                [[ $_compskip == all || $_compskip == *patterns* ]] && break
            fi
        done
        [[ $_compskip == *default* || $_compskip == all ]] && return $rc
    fi
    (( compstate[nmatches] )) && return 0
    zle .complete-word
}
_main_complete() { _complete }
compdef _cd cd chdir pushd
compdef _ls ls
local widget
for widget in complete-word expand-or-complete expand-or-complete-prefix list-choices menu-complete menu-expand-or-complete reverse-menu-complete; do
    zle -C "$widget" ".$widget" _main_complete || return 1
done
)ZSH";

std::optional<std::string_view> bundled_function(const std::filesystem::path& file) {
    if (file.parent_path() == ZshModules::function_directory) {
        if (file.filename() == "add-zsh-hook") {
            return add_hook;
        }
        if (file.filename() == "compinit") {
            return compinit;
        }
    }
    return std::nullopt;
}

std::string function_path(const VariableManager& variables, const std::string& name) {
    for (const auto& entry : variables.get_array_entries("fpath")) {
        const auto file = std::filesystem::path(entry.second) / name;
        if (bundled_function(file)) {
            return file.string();
        }
        std::error_code ec;
        if (std::filesystem::is_regular_file(file, ec) && access(file.c_str(), R_OK) == 0) {
            return file.string();
        }
    }
    return {};
}

int function_error(const std::string& command, const std::string& message) {
    print_error({ErrorType::INVALID_ARGUMENT, command, message, {}});
    return 1;
}

}  // namespace

bool ShellScriptInterpreter::zsh_autoload_pending(const std::string& name) const {
    const auto it = functions.find(name);
    return it != functions.end() && !it->second->autoload_flags.empty();
}

bool ShellScriptInterpreter::load_zsh_function(const std::string& name,
                                               const std::vector<std::string>& parameters) {
    const auto pending = functions.at(name);
    const auto& flags = pending->autoload_flags;
    const auto path = pending->defined_source.empty() ? function_path(variable_manager, name)
                                                      : pending->defined_source;
    std::string source;
    if (path.empty()) {
        function_error(name, "cannot find the function definition");
        return false;
    }
    if (const auto bundled = bundled_function(path)) {
        source = *bundled;
    } else {
        auto content = cjsh_filesystem::read_file_content(path, true);
        if (content.is_error()) {
            function_error(name, content.error());
            return false;
        }
        source = std::move(content.value());
        if (flags.find('U') == std::string::npos && parser) {
            source = parser->expand_aliases(source);
        }
    }
    // A file with just a definition gives the function directly.
    try {
        const auto tree = syntax::parse_program(source, syntax::current_grammar_rules());
        if (tree.items.size() == 1 && tree.items.front().and_or.pipelines.size() == 1 &&
            tree.items.front().and_or.pipelines.front().commands.size() == 1) {
            const auto& command = tree.items.front().and_or.pipelines.front().commands.front();
            if (command.kind == syntax::CommandKind::Function && command.name == name) {
                if (execute_compound(command, source, 0) != 0) {
                    return false;
                }
                functions.at(name)->defined_source = path;
                return true;
            }
        }
    } catch (const syntax::SyntaxError& error) {
        function_error(name, error.what());
        return false;
    }
    if (!set_zsh_function(name, source)) {
        return false;
    }
    const auto definition = functions.at(name);
    definition->defined_source = path;
    if (flags.find('k') != std::string::npos && !path.empty()) {
        // With -k, the initializer must define the function before its first call.
        (void)execute_function_call({name, definition}, parameters);
        const auto loaded = functions.find(name);
        if (loaded == functions.end() || loaded->second == definition ||
            zsh_autoload_pending(name)) {
            functions[name] = pending;
            function_error(name, "the file did not define the function");
            return false;
        }
    }
    return true;
}

int ShellScriptInterpreter::zsh_functions_command(const std::vector<std::string>& args) {
    const bool remove = args.front() == "unfunction";
    bool declare = args.front() == "autoload";
    bool names = false;
    bool match = false;
    bool now = false;
    bool resolve = false;
    bool require = false;
    bool no_alias = false;
    char style = 0;
    size_t index = 1;
    for (; index < args.size(); ++index) {
        const auto& arg = args[index];
        if (arg == "--") {
            ++index;
            break;
        }
        if (arg == "+" && !remove) {
            names = true;
            continue;
        }
        if (arg.size() < 2 || (arg.front() != '-' && arg.front() != '+')) {
            break;
        }
        for (char flag : std::string_view(arg).substr(1)) {
            if (flag == 'm') {
                match = true;
            } else if (remove || (arg.front() == '+' && flag != 'X')) {
                return function_error(args.front(), "invalid option: " + arg);
            } else if (flag == 'u' || flag == 'U') {
                declare = true;
                no_alias = no_alias || flag == 'U';
            } else if (flag == 'z' || flag == 'k') {
                style = flag;
            } else if (flag == 'X' && arg.front() == '+') {
                now = true;
            } else if (flag == 'R' || flag == 'r') {
                resolve = true;
                require = require || flag == 'R';
            } else if (flag == 'M' && index + 1 == args.size()) {
                return 0;
            } else {
                return function_error(args.front(), "invalid option: " + arg);
            }
        }
    }
    const bool list = index == args.size();
    if (list && remove) {
        return function_error(args.front(), "missing function name");
    }
    std::vector<std::string> targets;
    if (match || list) {
        for (const auto& name : get_function_names()) {
            if (list || std::any_of(args.begin() + static_cast<std::ptrdiff_t>(index), args.end(),
                                    [&](const std::string& pattern) {
                                        return pattern_matcher.matches_pattern(name, pattern);
                                    })) {
                targets.push_back(name);
            }
        }
        if (remove && targets.empty()) {
            return 1;
        }
    } else {
        targets.assign(args.begin() + static_cast<std::ptrdiff_t>(index), args.end());
    }
    int status = 0;
    for (const auto& operand : targets) {
        if (remove) {
            if (!has_function(operand) || !unset_function(operand)) {
                status = function_error(args.front(), operand + ": no such function");
            }
            continue;
        }
        if (!declare || list || match) {
            if (declare && !zsh_autoload_pending(operand)) {
                continue;
            }
            if (auto definition = get_function_definition_text(operand)) {
                std::cout << (names ? operand : *definition) << '\n';
            } else {
                status = 1;
            }
            continue;
        }
        const bool absolute = !operand.empty() && operand.front() == '/';
        const auto name = absolute ? std::filesystem::path(operand).filename().string() : operand;
        if (has_function(name) && !zsh_autoload_pending(name)) {
            if (now) {
                status = 1;
            }
            continue;
        }
        const auto path = absolute  ? operand
                          : resolve ? function_path(variable_manager, name)
                                    : std::string{};
        if (require && path.empty()) {
            return function_error(name, "cannot find the function definition");
        }
        if (!has_function(name) && !set_zsh_function(name, ":")) {
            status = 1;
            continue;
        }
        auto& pending = *functions.at(name);
        auto& flags = pending.autoload_flags;
        char effective_style = style;
        if (effective_style == 0 && !flags.empty() &&
            (flags.back() == 'k' || flags.back() == 'z')) {
            effective_style = flags.back();
        }
        flags = no_alias || flags.find('U') != std::string::npos ? "XU" : "X";
        if (effective_style != 0) {
            flags.push_back(effective_style);
        }
        if (!path.empty()) {
            pending.defined_source = path;
        }
        if (now && !load_zsh_function(name, {})) {
            status = 1;
        }
    }
    return status;
}
