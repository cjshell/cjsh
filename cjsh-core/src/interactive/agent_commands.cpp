/*
  agent_commands.cpp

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

#include "agent_commands.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "agent_history.h"
#include "agent_json.h"
#include "prompt.h"
#include "string_utils.h"

namespace agent_session {
namespace {
using agent_json::Value;

constexpr size_t max_items = 2000;
constexpr size_t max_name = 200;
constexpr size_t max_description = 160;
constexpr std::string_view spaces = " \t\r\n";

// The user types a name as one word.
bool valid_name(const std::string& name) {
    return !name.empty() && name.size() <= max_name &&
           name.find_first_of(" \t\r\n/") == std::string::npos &&
           prompt::caret_notation(name, false) == name;
}

bool valid_value(const std::string& value) {
    return !value.empty() && value.size() <= max_name &&
           prompt::caret_notation(value, false) == value;
}

bool in_skill_name(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '-' || c == '_' || c == ':';
}

std::string describe(const std::string& name, const std::string& value, const std::string& text) {
    std::string description = name == value ? "" : name;
    if (!text.empty()) {
        description += (description.empty() ? "" : ": ") + text;
    }
    return label_text(description, max_description);
}

void add_choices(const Value& list, const char* key, std::vector<OptionValue>& choices) {
    for (const auto& item : list.items) {
        // A server can put the values in groups.
        if (item["options"].is('[')) {
            add_choices(item["options"], key, choices);
        } else if (valid_value(item[key].text) && choices.size() < max_items) {
            const auto& value = item[key].text;
            choices.push_back(
                {value, describe(item["name"].text, value, item["description"].text)});
        }
    }
}

// Use one name for the same setting of different servers.
std::string option_name(const Value& option) {
    const auto& category = option["category"].text;
    const auto& id = option["id"].text;
    for (const auto& kind : {category, id}) {
        if (kind == "model" || kind == "mode") {
            return kind;
        }
        if (kind == "thought_level" || kind == "effort") {
            return "effort";
        }
    }
    return id;
}

void add_option(Option option, std::vector<Option>& options) {
    if (valid_name(option.name) && !is_builtin(option.name) &&
        find_option(options, option.name) == nullptr && options.size() < 64) {
        options.push_back(std::move(option));
    }
}
}  // namespace

const std::vector<Command>& builtin_commands() {
    static const std::vector<Command> commands = {
        {"new", "Start a new conversation in the current directory", {}},
        {"clear", "Start a new conversation in the current directory", {}},
        {"resume", "Choose a saved session of this directory", {}},
        {"status", "Show the directory, the settings and the usage", {}},
        {"quit", "Leave the session and keep the shell", {}},
        {"exit", "Leave the session and keep the shell", {}},
    };
    return commands;
}

bool is_builtin(std::string_view name) {
    const auto& commands = builtin_commands();
    return std::any_of(commands.begin(), commands.end(),
                       [&](const auto& command) { return command.name == name; });
}

std::optional<Request> parse_request(std::string_view text) {
    const size_t start = text.find_first_not_of(spaces);
    if (start == std::string_view::npos || text[start] != '/') {
        return std::nullopt;
    }
    text.remove_prefix(start + 1);
    const size_t end = std::min(text.find_first_of(spaces), text.size());
    Request request{std::string(text.substr(0, end)),
                    string_utils::trim_ascii_whitespace_copy(std::string(text.substr(end)))};
    if (!valid_name(request.name)) {
        return std::nullopt;
    }
    return request;
}

bool names_file(const std::string& name) {
    std::error_code error;
    return std::filesystem::exists("/" + name, error);
}

std::vector<Command> acp_commands(const Value& list) {
    std::vector<Command> commands;
    for (const auto& item : list.items) {
        const auto& name = item["name"].text;
        if (!valid_name(name) || commands.size() >= max_items) {
            continue;
        }
        const auto& hint = item["input"]["hint"].text;
        commands.push_back(
            {name,
             label_text(item["description"].text + (hint.empty() ? "" : " (" + hint + ")"),
                        max_description),
             {}});
    }
    return commands;
}

std::vector<Command> codex_skills(const Value& result) {
    std::vector<Command> skills;
    for (const auto& directory : result["data"].items) {
        for (const auto& item : directory["skills"].items) {
            const auto& name = item["name"].text;
            const auto& path = item["path"].text;
            const bool known = std::any_of(skills.begin(), skills.end(),
                                           [&](const auto& skill) { return skill.name == name; });
            if (known || !valid_name(name) || path.empty() || item["enabled"].raw == "false" ||
                skills.size() >= max_items) {
                continue;
            }
            const auto& summary = item["interface"]["shortDescription"].text;
            const auto& brief = item["shortDescription"].text;
            skills.push_back({name,
                              label_text(!summary.empty() ? summary
                                         : !brief.empty() ? brief
                                                          : item["description"].text,
                                         max_description),
                              path});
        }
    }
    return skills;
}

std::vector<const Command*> mentioned_skills(std::string_view text,
                                             const std::vector<Command>& skills) {
    std::vector<const Command*> result;
    for (size_t at = text.find('$'); at != std::string_view::npos; at = text.find('$', at + 1)) {
        if (at > 0 && (in_skill_name(text[at - 1]) || text[at - 1] == '\\')) {
            continue;
        }
        size_t end = at + 1;
        while (end < text.size() && in_skill_name(text[end])) {
            ++end;
        }
        // A colon can end the sentence before a list.
        while (end > at + 1 && text[end - 1] == ':') {
            --end;
        }
        const auto name = text.substr(at + 1, end - at - 1);
        const auto skill = std::find_if(skills.begin(), skills.end(),
                                        [&](const auto& item) { return item.name == name; });
        if (skill != skills.end() &&
            std::find(result.begin(), result.end(), &*skill) == result.end()) {
            result.push_back(&*skill);
        }
    }
    return result;
}

std::vector<Option> acp_config_options(const Value& list) {
    std::vector<Option> options;
    for (const auto& item : list.items) {
        const auto& type = item["type"].text;
        if (!type.empty() && type != "select") {
            continue;
        }
        Option option{option_name(item),
                      item["currentValue"].text,
                      {},
                      "session/set_config_option",
                      item["id"].text};
        add_choices(item["options"], "value", option.choices);
        add_option(std::move(option), options);
    }
    return options;
}

void add_acp_legacy_options(const Value& result, std::vector<Option>& options) {
    if (const auto& models = result["models"]; models.is('{')) {
        Option option{"model", models["currentModelId"].text, {}, "session/set_model", "modelId"};
        add_choices(models["availableModels"], "modelId", option.choices);
        add_option(std::move(option), options);
    }
    if (const auto& modes = result["modes"]; modes.is('{')) {
        Option option{"mode", modes["currentModeId"].text, {}, "session/set_mode", "modeId"};
        add_choices(modes["availableModes"], "id", option.choices);
        add_option(std::move(option), options);
    }
}

void add_codex_models(const Value& result, std::vector<CodexModel>& models) {
    for (const auto& item : result["data"].items) {
        const auto& id = item["model"].text.empty() ? item["id"].text : item["model"].text;
        if (!valid_value(id) || item["hidden"].raw == "true" || models.size() >= max_items) {
            continue;
        }
        CodexModel model{id,
                         describe(item["displayName"].text, id, item["description"].text),
                         item["defaultReasoningEffort"].text,
                         {}};
        for (const auto& effort : item["supportedReasoningEfforts"].items) {
            const auto& value = effort["reasoningEffort"].text;
            if (valid_value(value) && model.efforts.size() < 64) {
                model.efforts.push_back(
                    {value, label_text(effort["description"].text, max_description)});
            }
        }
        models.push_back(std::move(model));
    }
}

const Option* find_option(const std::vector<Option>& options, std::string_view name) {
    const auto match = std::find_if(options.begin(), options.end(),
                                    [&](const auto& option) { return option.name == name; });
    return match == options.end() ? nullptr : &*match;
}

std::optional<std::string> offered_value(const Option& option, const std::string& text) {
    const auto& choices = option.choices;
    if (choices.empty()) {
        return valid_value(text) ? std::optional<std::string>(text) : std::nullopt;
    }
    if (std::any_of(choices.begin(), choices.end(),
                    [&](const auto& choice) { return choice.value == text; })) {
        return text;
    }
    const auto lower = string_utils::to_lower_copy(text);
    const auto match = std::find_if(choices.begin(), choices.end(), [&](const auto& choice) {
        return string_utils::to_lower_copy(choice.value) == lower;
    });
    return match == choices.end() ? std::nullopt : std::optional<std::string>(match->value);
}
}  // namespace agent_session
