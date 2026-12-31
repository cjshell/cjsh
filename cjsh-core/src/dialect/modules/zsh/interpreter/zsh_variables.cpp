/*
  zsh_variables.cpp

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

#include "dialect/modules/zsh/zsh_dialect.h"
#include "dialect_profile.h"
#include "dialect_services.h"

#include <cstdlib>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "dialect/modules/zsh/interactive/zsh_editor.h"
#include "dialect/modules/zsh/shell/zsh_modules.h"
#include "shell.h"
#include "shell_env.h"
#include "string_utils.h"
#include "variable_manager.h"

void config::store_zsh_match(VariableManager& variables, const std::vector<std::string>& captures,
                             const std::string& text, size_t begin, size_t end) {
    (void)variables.assign_variable("MATCH", captures.front(), false);
    (void)variables.set_indexed_array_elements(
        "match", std::vector<std::string>(captures.begin() + 1, captures.end()), true);
    (void)variables.assign_variable(
        "MBEGIN", std::to_string(string_utils::character_count(text.substr(0, begin)) + 1), false);
    (void)variables.assign_variable(
        "MEND", std::to_string(string_utils::character_count(text.substr(0, end))), false);
}

void config::initialize_zsh_environment(const char* user) {
    auto& variables = cjsh_env::env_vars();
    variables.try_emplace("HISTSIZE", "30");
    variables.try_emplace("SAVEHIST", "0");
    variables.try_emplace("KEYTIMEOUT", "40");
    variables.try_emplace("WORDCHARS", "*?_-.[]~=/&;!#$%^(){}<>");
    if (user != nullptr) {
        variables.insert_or_assign("USERNAME", user);
    }
    const auto define = [&](const char* name, const char* alias, const char* fallback) {
        const char* value = getenv(name);
        if (value == nullptr) {
            value = getenv(alias);
        }
        variables.insert_or_assign(name, value != nullptr ? value : fallback);
        variables.insert_or_assign(alias, value != nullptr ? value : fallback);
    };
    define("PS1", "PROMPT", config::interactive_mode ? "%m%# " : "");
    define("PS2", "PROMPT2", config::interactive_mode ? "%_> " : "");
    define("PS3", "PROMPT3", "?# ");
    define("PS4", "PROMPT4", "+%N:%i> ");
    variables.try_emplace("SPROMPT", "zsh: correct '%R' to '%r' [nyae]? ");
}

config::ParameterTie config::zsh_parameter_tie(std::string_view name) {
    if (name.size() < std::string_view("PATH").size()) {
        return {};
    }
    for (const auto& [scalar, array] : {std::pair{"PATH", "path"},
                                        {"CDPATH", "cdpath"},
                                        {"FPATH", "fpath"},
                                        {"MANPATH", "manpath"},
                                        {"MAILPATH", "mailpath"},
                                        {"FIGNORE", "fignore"},
                                        {"MODULE_PATH", "module_path"},
                                        {"PSVAR", "psvar"}}) {
        if (name == scalar || name == array) {
            return {scalar, array};
        }
    }
    return {};
}

std::string_view config::prompt_peer(std::string_view name) {
    if (name.empty() || (name.front() != 'P' && name.front() != 'R')) {
        return {};
    }
    for (const auto& [short_name, long_name] :
         {std::pair<std::string_view, std::string_view>{"PS1", "PROMPT"},
          {"PS2", "PROMPT2"},
          {"PS3", "PROMPT3"},
          {"PS4", "PROMPT4"},
          {"RPS1", "RPROMPT"},
          {"RPS2", "RPROMPT2"}}) {
        if (name == short_name) {
            return long_name;
        }
        if (name == long_name) {
            return short_name;
        }
    }
    return {};
}

const char* config::zsh_default_parameter(std::string_view name) {
    if (name == "FPATH") {
        return zsh_functions_dir;
    }
    if (name == "ZSH_VERSION") {
        return "5.9";
    }
    if (name == "NULLCMD" || name == "READNULLCMD") {
        return name == "NULLCMD" ? "cat" : "more";
    }
    return nullptr;
}

std::string ZshModules::describe_parameter(const VariableManager& variables,
                                           const std::string& name) {
    if (zsh_editor(*shell).completing()) {
        if (name == "words") {
            return "array-local-special";
        }
        if (name == "CURRENT") {
            return "integer-local-special";
        }
        if (name == "compstate") {
            return "association-local-special";
        }
        if (name == "PREFIX" || name == "SUFFIX" || name == "IPREFIX" || name == "ISUFFIX") {
            return "scalar-local-special";
        }
    }
    if (shell && !variables.is_local_variable(name)) {
        if (zsh_editor(*shell).has_parameter(name)) {
            return std::string(zsh_editor(*shell).parameter_type(name));
        }
    }
    if (name == "@" || name == "*") {
        return "array-readonly-special";
    }
    if (name == "?" || name == "#" || name == "status" || name == "ARGC") {
        return "integer-readonly-special";
    }
    if (shell && provides_time(name) && !variables.is_local_variable(name)) {
        const std::string kind = name == "EPOCHSECONDS" ? "integer"
                                 : name == "epochtime"  ? "array"
                                                        : "float";
        return kind + "-readonly-hide-hideval-special";
    }
    if (shell && !variables.is_local_variable(name) && !variables.has_parameter_binding(name)) {
        using Kind = DialectModules::Parameter;
        switch (parameter(name)) {
            case Kind::Association:
                return "association-hide-hideval-special";
            case Kind::ReadonlyAssociation:
                return "association-readonly-hide-hideval-special";
            case Kind::Array:
                return "array-hide-hideval-special";
            case Kind::ReadonlyArray:
                return "array-readonly-hide-hideval-special";
            case Kind::Autoload:
            case Kind::None:
                break;
        }
    }
    if (name == "zsh_eval_context" || name == "ZSH_EVAL_CONTEXT") {
        return name == "zsh_eval_context" ? "array-readonly-tied-special"
                                          : "scalar-readonly-tied-special";
    }
    if (name == "0") {
        return "scalar-special";
    }
    if (!name.empty() && name.find_first_not_of("0123456789") == std::string::npos) {
        return "array-special";
    }

    return {};
}
