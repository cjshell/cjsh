/*
  zsh_builtins.cpp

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

#include <unistd.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <iostream>
#include <string_view>
#include <utility>

#include <string>
#include <vector>
#include "builtin_option_parser.h"
#include "cjsh_filesystem.h"
#include "error_out.h"
#include "numeric_utils.h"
#include "parser_utils.h"
#include "pattern_matcher.h"
#include "shell_dialect.h"

#include "builtin.h"
#include "builtin_help.h"
#include "declare_command.h"
#include "dialect/modules/zsh/interactive/zsh_editor.h"
#include "dialect/modules/zsh/shell/zsh_modules.h"
#include "dialect/modules/zsh/zsh_dialect.h"
#include "dialect_builtins.h"
#include "echo_command.h"
#include "read_command.h"
#include "shell.h"
#include "shell_env.h"
#include "type_which_command.h"
#include "zsh_options.h"

namespace {

void print_alias(const std::string& key, const std::string& value) {
    std::cout << cjsh_env::quote_reusable_value(key) << '=';
    if (!value.empty() &&
        value.find_first_of(" \t\n\"#$&'()*;<=>?[\\]^`{|}~") == std::string::npos) {
        std::cout << value;
    } else {
        auto text = cjsh_env::quote_shell_value(value);
        if (!value.empty() && value.front() == '\'') {
            text.erase(0, 2);
        }
        if (!value.empty() && value.back() == '\'') {
            text.resize(text.size() - 2);
        }
        std::cout << text;
    }
    std::cout << '\n';
}

int zsh_alias(Built_ins& state, const std::vector<std::string>& args) {
    const bool remove = args.front() == "unalias";
    if (remove
            ? builtin_handle_help(
                  args,
                  {"Usage: unalias [-ams] [NAME ...]", "Remove aliases. Use -m to match patterns.",
                   "Use -s for suffix aliases. Use -a to remove the entire group."})
            : builtin_handle_help(
                  args,
                  {"Usage: alias [-Lmgrs] [NAME[=VALUE] ...]",
                   "List or define aliases. Use -m to match patterns.",
                   "Use -g for global aliases, -r for regular aliases, or -s for suffix aliases.",
                   "Use -L to print reusable definitions. Use + to print only names."})) {
        return 0;
    }
    auto& owner = *state.owner_shell();
    bool suffix = false;
    bool global = false;
    bool regular = false;
    bool reusable = false;
    bool names_only = false;
    bool patterns = false;
    bool all = false;
    size_t first = 1;
    const auto fail = [&](const std::string& message) {
        print_error({ErrorType::INVALID_ARGUMENT, args[0], message, {}});
        return 1;
    };
    for (; first < args.size(); ++first) {
        const auto& token = args[first];
        if (token == "--") {
            ++first;
            break;
        }
        if (token.empty() || (token[0] != '-' && (remove || token[0] != '+'))) {
            break;
        }
        names_only = names_only || token[0] == '+';
        if (token.size() == 1) {
            ++first;
            break;
        }
        for (const char flag : std::string_view(token).substr(1)) {
            if (flag == 's') {
                suffix = true;
            } else if (flag == 'm') {
                patterns = true;
            } else if (remove && flag == 'a') {
                all = true;
            } else if (!remove && flag == 'g') {
                global = true;
            } else if (!remove && flag == 'r') {
                regular = true;
            } else if (!remove && flag == 'L') {
                reusable = true;
            } else {
                return fail(std::string("invalid option: ") + flag);
            }
        }
    }
    if (suffix + global + regular > 1) {
        return fail("incompatible alias options");
    }
    auto& ordinary = owner.get_aliases();
    auto& globals = owner.dialect_state.global_aliases;
    auto& suffixes = owner.dialect_state.suffix_aliases;
    if (all) {
        if (first != args.size()) {
            return fail("unalias -a does not accept additional operands");
        }
        if (suffix) {
            suffixes.clear();
        } else {
            ordinary.clear();
            globals.clear();
        }
        return 0;
    }
    if (remove && first == args.size()) {
        return fail("expected an alias name");
    }
    const auto visit = [&](const std::string& key) {
        const bool is_global = !suffix && globals.count(key) != 0;
        auto& table = suffix ? suffixes : is_global ? globals : ordinary;
        const auto entry = table.find(key);
        if (entry == table.end()) {
            if (remove && !patterns) {
                print_error({ErrorType::UNKNOWN_ERROR, args[0], key + ": not found", {}});
            }
            return false;
        }
        if (remove) {
            table.erase(entry);
        } else if ((!regular || !is_global) && (!global || is_global)) {
            if (names_only && !reusable) {
                std::cout << key << '\n';
            } else {
                if (reusable) {
                    std::cout << (suffix ? "alias -s " : is_global ? "alias -g " : "alias ");
                    if (!key.empty() && (key.front() == '-' || key.front() == '+')) {
                        std::cout << "-- ";
                    }
                }
                print_alias(key, entry->second);
            }
        }
        return true;
    };
    if (patterns || first == args.size()) {
        std::vector<std::string> keys;
        const auto collect = [&](const auto& table) {
            for (const auto& entry : table) {
                keys.push_back(entry.first);
            }
        };
        if (suffix) {
            collect(suffixes);
        } else {
            collect(ordinary);
            collect(globals);
        }
        std::sort(keys.begin(), keys.end());
        const PatternMatcher matcher;
        bool matched = false;
        if (first == args.size()) {
            for (const auto& key : keys) {
                visit(key);
            }
            return 0;
        }
        // Visit each pattern in order. The same name can match several patterns.
        for (size_t i = first; i < args.size(); ++i) {
            for (const auto& key : keys) {
                if (matcher.matches_pattern(key, args[i])) {
                    matched = visit(key) || matched;
                }
            }
        }
        return remove && !matched ? 1 : 0;
    }
    bool success = true;
    for (size_t i = first; i < args.size(); ++i) {
        std::string name;
        std::string value;
        const bool assignment = !remove && parse_assignment(args[i], name, value);
        if (assignment && !reusable) {
            if (!suffix) {
                (void)(global ? ordinary : globals).erase(name);
            }
            (suffix ? suffixes : global ? globals : ordinary)[name] = std::move(value);
        } else {
            success = visit(assignment ? name : args[i]) && success;
        }
    }
    return success ? 0 : 1;
}

int zsh_functions(Built_ins& state, const std::vector<std::string>& args) {
    if ((args.front() == "autoload" &&
         builtin_handle_help(args, {"Usage: autoload [-Uzk] [+X] FUNCTION ...",
                                    "Load a function from fpath on its first call.",
                                    "Use +X to load the definition now."})) ||
        (args.front() == "functions" &&
         builtin_handle_help(args, {"Usage: functions [-m] [FUNCTION ...]",
                                    "List function definitions. Use -m to match patterns."})) ||
        (args.front() == "unfunction" &&
         builtin_handle_help(args, {"Usage: unfunction [-m] FUNCTION ...",
                                    "Remove functions. Use -m to match patterns."}))) {
        return 0;
    }
    return zsh_functions_command(*state.owner_shell()->get_interpreter(), args);
}

int zsh_print(Built_ins& state, const std::vector<std::string>& args) {
    if (builtin_handle_help(args, {"Usage: print [-lnNPr] [-u FD] [-s|-S|-z] [--] [STRING ...]",
                                   "Write the strings with spaces between them.",
                                   "Use -r for literal text. Use -n to omit the final newline.",
                                   "Use -l to separate strings with newlines.",
                                   "Use -P to expand Zsh prompt escapes.",
                                   "Use -N to separate and terminate records with a null byte.",
                                   "Use -s to add a history event. Use -S to split its words.",
                                   "Use -z to put the text in the Zsh editor."})) {
        return 0;
    }
    auto& owner = *state.owner_shell();
    const auto& profile = config::active_profile();
    bool expand_prompt = false;
    char destination = 0;
    bool null_terminated = false;
    bool raw = false;
    bool newline = true;
    char separator = ' ';
    size_t first = 1;
    int fd = STDOUT_FILENO;
    std::vector<BuiltinParsedShortOption> options;
    if (!builtin_parse_short_options_ex(
            args, first, "print",
            [](char flag) {
                return std::string_view("lnNPruSsz").find(flag) != std::string_view::npos;
            },
            [](char flag) { return flag == 'u'; }, options, true, false, {},
            BuiltinOptionEnd::DashOrNumber)) {
        return 1;
    }
    for (const auto& option : options) {
        if (option.option == 'n') {
            newline = false;
        } else if (option.option == 'r') {
            raw = true;
        } else if (option.option == 'N') {
            null_terminated = true;
        } else if (option.option == 's' || option.option == 'S' || option.option == 'z' ||
                   option.option == 'u') {
            if (destination != 0 && destination != option.option) {
                print_error(
                    {ErrorType::INVALID_ARGUMENT, "print", "select one output destination", {}});
                return 1;
            }
            destination = option.option;
            if (destination == 'u' &&
                (!option.value || !numeric_utils::parse_int_strict(*option.value, fd) || fd < 0)) {
                print_error({ErrorType::INVALID_ARGUMENT, "print", "invalid file descriptor", {}});
                return 1;
            }
        } else if (option.option == 'P') {
            expand_prompt = true;
        } else if (option.option == 'l') {
            separator = '\n';
        }
    }
    if (destination == 'S' && args.size() - first > 1) {
        print_error({ErrorType::INVALID_ARGUMENT, "print", "-S takes one argument", {}});
        return 1;
    }
    if ((destination == 'z' && !profile.editor) ||
        ((destination == 's' || destination == 'S') && !profile.history) ||
        (expand_prompt && !profile.decode_prompt)) {
        return 1;
    }
    std::vector<std::string> words;
    if (destination != 0 && destination != 'u') {
        newline = false;
        separator = ' ';
    } else if (null_terminated && separator == ' ') {
        separator = '\0';
    }
    const auto output = [&](const std::string& text) {
        if (destination == 'z') {
            owner.editors.get(profile.editor).push(text, text.size());
            return 0;
        }
        if (destination == 's') {
            owner.histories.get(profile.history).add(text, std::move(words));
            return 0;
        }
        if (destination == 'S') {
            owner.histories.get(profile.history).add(text);
            return 0;
        }
        if (fd == STDOUT_FILENO) {
            return write_echo_output(text);
        }
        const auto result = cjsh_filesystem::write_all(fd, text);
        if (result.is_error()) {
            print_error({ErrorType::RUNTIME_ERROR, "print", result.error(), {}});
            return 1;
        }
        return 0;
    };
    std::string out;
    for (size_t i = first; i < args.size(); ++i) {
        if (i != first) {
            out += separator;
        }
        const auto begin = out.size();
        if (raw) {
            out += args[i];
        } else if (!append_echo_escapes(out, args[i], true)) {
            return output(out);
        }
        if (expand_prompt) {
            out.replace(begin, std::string::npos, profile.decode_prompt(out.substr(begin), true));
        }
        if (destination == 's') {
            words.push_back(out.substr(begin));
        }
    }
    if (newline) {
        out += null_terminated ? '\0' : '\n';
    }
    return output(out);
}

constexpr std::array<BuiltinEntry, 20> kBuiltins = {{
    {"alias", &zsh_alias, kFlagAlias | kFlagTextAssignment},
    {"autoload", &zsh_functions, kFlagNone},
    {"bindkey",
     [](Built_ins& s, const std::vector<std::string>& a) {
         auto& owner = *s.owner_shell();
         if (builtin_handle_help(
                 a, {"Usage: bindkey [-M KEYMAP] [-rs] [KEY [WIDGET] ...]",
                     "List or change key bindings in Zsh mode.",
                     "Use -r to remove bindings. Use -s to bind a sequence of keys."})) {
             return 0;
         }
         return zsh_editor(owner).bindkey(a, owner);
     },
     kFlagNone},
    {"break", &zsh_loop_command,
     kFlagPosixSpecial | kFlagNoSpecialAbort | kFlagFastStandalone},
    {"compadd",
     [](Built_ins& s, const std::vector<std::string>& a) {
         auto& owner = *s.owner_shell();
         if (builtin_handle_help(
                 a, {"Usage: compadd [-QfUak] [-P PREFIX] [-S SUFFIX] -- WORD ...",
                     "Add matches to the current Zsh completion.",
                     "Use -a for array values. Use -k for array keys.",
                     "Use -F ARRAY to exclude matches. Use -d ARRAY for labels.",
                     "Use -O ARRAY to collect words or -A ARRAY to collect quoted matches.",
                     "Use -D ARRAY to keep entries for matching words."})) {
             return 0;
         }
         return zsh_editor(owner).compadd(a, owner);
     },
     kFlagNone, config::DialectFeature::Shared,
     [] { return shell && zsh_modules(*shell).has_compadd(); }},
    {"continue", &zsh_loop_command,
     kFlagPosixSpecial | kFlagNoSpecialAbort | kFlagFastStandalone},
    {"emulate",
     [](Built_ins& s, const std::vector<std::string>& a) {
         return ::emulate_command(a, s.owner_shell());
     },
     kFlagNone},
    {"float",
     [](Built_ins& s, const std::vector<std::string>& a) {
         return ::declare_command(a, s.owner_shell());
     },
     kFlagDeclaration},
    {"functions", &zsh_functions, kFlagNone},
    {"getln",
     [](Built_ins& s, const std::vector<std::string>& a) {
         return ::read_command(a, s.owner_shell());
     },
     kFlagNone},
    {"integer",
     [](Built_ins& s, const std::vector<std::string>& a) {
         return ::declare_command(a, s.owner_shell());
     },
     kFlagDeclaration},
    {"print", &zsh_print, kFlagNone},
    {"setopt",
     [](Built_ins& s, const std::vector<std::string>& a) {
         return ::setopt_command(a, s.owner_shell());
     },
     kFlagNone},
    {"strftime",
     [](Built_ins& s, const std::vector<std::string>& a) {
         return ::strftime_command(a, *s.owner_shell());
     },
     kFlagNone, config::DialectFeature::Shared,
     [] { return shell && zsh_modules(*shell).enabled("zsh/datetime", "b:strftime"); }},
    {"unalias", &zsh_alias, kFlagNone},
    {"unfunction", &zsh_functions, kFlagNone},
    {"unsetopt",
     [](Built_ins& s, const std::vector<std::string>& a) {
         return ::setopt_command(a, s.owner_shell());
     },
     kFlagNone},
    {"whence",
     [](Built_ins& s, const std::vector<std::string>& a) {
         return ::type_command(a, s.owner_shell());
     },
     kFlagNone},
    {"zle",
     [](Built_ins& s, const std::vector<std::string>& a) {
         auto& owner = *s.owner_shell();
         if (builtin_handle_help(a,
                                 {"Usage: zle [-lL] | -N WIDGET [FUNCTION] | WIDGET [ARGUMENT ...]",
                                  "Register, list or run Zsh line editor widgets.",
                                  "Use -D to remove a widget. Use -A to copy a widget.",
                                  "Use -F FD HANDLER to monitor a file descriptor.",
                                  "Add -w for a widget. Use -FL to list handlers.",
                                  "Use -F FD to remove the handler."})) {
             return 0;
         }
         return zsh_editor(owner).zle(a, owner);
     },
     kFlagNone},
    {"zmodload",
     [](Built_ins& s, const std::vector<std::string>& a) {
         auto& owner = *s.owner_shell();
         return zsh_modules(owner).command(a, owner);
     },
     kFlagNone},
}};

}  // namespace

constexpr BuiltinTable config::zsh_builtins{kBuiltins};
