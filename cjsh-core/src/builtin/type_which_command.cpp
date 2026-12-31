/*
  type_which_command.cpp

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

#include "type_which_command.h"

#include "builtin.h"
#include "builtin_help.h"
#include "builtin_option_parser.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <iostream>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include "cjsh_filesystem.h"
#include "command_lookup.h"
#include "error_out.h"
#include "interpreter.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"

namespace {

using ResolutionEntries = std::vector<command_lookup::CommandResolutionEntry>;
using ResolutionKind = command_lookup::CommandResolutionKind;

constexpr std::array<const char*, 4> kCjshCustomCommands = {"echo", "printf", "pwd", "cd"};

bool has_kind(const ResolutionEntries& entries, ResolutionKind kind) {
    return std::any_of(
        entries.begin(), entries.end(),
        [&](const command_lookup::CommandResolutionEntry& entry) { return entry.kind == kind; });
}

std::string value_for_kind(const ResolutionEntries& entries, ResolutionKind kind) {
    auto it = std::find_if(
        entries.begin(), entries.end(),
        [&](const command_lookup::CommandResolutionEntry& entry) { return entry.kind == kind; });
    return it == entries.end() ? std::string{} : it->value;
}

bool is_cjsh_custom_command(const std::string& name) {
    return std::find(kCjshCustomCommands.begin(), kCjshCustomCommands.end(), name) !=
           kCjshCustomCommands.end();
}

void append_path_resolution(ResolutionEntries& entries, const std::string& name) {
    std::string path = cjsh_filesystem::find_executable_in_path(name);
    if (!path.empty()) {
        entries.push_back({ResolutionKind::Path, std::move(path)});
    }
}

template <typename Printer>
bool emit_which_match(const ResolutionEntries& entries, ResolutionKind kind, bool silent,
                      Printer&& printer) {
    if (!has_kind(entries, kind)) {
        return false;
    }
    if (!silent) {
        printer(value_for_kind(entries, kind));
    }
    return true;
}

std::optional<std::set<char>> lookup_flags(const std::vector<std::string>& args, size_t& first_name,
                                           const char* command, std::string_view allowed) {
    std::set<char> flags;
    const bool last_format =
        config::dialect_policy().builtin.last_type_format && std::string_view(command) == "type";
    if (!builtin_parse_short_options(args, first_name, command, [&](char option) {
            if (allowed.find(option) == std::string_view::npos) {
                return false;
            }
            // The last output option wins in Bash. Keep -P for the search even after -t.
            if (last_format && (option == 'p' || option == 'P')) {
                flags.erase('t');
            }
            flags.insert(option);
            return true;
        })) {
        return std::nullopt;
    }
    return flags;
}

}  // namespace

int type_command(const std::vector<std::string>& args, Shell* shell) {
    const bool whence = args.front() == "whence";
    const bool zsh = config::dialect_policy().builtin.whence_options;

    if (!whence && !zsh &&
        builtin_handle_help(args, {"Usage: type [-afptP] NAME [NAME ...]",
                                   "Display how the shell resolves each NAME."})) {
        return 0;
    }
    std::string_view allowed = "afptP";
    if (zsh) {
        allowed = whence ? "acfpvw" : args.front() == "which" ? "apw" : "afpw";
    }
    size_t first = 1;
    const auto flags = lookup_flags(args, first, args.front().c_str(), allowed);
    if (!flags) {
        return zsh ? 1 : 2;
    }
    return describe_commands(args, shell, first, *flags);
}

int describe_commands(const std::vector<std::string>& args, Shell* shell, size_t first,
                      const std::set<char>& flags) {
    const auto& cmd = args.front();
    const bool command = cmd == "command";
    const bool whence = cmd == "whence";

    const bool zsh = config::dialect_policy().builtin.whence_options;
    if (first >= args.size()) {
        return zsh ? 1 : 0;
    }
    const auto has = [&](char option) { return flags.count(option) != 0; };
    const bool all = has('a');
    const bool quiet = has('q');
    const bool which = cmd == "which" || has('c');
    const bool terse = command ? !has('V') : whence && !has('v');
    const bool path_only = !command && (has('P') || has('p'));
    const bool force_path = has('P') || (zsh && path_only);
    const bool default_path = command && has('p');
    const bool verbose = !terse && (!path_only || zsh);
    const bool display_body = zsh ? which || has('f') : !config::is_posix_mode();
    const size_t end = args.size();
    int status = 0;
    bool any_found = false;
    for (size_t i = first; i < end; ++i) {
        const std::string& name = args[i];
        const auto resolution = command_lookup::resolve_command(name, shell);
        const auto global = shell->dialect_state.global_aliases.find(name);
        const bool global_alias = zsh && global != shell->dialect_state.global_aliases.end();
        const auto* suffix = zsh && !global_alias && !resolution.has_alias
                                 ? shell->dialect_state.suffix_alias(name)
                                 : nullptr;
        bool found = false;

        // Report one kind. The result is true when the search for this name stops.
        const auto report = [&](bool present, const char* kind, const auto& describe) {
            if (!present) {
                return false;
            }
            found = true;
            any_found = true;
            if (quiet) {
                return !all;
            }
            if (has('t')) {
                std::cout << kind << '\n';
            } else if (has('w')) {
                const bool suffix_kind = suffix && std::string_view(kind) == "suffix alias";
                std::cout << (suffix_kind ? suffix->first : name) << ": " << kind << '\n';
            } else if (!path_only || zsh) {
                describe();
            }
            return !all;
        };
        const auto report_alias = [&] {
            const char* kind = suffix ? "suffix alias" : global_alias ? "global alias" : "alias";
            return report(resolution.has_alias || global_alias || suffix, kind, [&] {
                const auto& key = suffix ? suffix->first : name;
                const auto& value = suffix         ? suffix->second
                                    : global_alias ? global->second
                                                   : resolution.alias_value;
                if (which) {
                    std::cout << key
                              << (suffix         ? ": suffix aliased to "
                                  : global_alias ? ": globally aliased to "
                                                 : ": aliased to ")
                              << value << '\n';
                } else if (terse && command && suffix) {
                    std::cout << value << '\n';
                } else if (terse && command) {
                    std::cout << (global_alias ? "alias -g " : "alias ");
                    {
                        std::cout << name << "="
                                  << (zsh ? cjsh_env::quote_reusable_value(value)
                                          : cjsh_env::quote_shell_value(value));
                    }
                    std::cout << '\n';
                } else if (zsh) {
                    if (!terse) {
                        std::cout << key << (global_alias || suffix ? " is a " : " is an ") << kind
                                  << " for ";
                    }
                    std::cout << value << '\n';
                } else {
                    std::cout << name << " is aliased to `" << value << "'\n";
                }
            });
        };
        const auto report_keyword = [&] {
            const bool declaration =
                zsh &&
                (name == "typeset" || name == "export" || name == "readonly" || name == "local" ||
                 name == "declare" || name == "integer" || name == "float");
            const bool keyword = resolution.is_keyword;
            return report(keyword || declaration, zsh ? "reserved" : "keyword", [&] {
                std::cout << name;
                if (which) {
                    std::cout << ": shell reserved word";
                } else if (!terse) {
                    std::cout << (zsh ? " is a reserved word" : " is a shell keyword");
                }
                std::cout << '\n';
            });
        };
        const auto report_function = [&] {
            return report(resolution.has_function && (zsh || !has('f')), "function", [&] {
                auto* interpreter = shell->get_interpreter();
                if (zsh && !display_body && !terse) {
                    auto origin = interpreter->function_source(name);
                    if (origin == interpreter->get_variable_value("0")) {
                        if (config::execute_command) {
                            origin = config::shell_dialect_name();
                        } else if (config::commands_from_stdin) {
                            origin.clear();
                        }
                    }
                    std::cout << name
                              << (interpreter->autoload_pending(name)
                                      ? " is an autoload shell function"
                                      : " is a shell function");
                    if (!origin.empty()) {
                        std::cout << " from " << origin;
                    }
                    std::cout << '\n';
                } else if (terse && !which && !(zsh && display_body)) {
                    std::cout << name << '\n';
                    return;
                } else if (!zsh) {
                    std::cout << name << " is a function\n";
                }
                if (display_body) {
                    if (auto body = interpreter->get_function_definition_text(name)) {
                        std::cout << *body << '\n';
                    }
                }
            });
        };
        const bool special = config::is_posix_mode() && is_posix_special_builtin(name);
        const auto report_builtin = [&] {
            return report(resolution.is_builtin, "builtin", [&] {
                std::cout << name;
                if (which) {
                    std::cout << ": shell built-in command";
                } else if (!terse) {
                    std::cout << (special ? " is a special shell builtin" : " is a shell builtin");
                }
                std::cout << '\n';
            });
        };

        if (!force_path) {
            if (command && !zsh) {
                if (report_alias() || report_function() || report_builtin() || report_keyword()) {
                    continue;
                }
            } else if (config::is_posix_mode()
                           ? report_keyword() || report_alias() || (special && report_builtin()) ||
                                 report_function() || (!special && report_builtin())
                           : report_alias() || report_keyword() || report_function() ||
                                 report_builtin()) {
                continue;
            }
        }

        const bool slash = name.find('/') != std::string::npos;

        const auto report_file = [&](std::string path) {
            if (path.empty()) {
                return;
            }
            if ((command && !zsh && !config::dialect_policy().builtin.command_any_match)) {
                path = cjsh_filesystem::absolute_command_path(path);
            }
            if (!quiet) {
                if (has('t')) {
                    std::cout << "file\n";
                } else if (has('w')) {
                    std::cout << name << ": command\n";
                } else {
                    if (verbose && !which) {
                        std::cout << name << " is ";
                    }
                    std::cout << path << '\n';
                }
            }
            found = true;
            any_found = true;
        };
        if (!all || slash) {
            report_file(default_path ? cjsh_filesystem::find_executable_in_default_path(name)
                                     : cjsh_filesystem::find_executable_in_path(name));
        } else {
            const std::string path_value = cjsh_env::get_shell_variable_value("PATH");
            size_t begin = 0;
            while (begin <= path_value.size()) {
                const size_t stop = std::min(path_value.find(':', begin), path_value.size());
                const std::string directory = path_value.substr(begin, stop - begin);
                report_file(cjsh_filesystem::find_executable_in_path_string(
                    name, directory.empty() ? "." : directory));
                begin = stop + 1;
            }
        }
        if (!found && !(zsh && all && any_found)) {
            if (has('w')) {
                std::cout << name << ": none\n";
            } else if (zsh && (verbose || which)) {
                std::cout << name << " not found\n";
            } else if (verbose && !quiet && !has('t')) {
                print_error({ErrorType::UNKNOWN_ERROR,
                             ErrorSeverity::ERROR,
                             cmd,
                             name + ": not found",
                             {}});
            }
            status = 1;
        }
    }
    return (command && config::dialect_policy().builtin.command_any_match && any_found) ||
                   (zsh && all && terse && any_found)
               ? 0
               : status;
}

int which_command(const std::vector<std::string>& args, Shell* shell) {
    if (config::dialect_policy().builtin.whence_options) {
        return type_command(args, shell);
    }
    if (builtin_handle_help(args,
                            {"Usage: which [-as] NAME [NAME ...]",
                             "Show how commands would be resolved in the current environment."})) {
        return 0;
    }
    if (args.size() < 2) {
        print_error({ErrorType::INVALID_ARGUMENT,
                     "which",
                     "missing name operand",
                     {"Usage: which [-as] NAME [NAME ...]"}});
        return 1;
    }

    size_t start_index = 1;
    const auto flags = lookup_flags(args, start_index, "which", "as");
    if (!flags) {
        return 1;
    }
    const bool show_all = flags->count('a') != 0;
    const bool silent = flags->count('s') != 0;

    int return_code = 0;

    for (size_t i = start_index; i < args.size(); ++i) {
        const std::string& name = args[i];
        bool found = false;
        bool found_executable = false;

        auto entries = command_lookup::list_resolution_entries(name, shell);
        const bool is_cjsh_custom = is_cjsh_custom_command(name);

        if (is_cjsh_custom &&
            emit_which_match(entries, ResolutionKind::Builtin, silent, [&](const std::string&) {
                std::cout << name << " is a cjsh builtin (custom implementation)\n";
            })) {
            found = true;
            if (!show_all) {
                continue;
            }
        }

        append_path_resolution(entries, name);
        if (emit_which_match(entries, ResolutionKind::Path, silent, [&](const std::string& value) {
                std::cout << cjsh_filesystem::absolute_command_path(value) << '\n';
            })) {
            found = true;
            found_executable = true;
            if (!show_all && !is_cjsh_custom) {
                continue;
            }
        }

        if (show_all || (!found_executable && !is_cjsh_custom)) {
            if (emit_which_match(entries, ResolutionKind::Builtin, silent, [&](const std::string&) {
                    std::cout << "which: " << name << " is a shell builtin\n";
                })) {
                found = true;
            }

            if (((shell != nullptr) && (show_all || !found)) &&
                emit_which_match(
                    entries, ResolutionKind::Alias, silent, [&](const std::string& value) {
                        std::cout << "which: " << name << " is aliased to `" << value << "'\n";
                    })) {
                found = true;
            }

            if (((shell != nullptr) && (show_all || !found)) &&
                emit_which_match(entries, ResolutionKind::Function, silent,
                                 [&](const std::string&) {
                                     std::cout << "which: " << name << " is a function\n";
                                 })) {
                found = true;
            }
        }

        if (!found) {
            if (!silent) {
                print_error({ErrorType::UNKNOWN_ERROR,
                             ErrorSeverity::ERROR,
                             "which",
                             name + " not found",
                             {}});
            }
            return_code = 1;
        }
    }

    return return_code;
}
