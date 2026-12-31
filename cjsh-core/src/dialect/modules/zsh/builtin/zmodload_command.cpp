/*
  zmodload_command.cpp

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

#include "dialect/modules/zsh/shell/zsh_modules.h"
#include "dialect/modules/zsh/zsh_dialect.h"

#include <algorithm>
#include <cstddef>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "builtin_help.h"
#include "builtin_option_parser.h"
#include "error_out.h"
#include "interpreter.h"
#include "pattern_matcher.h"
#include "shell.h"
#include "shell_dialect.h"
#include "variable_manager.h"

namespace {

using Registry = std::map<std::string_view, std::vector<std::string_view>>;

using Kind = ZshModules::Parameter;
struct ModuleParameter {
    std::string_view feature;
    Kind kind;
    std::string_view module = "zsh/parameter";
};

constexpr ModuleParameter parameters[] = {
    {"p:aliases", Kind::Association},
    {"p:builtins", Kind::ReadonlyAssociation},
    {"p:commands", Kind::Association},
    {"p:dirstack", Kind::Array},
    {"p:dis_builtins", Kind::ReadonlyAssociation},
    {"p:funcfiletrace", Kind::ReadonlyArray},
    {"p:funcsourcetrace", Kind::ReadonlyArray},
    {"p:funcstack", Kind::ReadonlyArray},
    {"p:functrace", Kind::ReadonlyArray},
    {"p:functions", Kind::Association},
    {"p:functions_source", Kind::ReadonlyAssociation},
    {"p:galiases", Kind::Association},
    {"p:history", Kind::ReadonlyAssociation},
    {"p:historywords", Kind::ReadonlyArray},
    {"p:jobdirs", Kind::ReadonlyAssociation},
    {"p:jobstates", Kind::ReadonlyAssociation},
    {"p:jobtexts", Kind::ReadonlyAssociation},
    {"p:modules", Kind::ReadonlyAssociation},
    {"p:options", Kind::Association},
    {"p:parameters", Kind::ReadonlyAssociation},
    {"p:saliases", Kind::Association},
    {"p:keymaps", Kind::ReadonlyArray, "zsh/zleparameter"},
    {"p:widgets", Kind::ReadonlyAssociation, "zsh/zleparameter"},
};

std::vector<std::string_view> parameter_features(std::string_view module) {
    std::vector<std::string_view> result;
    for (const auto& parameter : parameters) {
        if (parameter.module == module) {
            result.push_back(parameter.feature);
        }
    }
    return result;
}

const Registry& registry() {
    static const Registry modules = {
        {"zsh/parameter", parameter_features("zsh/parameter")},
        {"zsh/zle", {}},
        {"zsh/complete", {"b:compadd"}},
        {"zsh/compctl", {}},
        {"zsh/zleparameter", parameter_features("zsh/zleparameter")},
        {"zsh/main", {}},
        {"zsh/mathfunc", ZshModules::math_features()},
        {"zsh/datetime", {"b:strftime", "p:EPOCHSECONDS", "p:EPOCHREALTIME", "p:epochtime"}},
    };
    return modules;
}

int module_error(const std::string& message) {
    print_error({ErrorType::INVALID_ARGUMENT, "zmodload", message, {}});
    return 1;
}

struct ModuleOptions {
    bool test = false;
    bool unload = false;
    bool ignore = false;
    bool features = false;
    bool list = false;
    bool reusable = false;
    bool patterns = false;
    std::optional<std::string> destination;
};

bool read_options(const std::vector<std::string>& args, size_t& first, ModuleOptions& options) {
    std::vector<BuiltinParsedShortOption> parsed;
    if (!builtin_parse_short_options_ex(
            args, first, "zmodload",
            [](char ch) { return std::string_view("euiFlLmP").find(ch) != std::string_view::npos; },
            [](char ch) { return ch == 'P'; }, parsed)) {
        return false;
    }
    for (const auto& option : parsed) {
        switch (option.option) {
            case 'e':
                options.test = true;
                break;
            case 'u':
                options.unload = true;
                break;
            case 'i':
                options.ignore = true;
                break;
            case 'F':
                options.features = true;
                break;
            case 'l':
                options.list = true;
                break;
            case 'L':
                options.reusable = true;
                break;
            case 'm':
                options.patterns = true;
                break;
            case 'P':
                options.destination = option.value;
                break;
            default:
                return false;
        }
    }
    return true;
}

int list_features(Shell& owner, const ModuleOptions& options, const Registry::value_type& module,
                  const ZshModules::Features& enabled,
                  const std::map<std::string_view, char>& selected) {
    if (options.reusable) {
        std::cout << "zmodload -F " << module.first << ' ';
    }
    std::vector<std::string> results;
    for (const auto name : module.second) {
        if (!selected.empty() && !selected.count(name)) {
            continue;
        }
        const bool on = enabled.count(name) != 0;
        if (options.reusable) {
            if (on) {
                std::cout << name << (name == module.second.back() ? '\n' : ' ');
            }
        } else {
            const auto entry = (on ? "+" : "-") + std::string(name);
            if (options.destination) {
                results.push_back(entry);
            } else {
                std::cout << entry << '\n';
            }
        }
    }
    if (options.destination) {
        auto& variables = owner.get_interpreter()->get_variable_manager();
        return variables.set_indexed_array_elements(*options.destination, results) ? 0 : 1;
    }
    return 0;
}

}  // namespace

void ZshModules::load_editor() {
    if (active.try_emplace("zsh/zle").second && shell && shell->get_interpreter()) {
        (void)shell->get_interpreter()->get_variable_manager().set_indexed_array_elements(
            "zle_bracketed_paste", {"\x1b[?2004h", "\x1b[?2004l"}, true);
    }
}

void ZshModules::load_completion() {
    load_editor();
    if (has_compadd()) {
        (void)active["zsh/complete"].insert("b:compadd");
    }
}

bool ZshModules::loaded(std::string_view module) const {
    return active.count(module) != 0;
}

bool ZshModules::enabled(std::string_view module, std::string_view feature) const {
    const auto it = active.find(module);
    return it != active.end() && it->second.count(feature) != 0;
}

ZshModules::Parameter ZshModules::parameter(std::string_view name, bool autoload) {
    // Most scalar names are shorter than any module parameter.
    static constexpr size_t shortest = [] {
        size_t length = parameters[0].feature.size();
        for (const auto& entry : parameters) {
            length = std::min(length, entry.feature.size());
        }
        return length - 2;
    }();
    if (name.size() < shortest) {
        return Parameter::None;
    }
    for (const auto& entry : parameters) {
        if (entry.feature.substr(2) != name) {
            continue;
        }
        if (hidden.count(entry.feature) || disabled.count(entry.feature)) {
            return Parameter::None;
        }
        if (!enabled(entry.module, entry.feature)) {
            if (!autoload) {
                return Parameter::Autoload;
            }
            if (entry.module == "zsh/zleparameter") {
                load_editor();
            }
            (void)active[entry.module].insert(entry.feature);
        }
        return entry.kind;
    }
    return Parameter::None;
}

void ZshModules::hide_parameter(std::string_view name) {
    for (const auto& entry : parameters) {
        if (entry.feature.substr(2) == name) {
            (void)hidden.insert(entry.feature);
            break;
        }
    }
}

std::vector<std::string_view> ZshModules::module_names() const {
    std::vector<std::string_view> names;
    names.reserve(active.size());
    for (const auto& entry : active) {
        names.push_back(entry.first);
    }
    return names;
}

std::vector<std::string_view> ZshModules::parameter_names() {
    std::vector<std::string_view> names;
    for (const auto& entry : parameters) {
        names.push_back(entry.feature.substr(2));
    }
    return names;
}

bool ZshModules::provides_time(std::string_view name) const {
    if (name == "EPOCHSECONDS") {
        return enabled("zsh/datetime", "p:EPOCHSECONDS");
    }
    if (name == "EPOCHREALTIME") {
        return enabled("zsh/datetime", "p:EPOCHREALTIME");
    }
    return name == "epochtime" && enabled("zsh/datetime", "p:epochtime");
}

bool config::is_readonly_zsh_module_parameter(std::string_view name) {
    if (!shell || !shell->get_interpreter()) {
        return false;
    }
    const auto kind = zsh_modules(*shell).parameter(name, false);
    return (kind == Kind::ReadonlyAssociation || kind == Kind::ReadonlyArray ||
            (kind == Kind::Autoload && is_command_trace_array(name)) ||
            zsh_modules(*shell).provides_time(name)) &&
           !shell->get_interpreter()->get_variable_manager().is_local_variable(std::string(name));
}

int ZshModules::command(const std::vector<std::string>& args, Shell& owner) {
    if (builtin_handle_help(args,
                            {"Usage: zmodload [-eiuL] [MODULE ...]",
                             "       zmodload -F [-elmL] [-P ARRAY] MODULE [[+|-]FEATURE ...]",
                             "Load Zsh modules. Use -u to unload them or -e to test them.",
                             "Use -F to select features. Use -lF to list their states."})) {
        return 0;
    }
    ModuleOptions options;
    size_t first = 1;
    if (!read_options(args, first, options)) {
        return 1;
    }
    if ((options.list && !options.features) || (options.destination && !options.list) ||
        (options.unload && (options.features || options.test)) ||
        (options.test && (options.reusable || options.list))) {
        return module_error("incompatible module options");
    }
    int result = 0;
    const auto enable = [&](Features& features, std::string_view feature) {
        if (feature.substr(0, 2) == "p:" && !features.count(feature)) {
            const std::string name(feature.substr(2));
            const auto& variables = owner.get_interpreter()->get_variable_manager();
            if (variables.has_parameter_binding(name)) {
                module_error(name + ": parameter already exists");
                result = 2;
                return;
            }
        }
        if (feature == "p:keymaps" || feature == "p:widgets") {
            load_editor();
        }
        (void)disabled.erase(feature);
        if (features.insert(feature).second) {
            (void)hidden.erase(feature);
        }
    };
    const auto dependencies = [&](std::string_view name) {
        if (name == "zsh/zle" || name == "zsh/complete") {
            load_editor();
        } else if (name == "zsh/compctl") {
            load_completion();
        }
    };
    if (!options.features) {
        if (first == args.size()) {
            for (const auto& entry : active) {
                std::cout << (options.reusable ? "zmodload " : "") << entry.first << '\n';
            }
            return 0;
        }
        for (size_t i = first; i < args.size(); ++i) {
            const auto& name = args[i];
            if (options.test) {
                if (!loaded(name)) {
                    return 1;
                }
            } else if (options.unload) {
                if (active.erase(name) || name == "zsh/parameter" || name == "zsh/zleparameter" ||
                    name == "zsh/zle") {
                    for (const auto feature : registry().at(name)) {
                        (void)disabled.erase(feature);
                        (void)hidden.erase(feature);
                    }
                } else if (!options.ignore) {
                    result = module_error(name + ": module is not loaded");
                }
            } else if (const auto module = registry().find(name); module != registry().end()) {
                dependencies(name);
                auto& features = active[module->first];
                for (const auto feature : module->second) {
                    enable(features, feature);
                }
            } else {
                result = module_error(name + ": no such module");
            }
        }
        return result;
    }
    if (first == args.size()) {
        return module_error("expected a module name");
    }
    const auto& name = args[first++];
    const bool query = options.test || options.list || options.reusable;
    if (query && !loaded(name)) {
        return options.test ? 1 : module_error(name + ": module is not loaded");
    }
    const auto module = registry().find(name);
    if (module == registry().end()) {
        return module_error(name + ": no such module");
    }
    // Validate all selectors before changing the module.
    std::map<std::string_view, char> selected;
    for (; first < args.size(); ++first) {
        std::string_view filter(args[first]);
        const char sign = !filter.empty() && (filter.front() == '+' || filter.front() == '-')
                              ? filter.front()
                              : '\0';
        if (sign) {
            filter.remove_prefix(1);
        }
        bool matched = false;
        for (const auto feature : module->second) {
            if (options.patterns
                    ? PatternMatcher{}.matches_pattern(std::string(feature), std::string(filter))
                    : feature == filter) {
                selected[feature] = sign;
                matched = true;
            }
        }
        if (!matched) {
            return options.test ? 1 : module_error(args[first] + ": no such feature");
        }
    }
    if (options.list || options.reusable) {
        return list_features(owner, options, *module, active.at(module->first), selected);
    }
    if (!options.test) {
        dependencies(name);
    }
    auto& features = active[module->first];
    for (const auto& [feature, sign] : selected) {
        if (options.test) {
            if (sign && (features.count(feature) != 0) != (sign == '+')) {
                return 1;
            }
        } else if (sign == '-') {
            (void)features.erase(feature);
            (void)disabled.insert(feature);
            (void)hidden.erase(feature);
        } else {
            enable(features, feature);
        }
    }
    return result;
}

std::unique_ptr<DialectModules> config::make_zsh_modules() {
    return std::make_unique<ZshModules>();
}

ZshModules& zsh_modules(Shell& owner) {
    return static_cast<ZshModules&>(owner.module_sets.get(config::make_zsh_modules));
}
