/*
  agent_control.cpp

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

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "agent_commands.h"
#include "agent_conversation.h"
#include "agent_history.h"
#include "agent_json.h"

// The slash commands and the settings of a session.
namespace agent_session {
namespace {
using agent_json::quote;
using agent_json::Value;

// Start a sentence with the name of a setting.
std::string title(std::string name) {
    if (!name.empty() && name.front() >= 'a' && name.front() <= 'z') {
        name.front() = static_cast<char>(name.front() - 'a' + 'A');
    }
    return name;
}

// Convert a protocol word such as "budgetLimited" to "budget limited".
std::string words(std::string_view text) {
    std::string result;
    for (const char c : text) {
        if (c >= 'A' && c <= 'Z') {
            result += ' ';
            result += static_cast<char>(c - 'A' + 'a');
        } else {
            result += c;
        }
    }
    return label_text(result);
}

std::string reason(const Value& message) {
    const auto text = label_text(message["error"]["message"].text, 200);
    return text.empty() ? "." : ": " + text;
}

const CodexModel* find_model(const std::vector<CodexModel>& models, const std::string& id) {
    const auto match = std::find_if(models.begin(), models.end(),
                                    [&](const auto& model) { return model.id == id; });
    return match == models.end() ? nullptr : &*match;
}

bool has_skill(const std::vector<Command>& skills, const std::string& name) {
    return std::any_of(skills.begin(), skills.end(),
                       [&](const auto& skill) { return skill.name == name; });
}
}  // namespace

bool Session::working() const {
    return busy() && !warming;
}

bool Session::known_command(const std::string& name) const {
    return is_builtin(name) || find_option(settings(), name) != nullptr ||
           has_skill(commands, name);
}

bool Session::allowed_during_turn(const std::string& text) const {
    if (const auto command = parse_request(text)) {
        if (find_option(settings(), command->name) != nullptr) {
            return true;
        }
    }
    return steering;
}

bool Session::dispatch() {
    const auto command = parse_request(query);
    const auto awaits = [&](const char* method) {
        return std::any_of(lookups.begin(), lookups.end(),
                           [&](const auto& lookup) { return lookup.second == method; });
    };
    held = false;
    if (!command) {
        held = !acp && query.find('$') != std::string::npos && awaits("skills/list");
        return held || prompt();
    }
    const auto& name = command->name;
    const auto current = settings();
    if (const auto* option = find_option(current, name)) {
        held = !acp && awaits("model/list");
        return held || change_setting(*option, command->argument);
    }
    if (acp) {
        return prompt();
    }
    held = awaits("skills/list");
    if (held || has_skill(commands, name) || names_file(name)) {
        return held || prompt();
    }
    reject();
    notice("Unknown command /" + name + ". Press Tab after / to see the commands.");
    return true;
}

std::string Session::input_items() const {
    std::string text = query;
    // Codex names a skill with a dollar sign.
    if (const auto command = parse_request(query); command && has_skill(commands, command->name)) {
        text = "$" + command->name + (command->argument.empty() ? "" : " " + command->argument);
    }
    std::string items = "{\"type\":\"text\",\"text\":" + quote(text) + "}";
    for (const auto* skill : mentioned_skills(text, commands)) {
        items += ",{\"type\":\"skill\",\"name\":" + quote(skill->name) +
                 ",\"path\":" + quote(skill->path) + "}";
    }
    return items;
}

void Session::show_goal(const Value& value) {
    const auto text =
        "Goal " + words(value["status"].text) + ": " + label_text(value["objective"].text, 200);
    if (text != goal) {
        notice(text);
    }
    goal = text;
}

bool Session::goal_active() const {
    return goal.rfind("Goal active:", 0) == 0;
}

std::vector<Option> Session::settings() const {
    if (acp) {
        return options;
    }
    const auto value = [&](const char* name, const std::string& current) {
        const auto next = overrides.find(name);
        return next == overrides.end() ? current : next->second;
    };
    std::vector<Option> result = {{"model", value("model", model), {}, {}, {}},
                                  {"effort", value("effort", effort), {}, {}, {}}};
    for (const auto& item : models) {
        result[0].choices.push_back({item.id, item.description});
    }
    if (const auto* current = find_model(models, result[0].current)) {
        result[1].choices = current->efforts;
    }
    return result;
}

bool Session::change_setting(const Option& option, const std::string& text) {
    if (text.empty()) {
        accept();
        if (option.choices.empty()) {
            notice("The harness did not list values. Type the value after /" + option.name + ".");
        } else {
            asking = option.name;
            offered = false;
            wake_editor();
        }
        return true;
    }
    if (const auto value = offered_value(option, text)) {
        return send_setting(option, *value);
    }
    accept();
    notice("The harness does not offer " + label_text(text) + ". Press Tab after /" + option.name +
           " to see the values.");
    return true;
}

bool Session::send_setting(const Option& option, const std::string& value) {
    if (acp) {
        changing = {option.name, value};
        const bool config_option = option.method == "session/set_config_option";
        return rpc(option.method,
                   "{\"sessionId\":" + quote(thread) +
                       (config_option ? ",\"configId\":" + quote(option.key) + ",\"value\":"
                                      : "," + quote(option.key) + ":") +
                       quote(value) + "}");
    }
    selected[option.name] = value;
    overrides[option.name] = value;
    std::string result = title(option.name) + ": " + value;
    if (option.name == "model") {
        // Another model can support different efforts.
        const auto next = settings()[1];
        const auto* current = find_model(models, value);
        if (current != nullptr && !current->effort.empty() &&
            std::none_of(next.choices.begin(), next.choices.end(),
                         [&](const auto& choice) { return choice.value == next.current; })) {
            selected.erase("effort");
            overrides["effort"] = current->effort;
            result += " · Effort: " + current->effort;
        }
    }
    accept();
    notice(result + ". Your next message applies this setting.");
    return true;
}

bool Session::setting_response(const Value& message) {
    const auto [name, value] = std::exchange(changing, {});
    const auto& result = message["result"];
    if (!result.is('{')) {
        if (applying && name == "model" && selected.count(name) == 0) {
            notice("The harness rejected the requested model" + reason(message));
            return fail();
        }
        notice("The harness rejected /" + name + " " + value + reason(message));
        if (applying) {
            return apply();
        }
        accept();
        return true;
    }
    if (result["configOptions"].is('[')) {
        replace_options(result["configOptions"]);
    } else {
        for (auto& option : options) {
            if (option.name == name) {
                option.current = value;
            }
        }
        read_settings();
        if (name == "model") {
            // The server did not report the effort of the new model.
            effort.clear();
        }
    }
    if (applying) {
        return apply();
    }
    selected[name] = value;
    accept();
    notice(title(name) + ": " + value);
    return true;
}

void Session::replace_options(const Value& list) {
    // Each update replaces the complete set of `configOptions`.
    auto updated = acp_config_options(list);
    for (auto& option : options) {
        if (option.method != "session/set_config_option" &&
            find_option(updated, option.name) == nullptr) {
            updated.push_back(std::move(option));
        }
    }
    options = std::move(updated);
    read_settings();
}

void Session::read_settings() {
    const auto value = [&](const char* name) {
        const auto* option = find_option(options, name);
        return option == nullptr ? std::string() : label_text(option->current, 120);
    };
    if (auto current = value("model"); !current.empty()) {
        model = std::move(current);
    }
    effort = value("effort");
    mode = value("mode");
}

bool Session::apply() {
    applying = true;
    while (!unapplied.empty()) {
        const auto [name, value] = std::move(unapplied.front());
        unapplied.pop_front();
        const auto* option = find_option(options, name);
        if (option != nullptr && option->current == value) {
            continue;
        }
        if (option != nullptr && offered_value(*option, value) == value) {
            return send_setting(*option, value);
        }
        if (name == "model" && selected.count(name) == 0) {
            notice("The harness did not offer the requested model.");
            return fail();
        }
        std::string text = "The harness no longer offers /" + name;
        text += " " + value + ".";
        notice(text);
    }
    applying = false;
    return ready();
}

std::string Session::turn_overrides() const {
    std::string result;
    for (const auto& [name, value] : overrides) {
        result += "," + quote(name) + ":" + quote(value);
    }
    return result;
}

void Session::apply_overrides() {
    for (const auto& [name, value] : overrides) {
        (name == "model" ? model : effort) = value;
    }
    overrides.clear();
}

bool Session::look_up(const std::string& method, const std::string& cursor) {
    const auto id = std::to_string(++sequence);
    lookups[id] = method;
    const auto params = method == "skills/list" ? "{\"cwds\":[" + quote(directory) + "]}"
                        : cursor.empty()        ? "{}"
                                                : "{\"cursor\":" + quote(cursor) + "}";
    return send("{\"id\":" + id + ",\"method\":" + quote(method) + ",\"params\":" + params + "}");
}

bool Session::lookup_response(const std::string& method, const Value& result) {
    // An older server does not have these methods. The conversation still continues.
    if (method == "model/list") {
        const size_t known = models.size();
        add_codex_models(result, models);
        const auto& cursor = result["nextCursor"].text;
        if (models.size() > known && !cursor.empty() && cursor.size() <= 1024 &&
            !look_up(method, cursor)) {
            return false;
        }
    } else if (result.is('{')) {
        commands = codex_skills(result);
    }
    return !held || !request.empty() || ready();
}

bool Session::loading() const {
    if (failed) {
        return false;
    }
    if (!acp) {
        return request == "initialize" || !lookups.empty();
    }
    if (thread.empty()) {
        return !request.empty() && !listing;
    }
    // A server can send its commands a moment after it opens the session. Some servers have none.
    return applying ||
           (!commands_known && std::chrono::steady_clock::now() - opened < std::chrono::seconds(1));
}

bool Session::renew() {
    for (auto* text : {&thread, &resume_id, &saved_title, &tokens, &cost, &effort, &mode, &goal,
                       &asking, &last_cursor}) {
        text->clear();
    }
    saved.clear();
    choosing = false;
    overrides.clear();
    const auto choice = selected.find("model");
    model = choice == selected.end() ? config.model : choice->second;
    renewed = true;
    warming = true;
    return open();
}
}  // namespace agent_session
