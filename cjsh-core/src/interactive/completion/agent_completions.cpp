/*
  agent_completions.cpp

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

#include "agent_completions.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "agent_commands.h"
#include "agent_mode.h"
#include "agent_session.h"
#include "completion_tracker.h"
#include "isocline/isocline.h"
#include "string_utils.h"

namespace {
using agent_session::Completion;
using Clock = std::chrono::steady_clock;

constexpr std::string_view spaces = " \t\r\n";

enum class AgentCompletion : std::uint8_t {
    // The input is not a request for a persistent agent, or it needs the usual completions.
    None,
    Done,
    // The word names a file. `file_prefix` contains the start of the path.
    File
};

// The request that waits for the command list of a server.
struct PendingCommands {
    std::string session;
    Clock::time_point deadline;
};

bool poll_commands(void* arg, bool cancel) noexcept {
    std::unique_ptr<PendingCommands> pending(static_cast<PendingCommands*>(arg));
    if (!cancel && Clock::now() < pending->deadline &&
        agent_session::loading_commands(pending->session)) {
        (void)pending.release();
        return false;
    }
    return true;
}

// Start the server only after an explicit completion key, and wait while it loads its commands.
void load(ic_completion_env_t* cenv, agent_session::Config& config) {
    if (ic_completion_is_hint(cenv) || !ic_completion_can_defer(cenv) ||
        !agent_session::load_commands(config)) {
        return;
    }
    auto pending = std::make_unique<PendingCommands>(
        PendingCommands{config.name, Clock::now() + std::chrono::seconds(30)});
    if (ic_set_completion_poll(cenv, poll_commands, pending.get(), true)) {
        (void)pending.release();
    }
}

// Offer the names that start with the word first. Then offer the names that contain it.
bool add_matches(ic_completion_env_t* cenv, std::vector<Completion> items, std::string_view word,
                 const std::string& marker) {
    const auto wanted = string_utils::to_lower_copy(std::string(word));
    const auto position = [&](const Completion& item) {
        return string_utils::to_lower_copy(item.text).find(wanted);
    };
    const bool hint = ic_completion_is_hint(cenv);
    items.erase(std::remove_if(items.begin(), items.end(),
                               [&](const Completion& item) {
                                   const auto at = position(item);
                                   return hint ? at != 0 : at == std::string::npos;
                               }),
                items.end());
    std::stable_partition(items.begin(), items.end(),
                          [&](const Completion& item) { return position(item) == 0; });
    const auto size = static_cast<long>(marker.size() + word.size());
    for (const auto& item : items) {
        const auto text = marker + item.text;
        if (ic_stop_completing(cenv) ||
            !completion_tracker::safe_add_completion_prim_with_source(
                cenv, (text + " ").c_str(), text.c_str(), nullptr,
                item.description.empty() ? nullptr : item.description.c_str(), size, 0)) {
            break;
        }
    }
    return !items.empty();
}
// Complete the text before the cursor.
AgentCompletion complete_request(ic_completion_env_t* cenv, std::string_view input,
                                 std::string* file_prefix) {
    auto* config = agent_mode::session_for(input);
    if (config == nullptr) {
        return AgentCompletion::None;
    }
    const auto text = input.substr(config->prefix.size());
    const size_t space = text.find_last_of(spaces);
    const auto word = space == std::string_view::npos ? text : text.substr(space + 1);
    const bool first = text.find_first_not_of(spaces) == text.size() - word.size();
    if (first && !word.empty() && word.front() == '/') {
        const auto name = word.substr(1);
        if (name.find('/') != std::string_view::npos) {
            return AgentCompletion::None;
        }
        load(cenv, *config);
        // The word can also be a path, such as "/tmp".
        return add_matches(cenv, agent_session::command_names(*config), name, "/") ||
                       agent_session::loading_commands(config->name)
                   ? AgentCompletion::Done
                   : AgentCompletion::None;
    }
    if (const auto command = agent_session::parse_request(text)) {
        const size_t argument =
            text.find_first_not_of(spaces, text.find(command->name) + command->name.size());
        const auto value =
            argument == std::string_view::npos ? std::string_view() : text.substr(argument);
        const bool setting = agent_session::known_command(*config, command->name);
        if (setting && config->protocol != "acp" &&
            (command->name == "model" || command->name == "effort")) {
            load(cenv, *config);
        }
        const auto values = agent_session::command_values(*config, command->name);
        if (!values.empty()) {
            (void)add_matches(cenv, values, value, "");
            return AgentCompletion::Done;
        }
        if (setting && agent_session::loading_commands(config->name)) {
            return AgentCompletion::Done;
        }
    }
    if (!word.empty() && word.front() == '$' && config->protocol != "acp") {
        load(cenv, *config);
        if (add_matches(cenv, agent_session::skill_names(*config), word.substr(1), "$") ||
            agent_session::loading_commands(config->name)) {
            return AgentCompletion::Done;
        }
    }
    if (word.size() > 1 && word.front() == '@') {
        file_prefix->assign(word.substr(1));
        return AgentCompletion::File;
    }
    return AgentCompletion::None;
}
}  // namespace

bool complete_agent_request(ic_completion_env_t* cenv, const char* prefix,
                            FileCompleter* complete_file) {
    long cursor = 0;
    const char* input = ic_completion_input(cenv, &cursor);
    if (input == nullptr || cursor < 0) {
        return false;
    }
    const completion_tracker::ScopedCompletionSession completion_session(cenv, prefix);
    std::string file_prefix;
    const auto result = complete_request(
        cenv, std::string_view(input).substr(0, static_cast<size_t>(cursor)), &file_prefix);
    if (result == AgentCompletion::File) {
        complete_file(cenv, file_prefix.c_str(), false);
    }
    return result != AgentCompletion::None;
}
