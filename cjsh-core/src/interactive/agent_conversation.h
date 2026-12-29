/*
  agent_conversation.h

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

#ifndef CJSH_CORE_SRC_INTERACTIVE_AGENT_CONVERSATION_H
#define CJSH_CORE_SRC_INTERACTIVE_AGENT_CONVERSATION_H

#include <sys/types.h>
#include <unistd.h>
#include <chrono>
#include <cstddef>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "agent_commands.h"
#include "agent_history.h"
#include "agent_review.h"
#include "agent_session.h"
#include "agent_transcript.h"
#include "agent_transport.h"

namespace agent_json {
struct Value;
}

namespace agent_session {
std::string working_directory();

// The state of one server and its conversation. The transport thread and the editor share it.
struct Session : Transcript {
    explicit Session(const Config& options)
        : Transcript(options.name),
          config(options),
          directory(working_directory()),
          review_key(config.review_key),
          acp(config.protocol == "acp"),
          steering(config.steering),
          model(config.model) {
    }

    const pid_t owner{getpid()};
    const Config config;
    const std::string directory;
    const std::string& review_key;
    std::string previous_directory;
    Transport transport;
    std::mutex mutex;
    std::string resume_id;
    std::string thread;
    std::string turn;
    std::string request;
    std::string request_id;
    std::string interrupt_id;
    std::string limits_id;
    unsigned sequence{0};
    bool failed{false};
    bool cancelling{false};
    std::string query, entry, draft;
    const bool acp;
    const bool steering;
    std::string model, effort, mode;
    std::string restore_method, last_cursor;
    // The slash commands of an ACP server, or the skills of Codex.
    std::vector<Command> commands;
    bool commands_known{false};
    // The settings of an ACP server, and the models of Codex.
    std::vector<Option> options;
    std::vector<CodexModel> models;
    // The settings that the user selected. A new conversation uses them again.
    std::map<std::string, std::string> selected;
    // The settings that cjsh applies before the first message.
    std::deque<std::pair<std::string, std::string>> unapplied;
    bool applying{false};
    // The setting that the server changes now.
    std::pair<std::string, std::string> changing;
    // The settings that the next message to Codex changes.
    std::map<std::string, std::string> overrides;
    // The setting that awaits a choice from a menu.
    std::string asking;
    // Codex requests that run beside a turn. A message with a command waits for them.
    std::map<std::string, std::string> lookups;
    bool held{false};
    // Tab started this server. It has no message yet.
    bool warming{false};
    // The user asked for a new conversation.
    bool renewed{false};
    std::chrono::steady_clock::time_point opened;
    // The goal that Codex reports for this conversation.
    std::string goal;
    // The sessions that the harness can resume, and the state of the picker.
    std::vector<SavedSession> saved;
    std::string saved_title;
    bool listing{false};
    bool choosing{false};
    bool offered{false};
    // The user opened this conversation. Its status row stays until the user leaves the session.
    bool joined{false};
    // The last exchange of a restored conversation.
    std::string last_request, last_reply;
    bool request_open{false};
    bool reply_open{false};
    // A larger number is a later use.
    unsigned long last_use{0};
    std::deque<std::string> saved_entries;
    bool wake_pending{false};
    std::map<std::string, Stream> streams;
    struct Tool {
        std::string title, kind, path;
    };
    std::map<std::string, Tool> tools;
    std::chrono::steady_clock::time_point started;
    std::string action, detail, active_item, plan;
    std::string tokens, primary, secondary, cost;
    std::deque<Review> pending;
    struct Change {
        std::string summary, detail;
    };
    std::map<std::string, Change> changes;
    unsigned armed{0};
    unsigned long confirm_key{0};
    size_t confirm_choice{0};

    bool busy() const;
    // Report whether the server works on a request of the user.
    bool working() const;
    std::string stats(bool compact = false) const;
    Display snapshot() const;
    void activity(std::string_view id, std::string_view name, std::string_view description = {});
    void update_plan(const agent_json::Value& entries);
    void update_limits(const agent_json::Value& limits);
    void start_tool(const std::string& id, std::string_view action_name, std::string_view title);
    std::string tool_path(std::string_view path) const;
    void tool_result(const std::string& id, const agent_json::Value& result, std::string verb,
                     std::string_view title);
    void flush();
    void reject();
    void wake_editor();
    bool fail();
    bool send(const std::string& json);
    bool rpc(const std::string& method, const std::string& params);
    bool same_directory(const std::string& cwd) const;
    bool prompt();
    void accept();
    void finish_turn(const std::string& status);
    bool cancel_turn();
    // Follow a turn that the server started, such as the next step of a goal.
    void turn_started(const std::string& id);
    // Read the state of a new conversation. Then apply the selected settings.
    bool acp_opened(const agent_json::Value& result);
    void codex_opened(const agent_json::Value& result);

    // The session has a conversation. Send the first message, if there is one.
    bool ready();

    // Send the message, or run the command that it contains.
    bool dispatch();
    // Report whether the server can accept this message during a turn.
    bool allowed_during_turn(const std::string& text) const;
    // Report whether this text starts with a command that the harness or cjsh supplies.
    bool known_command(const std::string& name) const;
    // The server starts more turns while a goal is active.
    bool goal_active() const;
    void show_goal(const agent_json::Value& value);

    // Return the settings with their current values.
    std::vector<Option> settings() const;
    bool change_setting(const Option& option, const std::string& text);
    bool send_setting(const Option& option, const std::string& value);
    bool setting_response(const agent_json::Value& message);
    // Apply the selected settings to a new conversation, one at a time.
    bool apply();
    void read_settings();
    void replace_options(const agent_json::Value& list);
    std::string turn_overrides() const;
    // Record that the server accepted the changed settings.
    void apply_overrides();
    std::string input_items() const;

    // Ask Codex for its skills and models. The conversation does not wait for the answers.
    bool look_up(const std::string& method, const std::string& cursor = {});
    bool lookup_response(const std::string& method, const agent_json::Value& result);
    // Report whether the list of commands can still change soon.
    bool loading() const;

    // Forget the conversation and start a new one on the same server.
    bool renew();

    // Start a new conversation.
    bool open();
    std::string model_override() const;
    bool restore();

    // Ask for one page of the sessions in this directory.
    bool list(const std::string& cursor = {});

    // Read a page of sessions. Then ask for the next page, or let the user choose.
    bool listed(const agent_json::Value& result);

    // Show the end of the restored conversation.
    void recap();

    // ACP replays the conversation before it answers session/load. Keep the last exchange.
    void replay(std::string_view kind, const agent_json::Value& content);
    bool acp_response(const agent_json::Value& message);
    bool can_list();
    bool acp_event(const agent_json::Value& params);
    bool response(const agent_json::Value& message);
    bool answer(const Review& review, const std::string& result);
    bool requested(const agent_json::Value& message);
    bool patch(const std::string& id, const agent_json::Value& records,
               const agent_json::Value* completed = nullptr);
    void command_result(const std::string& id, const agent_json::Value& item);
    bool event(const std::string& method, const agent_json::Value& params);
    bool receive(std::string_view frame);
};
}  // namespace agent_session
#endif
