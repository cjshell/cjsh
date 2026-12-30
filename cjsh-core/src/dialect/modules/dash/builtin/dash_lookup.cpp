/*
  dash_lookup.cpp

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

#include "dash_builtins.h"

#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstddef>
#include <iostream>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "../dash_dialect.h"
#include "builtin.h"
#include "builtin_option_parser.h"
#include "cjsh_filesystem.h"
#include "command_command.h"
#include "command_lookup.h"
#include "dialect_profile.h"
#include "error_out.h"
#include "hash_command.h"
#include "interpreter.h"
#include "parser.h"
#include "shell.h"
#include "shell_env.h"

namespace {

// Only the first percent sign can introduce a marker. Other names are literal.
struct Component {
    explicit Component(std::string_view text) : directory(text) {
        const auto percent = text.find('%');
        if (percent != text.npos) {
            const auto marker = text.substr(percent);
            function = marker.substr(0, 5) == "%func";
            builtin = marker.substr(0, 8) == "%builtin";
            if (function || builtin) {
                directory = text.substr(0, percent);
            }
        }
    }
    std::string_view directory;
    bool function = false;
    bool builtin = false;
};

std::optional<std::string_view> directory(std::string_view entry, config::SearchKind kind) {
    const Component part(entry);
    if (part.builtin || (part.function && kind == config::SearchKind::Executable)) {
        return std::nullopt;
    }
    return part.directory;
}

std::string candidate(std::string_view dir, const std::string& name) {
    return dir.empty() ? name : std::string(dir) + "/" + name;
}

bool replaceable(std::string_view name) {
    return name == "[" || name == "chdir" || name == "echo" || name == "printf" || name == "test";
}

size_t builtin_position(std::string_view path) {
    if (path.substr(0, 8) == "%builtin") {
        return 0;
    }
    const auto marker = path.find(":%builtin");
    return marker == path.npos ? 0 : marker + 1;
}

bool prefer_external(const std::string& name, std::optional<std::string_view> override_path) {
    if (!replaceable(name)) {
        return false;
    }
    const auto current = override_path ? std::string{} : cjsh_env::get_shell_variable_value("PATH");
    const auto path = override_path.value_or(current);
    const size_t position = builtin_position(path);
    return position &&
           !cjsh_filesystem::find_executable_in_path_string(name, path.substr(0, position - 1))
                .empty();
}

std::string function_file(const std::string& name,
                          std::optional<std::string_view> override_path = {},
                          bool execute = false) {
    if (name.empty() || name.find('/') != name.npos) {
        return {};
    }
    const auto current = override_path ? std::string{} : cjsh_env::get_shell_variable_value("PATH");
    auto path = override_path.value_or(current);
    if (path.find("%func") == path.npos || command_lookup::has_shell_function(name, shell.get()) ||
        (!override_path && cjsh_filesystem::get_path_hash_entry(name, execute))) {
        return {};
    }
    if (command_lookup::is_shell_builtin(name, shell.get())) {
        const size_t position = builtin_position(path);
        if (!replaceable(name) || !position) {
            return {};
        }
        path = path.substr(0, position - 1);
    }
    auto previous =
        execute && !override_path ? cjsh_filesystem::get_path_hash_entry(name) : std::nullopt;
    while (!path.empty()) {
        const auto colon = path.find(':');
        const Component part(path.substr(0, colon));
        if (!part.builtin) {
            const auto file = candidate(part.directory, name);
            const bool absolute = !part.directory.empty() && part.directory.front() == '/';
            if (previous && !part.function && *previous == file) {
                if (absolute) {
                    break;
                }
                previous.reset();
            }
            struct stat info{};
            if ((!previous || !absolute) && stat(file.c_str(), &info) == 0 &&
                S_ISREG(info.st_mode)) {
                if (part.function) {
                    return file;
                }
                if (access(file.c_str(), X_OK) == 0) {
                    break;
                }
            }
        }
        if (colon == path.npos) {
            break;
        }
        path.remove_prefix(colon + 1);
    }
    return {};
}

int load_function(const std::string& name, const std::string& file,
                  const std::string& caller = {}) {
    const DialectEvaluation lookup("lookup", caller);
    const int status = shell->execute_script_file(file);
    if (cjsh_env::exit_requested() || shell->get_interpreter()->line_stopped()) {
        return status;
    }
    if (shell->get_interpreter()->has_function(name)) {
        return 0;
    }
    print_error({ErrorType::RUNTIME_ERROR, caller, name + " not defined in " + file, {}});
    return caller.empty() ? cjsh_env::script_error_exit(2) : 2;
}

int prepare_pipeline_name(const std::string& name) {
    const auto file = function_file(name, {}, true);
    if (!file.empty()) {
        using Scope = ShellScriptInterpreter::LocalScope;
        const Scope locals(*shell->get_interpreter(), Scope::Kind::Command);
        return locals.finish(load_function(name, file));
    }
    if (name.find('/') == name.npos && !command_lookup::has_shell_function(name, shell.get()) &&
        (!command_lookup::is_shell_builtin(name, shell.get()) ||
         prefer_external(name, std::nullopt)) &&
        !cjsh_filesystem::get_path_hash_entry(name, true)) {
        (void)cjsh_filesystem::resolve_executable_for_execution(name);
    }
    return 0;
}

void prepare_command(Command& command) {
    const size_t first = command.assignment_word_count;
    if (first >= command.args.size()) {
        return;
    }
    std::vector<std::pair<std::string, std::string>> assignments;
    if (first != 0 && command.collect_env_assignments(assignments) != first) {
        return;
    }
    const auto path = cjsh_env::find_path_assignment_override(assignments);
    if (path) {
        cjsh_filesystem::reset_path_hash();
    }
    auto file = function_file(command.args[first], path, true);
    if (file.empty()) {
        return;
    }
    // Load the definition after the executor applies the command's redirections.
    if (!command.traced) {
        shell->trace_command(command);
        command.traced = true;
    }
    // The action owns the prefix in both the parent and a pipeline child.
    command.args.erase(command.args.begin(),
                       command.args.begin() + static_cast<std::ptrdiff_t>(first));
    command.assignment_word_count = 0;
    command.tree_action = [file = std::move(file),
                           assignments = std::move(assignments)](Command& stage) mutable {
        if (!cjsh_env::remove_readonly_assignments(assignments, true)) {
            return cjsh_env::readonly_assignment_exit(stage.args, 0);
        }
        const cjsh_env::TemporaryEnvAssignmentScope scope(shell.get(), assignments);
        using Scope = ShellScriptInterpreter::LocalScope;
        const Scope locals(*shell->get_interpreter(), Scope::Kind::Command);
        if (const int status = load_function(stage.args.front(), file);
            status || cjsh_env::exit_requested()) {
            return locals.finish(status);
        }
        return locals.finish(shell->get_interpreter()->invoke_function(stage.args));
    };
}

int describe(const std::string& name, Shell* owner, bool verbose, bool default_path,
             const std::string& caller) {
    auto command = command_lookup::resolve_command(name, owner);
    if (verbose) {
        std::cout << name;
    }
    if (!command.is_keyword && !command.has_alias && !default_path) {
        const auto file = function_file(name);
        if (!file.empty()) {
            std::cout.flush();
            if (const int status = load_function(name, file, caller);
                status || cjsh_env::exit_requested()) {
                return status;
            }
            command.has_function = true;
        } else if (command.is_builtin && prefer_external(name, std::nullopt)) {
            command.is_builtin = false;
        }
    }
    const bool special = command.is_builtin && is_posix_special_builtin(name);
    std::string description;
    if (command.is_keyword) {
        description = "a shell keyword";
    } else if (command.has_alias) {
        if (!verbose) {
            std::cout << "alias " << name << '=' << dash_quote(command.alias_value) << '\n';
            return 0;
        }
        description = "an alias for " + command.alias_value;
    } else if (special) {
        description = "a special shell builtin";
    } else if (command.has_function) {
        description = "a shell function";
    } else if (command.is_builtin) {
        description = "a shell builtin";
    } else {
        if (name.find('/') != std::string::npos) {
            if (access(name.c_str(), F_OK) == 0) {
                description = name;
            }
        } else if (default_path) {
            description = cjsh_filesystem::find_executable_in_default_path(name);
        } else if (auto cached = cjsh_filesystem::get_path_hash_entry(name)) {
            description = (verbose ? "a tracked alias for " : "") + *cached;
        } else {
            description = cjsh_filesystem::find_executable_in_path(name);
        }
        if (description.empty()) {
            if (verbose) {
                std::cout << ": not found\n";
            }
            return 127;
        }
        if (!verbose) {
            std::cout << description << '\n';
            return 0;
        }
    }
    if (verbose) {
        std::cout << " is " << description;
    } else {
        std::cout << name;
    }
    std::cout << '\n';
    return 0;
}

int describe_first(const std::vector<std::string>& args, Shell* owner, size_t first,
                   const std::set<char>& flags) {
    return first == args.size() ? 0
                                : describe(args[first], owner, flags.count('V') != 0,
                                           flags.count('p') != 0, "command");
}

}  // namespace

constexpr config::DialectSearch config::dash_search{
    directory, prefer_external, prepare_pipeline_name, prepare_command, true, candidate};

int dash_command(Built_ins& state, const std::vector<std::string>& args) {
    return command_command(args, state.owner_shell(), describe_first);
}

int dash_type(Built_ins& state, const std::vector<std::string>& args) {
    int status = 0;
    for (size_t i = 1; i < args.size(); ++i) {
        const int result = describe(args[i], state.owner_shell(), true, false, "type");
        if (result == 2 || cjsh_env::exit_requested()) {
            return result;
        }
        status |= result;
    }
    return status;
}

int dash_hash(Built_ins&, const std::vector<std::string>& args) {
    // A recursive hash during function loading ends the outer operand list.
    static thread_local size_t generation = 0;
    const auto invocation = ++generation;
    size_t first = 1;
    bool reset = false;
    if (!builtin_parse_short_options(args, first, "hash", [&](char option) {
            reset = option == 'r';
            return reset;
        })) {
        return 2;
    }
    if (reset) {
        cjsh_filesystem::reset_path_hash();
    } else if (first < args.size()) {
        int status = 0;
        for (size_t i = first; i < args.size(); ++i) {
            (void)cjsh_filesystem::remove_path_hash_entry(args[i]);
            const auto file = function_file(args[i]);
            if (!file.empty()) {
                if (const int result = load_function(args[i], file, "hash");
                    result || cjsh_env::exit_requested()) {
                    return result;
                }
                if (generation != invocation) {
                    break;
                }
            } else {
                status |= hash_command({"hash", "--", args[i]});
            }
        }
        return status;
    } else {
        auto entries = cjsh_filesystem::get_path_hash_entries();
        // Dash traverses each of the 31 command buckets in insertion order.
        std::sort(entries.begin(), entries.end(), [](const auto& left, const auto& right) {
            const auto lhs = dash_name_hash(left.command) % 31;
            const auto rhs = dash_name_hash(right.command) % 31;
            return lhs == rhs ? left.sequence < right.sequence : lhs < rhs;
        });
        for (const auto& entry : entries) {
            std::cout << entry.path << (entry.needs_recheck ? "*\n" : "\n");
        }
    }
    return 0;
}
