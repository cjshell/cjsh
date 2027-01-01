/*
  zsh_lookup.cpp

  This file is part of cjsh, CJ's Shell

  MIT License

  Copyright (c) 2027 Caden Finley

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

#include <algorithm>
#include <array>
#include <cstddef>
#include <iostream>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "builtin.h"
#include "builtin_option_parser.h"
#include "cjsh_filesystem.h"
#include "command_command.h"
#include "command_lookup.h"
#include "dialect/modules/zsh/zsh_dialect.h"
#include "interpreter.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"

namespace {

constexpr std::array<std::string_view, 7> kDeclarations = {
    "typeset", "export", "readonly", "local", "declare", "integer", "float"};

// "command" prints a form that the shell can read again. The other lookups describe the name.
struct LookupFormat {
    bool command;
    bool kind_only;
    bool which;
    bool terse;
    bool function_body;
};

struct AliasMatch {
    const char* kind = nullptr;
    std::string name;
    std::string value;
};

AliasMatch find_alias(const std::string& name, const Shell& shell,
                      const command_lookup::CommandResolution& resolution) {
    const auto& state = shell.dialect_state;
    if (const auto global = state.global_aliases.find(name); global != state.global_aliases.end()) {
        return {"global alias", name, global->second};
    }
    if (resolution.has_alias) {
        return {"alias", name, resolution.alias_value};
    }
    if (const auto* suffix = state.suffix_alias(name)) {
        return {"suffix alias", suffix->first, suffix->second};
    }
    return {};
}

void describe_alias(const AliasMatch& alias, const LookupFormat& format) {
    const std::string_view kind = alias.kind;
    const bool global = kind == "global alias";
    const bool suffix = kind == "suffix alias";
    if (format.which) {
        std::cout << alias.name
                  << (suffix   ? ": suffix aliased to "
                      : global ? ": globally aliased to "
                               : ": aliased to ")
                  << alias.value << '\n';
    } else if (format.terse && format.command && !suffix) {
        std::cout << (global ? "alias -g " : "alias ") << alias.name << '='
                  << cjsh_env::quote_reusable_value(alias.value) << '\n';
    } else {
        if (!format.terse) {
            std::cout << alias.name << (global || suffix ? " is a " : " is an ") << kind << " for ";
        }
        std::cout << alias.value << '\n';
    }
}

void describe_function(const std::string& name, Shell& shell, const LookupFormat& format) {
    auto* interpreter = shell.get_interpreter();
    if (format.function_body) {
        if (const auto body = interpreter->get_function_definition_text(name)) {
            std::cout << *body << '\n';
        }
        return;
    }
    std::cout << name;
    if (!format.terse) {
        auto origin = interpreter->function_source(name);
        if (origin == interpreter->get_variable_value("0")) {
            if (config::execute_command) {
                origin = config::shell_dialect_name();
            } else if (config::commands_from_stdin) {
                origin.clear();
            }
        }
        std::cout << (interpreter->autoload_pending(name) ? " is an autoload shell function"
                                                          : " is a shell function");
        if (!origin.empty()) {
            std::cout << " from " << origin;
        }
    }
    std::cout << '\n';
}

// Find the files for a name. An empty result means that no file exists.
std::vector<std::string> find_files(const std::string& name, bool all, bool default_path) {
    std::vector<std::string> files;
    const auto add = [&files](std::string path) {
        if (!path.empty()) {
            files.push_back(std::move(path));
        }
    };
    if (!all || name.find('/') != std::string::npos) {
        add(default_path ? cjsh_filesystem::find_executable_in_default_path(name)
                         : cjsh_filesystem::find_executable_in_path(name));
        return files;
    }
    const std::string path_value = cjsh_env::get_shell_variable_value("PATH");
    size_t begin = 0;
    while (begin <= path_value.size()) {
        const size_t stop = std::min(path_value.find(':', begin), path_value.size());
        const std::string directory = path_value.substr(begin, stop - begin);
        add(cjsh_filesystem::find_executable_in_path_string(name,
                                                            directory.empty() ? "." : directory));
        begin = stop + 1;
    }
    return files;
}

int describe_names(const std::vector<std::string>& args, Shell* shell, size_t first,
                   const std::set<char>& flags) {
    if (first >= args.size()) {
        return 1;
    }
    const auto has = [&flags](char option) { return flags.count(option) != 0; };
    const auto& lookup = args.front();
    const bool command = lookup == "command";
    const bool which = lookup == "which" || has('c');
    const LookupFormat format{command, has('w'), which,
                              command ? !has('V') : lookup == "whence" && !has('v'),
                              which || has('f')};
    const bool all = has('a');
    const bool path_only = !command && has('p');
    int status = 0;
    bool any_found = false;
    for (size_t i = first; i < args.size(); ++i) {
        const std::string& name = args[i];
        bool found = false;

        // Report one kind. The result is true when the search for this name stops.
        const auto report = [&](const std::string& label, const char* kind, const auto& describe) {
            found = true;
            any_found = true;
            if (format.kind_only) {
                std::cout << label << ": " << kind << '\n';
            } else {
                describe();
            }
            return !all;
        };
        const auto describe_word = [&](const char* which_text, const char* text) {
            std::cout << name << (format.which ? which_text : format.terse ? "" : text) << '\n';
        };

        if (!path_only) {
            const auto resolution = command_lookup::resolve_command(name, shell);
            const auto alias = find_alias(name, *shell, resolution);
            const bool reserved =
                resolution.is_keyword ||
                std::find(kDeclarations.begin(), kDeclarations.end(), name) != kDeclarations.end();
            if ((alias.kind &&
                 report(alias.name, alias.kind, [&] { describe_alias(alias, format); })) ||
                (reserved &&
                 report(name, "reserved",
                        [&] { describe_word(": shell reserved word", " is a reserved word"); })) ||
                (resolution.has_function &&
                 report(name, "function", [&] { describe_function(name, *shell, format); })) ||
                (resolution.is_builtin && report(name, "builtin", [&] {
                     describe_word(": shell built-in command", " is a shell builtin");
                 }))) {
                continue;
            }
        }

        for (const auto& path : find_files(name, all, command && has('p'))) {
            (void)report(name, "command", [&] {
                std::cout << (format.terse || format.which ? "" : name + " is ") << path << '\n';
            });
        }
        if (!found && !(all && any_found)) {
            if (format.kind_only) {
                std::cout << name << ": none\n";
            } else if (!format.terse || format.which) {
                std::cout << name << " not found\n";
            }
            status = 1;
        }
    }
    return all && format.terse && any_found ? 0 : status;
}

}  // namespace

int zsh_command(Built_ins& builtins, const std::vector<std::string>& args) {
    return command_command(args, builtins.owner_shell(), describe_names);
}

int zsh_whence(Built_ins& builtins, const std::vector<std::string>& args) {
    const auto& name = args.front();
    const std::string_view allowed = name == "whence" ? "acfpvw" : name == "which" ? "apw" : "afpw";
    size_t first = 1;
    std::set<char> flags;
    if (!builtin_parse_short_options(args, first, name, [&](char option) {
            if (allowed.find(option) == std::string_view::npos) {
                return false;
            }
            flags.insert(option);
            return true;
        })) {
        return 1;
    }
    return describe_names(args, builtins.owner_shell(), first, flags);
}
