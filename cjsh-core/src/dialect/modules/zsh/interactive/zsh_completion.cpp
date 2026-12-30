/*
  zsh_completion.cpp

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

#include "zsh_editor.h"

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "builtin_option_parser.h"
#include "completion_context.h"
#include "completion_utils.h"
#include "dialect/modules/zsh/shell/zsh_modules.h"
#include "error_out.h"
#include "interpreter.h"
#include "isocline/isocline.h"
#include "keybindings.h"
#include "numeric_utils.h"
#include "pattern_matcher.h"
#include "shell.h"
#include "shell_env.h"
#include "variable_manager.h"

namespace {

int completion_error(const std::string& message) {
    print_error({ErrorType::INVALID_ARGUMENT, "compadd", message, {}});
    return 1;
}

int show_completions() {
    const bool suspended = ic_resume_readline_terminal();
    const bool result = ic_execute_key_action(IC_KEY_ACTION_COMPLETE);
    if (suspended) {
        (void)ic_suspend_readline_terminal();
    }
    return result ? 0 : 1;
}

}  // namespace

// Completion parameters exist only during an explicit widget request.
struct ZshEditor::Completion {
    struct Match {
        std::string text;
        std::string display;
        bool space;
        size_t group;
        bool sorted;
    };
    ZshEditor& editor;
    VariableManager& variables;
    Completion* previous;
    std::string raw;
    long before = 0;
    long after = 0;
    char quote = 0;
    bool closed = false;
    bool native = false;
    bool ready = false;
    std::map<std::string, size_t> groups;
    std::set<std::pair<size_t, std::string>> unique;
    std::vector<Match> matches;
    std::string heading;
    std::string replacement;

    Completion(ZshEditor& owner, VariableManager& vm)
        : editor(owner), variables(vm), previous(owner.completion) {
        variables.push_scope();
        editor.completion = this;
    }
    ~Completion() {
        editor.completion = previous;
        variables.pop_scope();
    }

    int insert(std::string text, size_t back = 0, bool inside = true) {
        replacement = std::move(text);
        if (closed) {
            replacement += quote;
            back += static_cast<size_t>(inside);
        }
        ready = true;
        const int result = show_completions();
        size_t cursor = 0;
        if (back && ic_get_cursor_pos(&cursor) && cursor >= back) {
            (void)ic_set_cursor_pos(cursor - back);
        }
        return result;
    }

    int choose(bool reverse) {
        if (matches.empty()) {
            return native ? show_completions() : 1;
        }
        const auto mode = variables.get_variable_value("compstate[insert]");
        const auto list = variables.get_variable_value("compstate[list]");
        auto& menu = editor.menu;
        long index = 0;
        const bool numbered = numeric_utils::parse_long_strict(mode, index);
        if ((mode.empty() && list.empty()) || (numbered && index <= 0)) {
            return 1;
        }
        const auto& first_match = matches.front();
        if (!mode.empty() && !numbered &&
            std::all_of(matches.begin(), matches.end(),
                        [&](const Match& match) { return match.text == first_match.text; })) {
            return insert(first_match.text + (first_match.space ? " " : ""), 0, first_match.space);
        }
        std::stable_sort(matches.begin(), matches.end(), [](const Match& a, const Match& b) {
            return a.group == b.group ? a.sorted && a.text < b.text : a.group < b.group;
        });
        if (mode == "all") {
            std::string text;
            for (const auto& match : matches) {
                text += match.text;
                text += ' ';
            }
            return insert(std::move(text));
        }
        if (numbered || mode == "menu" || mode == "automenu") {
            for (auto& match : matches) {
                menu.choices.push_back(std::move(match.text));
            }
            menu.index = numbered  ? (static_cast<size_t>(index) - 1) % menu.choices.size()
                         : reverse ? menu.choices.size() - 1
                                   : 0;
            return insert(menu.choices[menu.index]);
        }

        // Do not start a modal picker on the first ambiguous Tab. Leave the next key to ZLE.
        const auto& first = matches.front().text;
        size_t length = first.size();
        for (const auto& match : matches) {
            const std::string_view prefix(first.data(), length);
            length = static_cast<size_t>(
                std::mismatch(prefix.begin(), prefix.end(), match.text.begin(), match.text.end())
                    .first -
                prefix.begin());
        }
        while (length > 0 && length < first.size() &&
               (static_cast<unsigned char>(first[length]) & 0xc0U) == 0x80U) {
            --length;
        }
        const auto tail = variables.get_variable_value("SUFFIX");
        const auto closing_quote = static_cast<size_t>(closed);
        const bool extend = !mode.empty() && length + tail.size() > raw.size() - closing_quote;
        menu.pending = !extend || list != "ambiguous";
        if (!list.empty() && menu.pending) {
            std::string labels = std::move(heading);
            for (const auto& match : matches) {
                if (!labels.empty()) {
                    labels += "  ";
                }
                labels += match.display;
            }
            editor.messages.push_back(std::move(labels));
        }
        if (!extend) {
            size_t cursor = 0;
            if (!mode.empty() && (after > 0 || closed) && tail.empty() &&
                ic_get_cursor_pos(&cursor)) {
                (void)ic_set_cursor_pos(cursor + static_cast<size_t>(after) - closing_quote);
            }
            return 0;
        }
        return insert(first.substr(0, length) + tail, tail.size());
    }
};

int ZshEditor::native_completion() {
    if (completion && !completion->ready) {
        completion->native = true;
        return 0;
    }
    return show_completions();
}

int ZshEditor::complete(const Widget& widget, Shell& owner) {
    size_t point = 0;
    const auto* buffer = ic_get_buffer();
    if (!buffer || !ic_get_cursor_pos(&point)) {
        return 1;
    }
    const std::string_view input(buffer);
    const auto [start, length] = completion_context::substitution_at_cursor(input, point);
    const auto [line, cursor] = completion_context::command_at_cursor(
        std::string(input.substr(start, length)), point - start);
    const auto left = completion_context::parse(line, cursor);
    const auto full = completion_context::parse(line);
    std::vector<std::string> words;
    words.reserve(full.words.size() + 1);
    for (const auto& word : full.words) {
        words.push_back(word.raw);
    }
    const size_t current = left.words.size() + (left.at_word_boundary ? 1 : 0);
    if (current == 0 || current > words.size() + 1) {
        return 1;
    }
    if (left.at_word_boundary && !left.cursor_before_existing_word) {
        words.insert(words.begin() + static_cast<std::ptrdiff_t>(current - 1), std::string{});
    }
    if (current > words.size()) {
        return 1;
    }
    auto& vm = owner.get_interpreter()->get_variable_manager();
    Completion request(*this, vm);
    request.raw = words[current - 1];
    request.before = static_cast<long>(left.current_raw_prefix.size());
    request.after = std::max(0L, static_cast<long>(request.raw.size()) - request.before);
    std::string_view style = widget.completion;
    if (!style.empty() && style.front() == '.') {
        style.remove_prefix(1);
    }
    const bool reverse = style == "reverse-menu-complete";
    std::string prefix = request.raw;
    std::string suffix;
    auto pos = left.current_raw_prefix.size();
    if (!prefix.empty() && (prefix.front() == '\'' || prefix.front() == '"')) {
        request.quote = prefix.front();
        prefix.erase(0, 1);
        if (pos > 0) {
            --pos;
        }
        if (!prefix.empty() && prefix.back() == request.quote) {
            prefix.pop_back();
            request.closed = true;
        }
    }
    if (!active || active->name != last_widget) {
        menu = {};
    } else if (!menu.choices.empty()) {
        const auto size = menu.choices.size();
        menu.index = (menu.index + (reverse ? size - 1 : 1)) % size;
        return request.insert(menu.choices[menu.index]);
    }
    if (owner.get_shell_option(ShellOption::CompleteInWord) && pos < prefix.size()) {
        suffix = prefix.substr(pos);
        prefix.resize(pos);
    }
    vm.declare_array_attribute("words", false, true, false);
    vm.set_indexed_array_elements("words", words);
    vm.declare_array_attribute("compstate", true, true, false);
    vm.assign_variable("compstate[context]", "command");
    vm.assign_variable("compstate[nmatches]", "0");
    vm.assign_variable("compstate[restore]", "auto");
    vm.assign_variable("compstate[to_end]",
                       request.after > 0 && !owner.get_shell_option(ShellOption::AlwaysToEnd)
                           ? "single"
                           : "match");
    const bool cycle = reverse || style == "menu-complete" || style == "menu-expand-or-complete" ||
                       owner.get_shell_option(ShellOption::MenuComplete);
    const bool automatic = owner.get_shell_option(ShellOption::AutoMenu);
    const bool list = owner.get_shell_option(ShellOption::AutoList);
    const bool ambiguous = owner.get_shell_option(ShellOption::ListAmbiguous);
    vm.assign_variable("compstate[insert]", style == "list-choices" ? ""
                                            : cycle                 ? "menu"
                                            : !automatic            ? "unambiguous"
                                            : menu.pending          ? "automenu"
                                                                    : "automenu-unambiguous");
    vm.assign_variable("compstate[list]", style == "list-choices" ? "list"
                                          : !list                 ? ""
                                          : ambiguous             ? "ambiguous"
                                                                  : "autolist");
    if (request.quote) {
        vm.assign_variable("compstate[quote]", std::string(1, request.quote));
        vm.assign_variable("compstate[quoting]", request.quote == '\'' ? "single" : "double");
    }
    for (const auto* name : {"CURRENT", "PREFIX", "SUFFIX", "IPREFIX", "ISUFFIX"}) {
        vm.declare_local(name, false);
    }
    vm.set_variable_attribute("CURRENT", VariableManager::AttrInteger, true, true, false);
    vm.assign_variable("CURRENT", std::to_string(current));
    vm.assign_variable("PREFIX", prefix);
    vm.assign_variable("SUFFIX", suffix);
    (void)owner.get_interpreter()->invoke_function({widget.function});
    std::cout.flush();
    std::cerr.flush();
    return request.choose(reverse);
}

bool ZshEditor::publish_completions(ic_completion_env_s* env) const {
    if (!completion || !completion->ready) {
        return false;
    }
    const char* text = completion->replacement.c_str();
    (void)ic_add_completion_prim_with_source(env, text, text, nullptr, "zsh", completion->before,
                                             completion->after);
    return true;
}

namespace {

std::vector<std::string> completion_values(VariableManager& vm, const std::string& name) {
    std::vector<std::string> values;
    if (name.size() >= 2 && name.front() == '(' && name.back() == ')') {
        std::istringstream stream(name.substr(1, name.size() - 2));
        for (std::string word; stream >> word;) {
            values.push_back(std::move(word));
        }
    } else if (!name.empty()) {
        for (auto& entry : vm.get_array_entries(name)) {
            values.push_back(std::move(entry.second));
        }
    }
    return values;
}

std::string characters(std::string_view body) {
    std::string values;
    for (size_t i = 0; i < body.size(); ++i) {
        if (i + 2 < body.size() && body[i + 1] == '-' && body[i] <= body[i + 2]) {
            for (int c = body[i]; c <= body[i + 2]; ++c) {
                values += static_cast<char>(c);
            }
            i += 2;
        } else {
            values += body[i];
        }
    }
    return values;
}

// Braces pair characters by position. Brackets match any member of the other class.
struct CharacterRule {
    std::string typed;
    std::string candidate;
    bool paired;
    bool matches(char a, char b) const {
        const size_t i = typed.find(a);
        return i != std::string::npos && (paired ? (i < candidate.size() && candidate[i] == b)
                                                 : candidate.find(b) != std::string::npos);
    }
};

bool add_rules(const std::string& spec, std::vector<CharacterRule>& rules) {
    std::istringstream parts(spec);
    for (std::string rule; parts >> rule;) {
        const auto eq = rule.find('=');
        if (rule.rfind("m:", 0) != 0 || eq == std::string::npos || eq < 5 || eq + 4 > rule.size()) {
            return false;
        }
        const bool paired = rule[2] == '{';
        const char close = paired ? '}' : ']';
        if ((!paired && rule[2] != '[') || rule[eq - 1] != close || rule[eq + 1] != rule[2] ||
            rule.back() != close) {
            return false;
        }
        rules.push_back({characters(std::string_view(rule).substr(3, eq - 4)),
                         characters(std::string_view(rule).substr(eq + 2, rule.size() - eq - 3)),
                         paired});
    }
    return true;
}

}  // namespace

int ZshEditor::compadd(const std::vector<std::string>& args, Shell& owner) {
    zsh_modules(owner).load_completion();
    if (!completion || completion->ready) {
        return completion_error("call compadd from a completion function");
    }
    std::vector<BuiltinParsedShortOption> options;
    size_t first = 1;
    if (!builtin_parse_short_options_ex(
            args, first, "compadd",
            [](char flag) {
                return std::string_view("QfUakPSpsiIFdXJVOMAD").find(flag) !=
                       std::string_view::npos;
            },
            [](char flag) {
                return std::string_view("QfUak").find(flag) == std::string_view::npos;
            },
            options)) {
        return 1;
    }
    std::map<char, std::string> flags;
    std::vector<CharacterRule> rules;
    char output = 0;
    std::string group;
    for (const auto& option : options) {
        auto& value = flags[option.option];
        value = option.value.value_or("");
        switch (option.option) {
            case 'M':
                if (!add_rules(value, rules)) {
                    return completion_error("invalid match specification");
                }
                break;
            case 'J':
            case 'V':
                group = option.option + value;
                break;
            case 'O':
            case 'A':
            case 'D':
                output = option.option;
                break;
            case 'X':
                completion->heading = value;
                break;
            default:
                break;
        }
    }
    const size_t group_id =
        completion->groups.emplace(group, completion->groups.size()).first->second;
    const bool sorted = group.empty() || group.front() != 'V';
    auto& vm = completion->variables;
    auto prefix = completion_utils::unquote_path(vm.get_variable_value("PREFIX"));
    auto suffix = completion_utils::unquote_path(vm.get_variable_value("SUFFIX"));
    const auto& added_prefix = flags['P'];
    const auto prefix_text = vm.get_variable_value("IPREFIX") + flags['i'] + added_prefix;
    const bool append_space = !flags.count('S');
    const auto suffix_text = flags['S'] + flags['I'] + vm.get_variable_value("ISUFFIX");
    if (!added_prefix.empty() && prefix.compare(0, added_prefix.size(), added_prefix) == 0) {
        prefix.erase(0, added_prefix.size());
    }
    const auto ignored = completion_values(vm, flags['F']);
    const auto labels = completion_values(vm, flags['d']);
    const auto keep =
        output == 'D' ? completion_values(vm, flags['D']) : std::vector<std::string>{};
    std::vector<std::string> captured;
    const PatternMatcher matcher;
    auto equal = [&](char a, char b) {
        return a == b || std::any_of(rules.begin(), rules.end(),
                                     [&](const auto& rule) { return rule.matches(a, b); });
    };
    bool matched = false;
    size_t index = 0;
    const auto add = [&](const std::string& word) {
        const auto number = index++;
        const auto candidate = flags['p'] + word + flags['s'];
        if (!flags.count('U') &&
            (prefix.size() + suffix.size() > candidate.size() ||
             !std::equal(prefix.begin(), prefix.end(), candidate.begin(), equal) ||
             !std::equal(suffix.rbegin(), suffix.rend(), candidate.rbegin(), equal))) {
            return;
        }
        if (std::any_of(ignored.begin(), ignored.end(), [&](const auto& pattern) {
                return matcher.matches_pattern(word, pattern);
            })) {
            return;
        }
        std::string escaped = word;
        const char quote = completion->quote;
        if (!flags.count('Q') && !word.empty()) {
            if (quote) {
                const auto quoted = completion_utils::complete_path_component(
                    std::string_view(completion->raw).substr(0, 1), word, false);
                // Keep the enclosing quotes outside all the match affixes.
                if (quoted.text.size() >= 3) {
                    escaped = quoted.text.substr(1, quoted.text.size() - 3);
                }
            } else {
                escaped = cjsh_env::quote_backslash_value(word);
            }
        }
        if (output) {
            if (output != 'D') {
                captured.push_back(output == 'O' ? word : escaped);
            } else if (number < keep.size()) {
                captured.push_back(keep[number]);
            }
            return;
        }
        matched = true;
        std::string text = prefix_text + flags['p'] + escaped + flags['s'] + suffix_text;
        bool space = append_space;
        if (flags.count('f') && space) {
            std::error_code error;
            const auto status = std::filesystem::status(word, error);
            if (std::filesystem::is_directory(status)) {
                text += '/';
                space = false;
            } else {
                space = std::filesystem::exists(status);
            }
        }
        if (quote) {
            text.insert(text.begin(), quote);
            if (space && !completion->closed) {
                text += quote;
            }
        }
        if (completion->unique.emplace(group_id, text).second) {
            completion->matches.push_back({std::move(text),
                                           number < labels.size() ? labels[number] : word, space,
                                           group_id, sorted});
        }
    };
    for (; first < args.size(); ++first) {
        if (flags.count('a') || flags.count('k')) {
            for (const auto& [key, value] : vm.get_array_entries(args[first])) {
                add(flags.count('a') ? value : key);
            }
        } else {
            add(args[first]);
        }
    }
    if (output) {
        (void)vm.set_indexed_array_elements(flags[output], captured);
    }
    vm.assign_variable("compstate[nmatches]", std::to_string(completion->matches.size()));
    return matched ? 0 : 1;
}
