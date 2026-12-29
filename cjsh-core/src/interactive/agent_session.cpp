/*
  agent_session.cpp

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

#include "agent_session.h"

#include <sys/types.h>
#include <unistd.h>
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "agent_commands.h"
#include "agent_conversation.h"
#include "agent_history.h"
#include "agent_json.h"
#include "agent_review.h"
#include "agent_text.h"
#include "agent_transcript.h"
#include "agent_transport.h"
#include "cjshopt_command.h"
#include "isocline.h"
#include "keycodes.h"
#include "main_loop.h"
#include "prompt.h"
#include "shell.h"
#include "shell_env.h"
#include "status_line.h"

namespace agent_session {
namespace {
struct EndSession {
    void operator()(Session* session) const {
        if (session->owner == getpid()) {
            session->transport.stop();
            delete session;
        }
    }
};

// Only the main thread changes this list.
std::vector<std::unique_ptr<Session, EndSession>> sessions;
const Session* last_speaker{nullptr};
unsigned long uses{0};

// A subshell keeps the shell PID of its parent.
bool main_shell() {
    return shell == nullptr || shell->get_shell_pid() == getpid();
}

// A forked child must not use the sessions of its parent.
std::vector<Session*> running_sessions() {
    std::vector<Session*> result;
    for (const auto& session : sessions) {
        if (session->owner == getpid()) {
            result.push_back(session.get());
        }
    }
    return result;
}

Session* find(const std::string& name) {
    const auto active = running_sessions();
    const auto match = std::find_if(active.begin(), active.end(), [&](const Session* session) {
        return session->config.name == name;
    });
    return match == active.end() ? nullptr : *match;
}

// The caller holds the session lock.
void prepare(Session& session) {
    session.styled_output = status_line::animate_activity();
    session.highlight = config::syntax_highlighting_enabled;
    session.columns = ic_term_columns();
}

void mark_used(Session& session) {
    prepare(session);
    session.last_use = ++uses;
    session.started = std::chrono::steady_clock::now();
    session.wake_editor();
}

// The caller holds the session lock. The user opens this conversation or continues it.
void join(Session& session) {
    mark_used(session);
    session.joined = true;
}

Session* start(const Config& options) {
    std::unique_ptr<Session, EndSession> session(new Session(options));
    auto* target = session.get();
    if (target->directory.empty() || !agent_json::valid_utf8(target->directory) ||
        !target->transport.start(
            options.command, [target](std::string_view frame) { return target->receive(frame); })) {
        return nullptr;
    }
    sessions.push_back(std::move(session));
    return target;
}

bool initialize(Session& session) {
    return session.rpc(
        "initialize",
        session.acp
            ? R"({"protocolVersion":1,"clientCapabilities":{},"clientInfo":{"name":"cjsh","version":"1"}})"
            : R"({"clientInfo":{"name":"cjsh","title":"cjsh","version":"1"}})");
}

void close(const Session& session) {
    const auto match = std::find_if(sessions.begin(), sessions.end(),
                                    [&](const auto& item) { return item.get() == &session; });
    (*match)->transport.stop();
    for (const auto& entry : session.saved_entries) {
        record_agent_query(entry);
    }
    if (last_speaker == &session) {
        last_speaker = nullptr;
    }
    (void)sessions.erase(match);
}

bool cancel(Session& session) {
    std::lock_guard<std::mutex> guard(session.mutex);
    if (!session.working() || session.cancelling) {
        return false;
    }
    session.cancelling = true;
    session.wake_editor();
    session.armed = 0;
    while (!session.pending.empty()) {
        auto review = std::move(session.pending.front());
        session.pending.pop_front();
        if (!session.answer(review, review.cancel)) {
            return false;
        }
    }
    // During startup, the session keeps the message as a draft when the server answers.
    return session.turn.empty() || session.cancel_turn();
}

// Return the busy session that the user used last.
Session* interrupt_target() {
    Session* target = nullptr;
    for (auto* session : running_sessions()) {
        std::lock_guard<std::mutex> guard(session->mutex);
        if (session->working() && !session->cancelling &&
            (target == nullptr || session->last_use > target->last_use)) {
            target = session;
        }
    }
    return target;
}

std::string review_text(const Session& session, const Review& review) {
    std::string text = session.speaker() + " " + agent_text::escape(review.summary);
    std::string_view detail(review.detail);
    while (!detail.empty()) {
        const size_t end = std::min(detail.find('\n'), detail.size());
        const auto row = prompt::caret_notation(detail.substr(0, end), false);
        const char first = row.empty() ? ' ' : row.front();
        text += "\n    " + session.style(first == '+'   ? "cjsh-agent-success"
                                         : first == '-' ? "cjsh-agent-failure"
                                         : first == '@' ? "cjsh-agent-marker"
                                         : first == '"' ? "cjsh-agent-strong"
                                                        : "",
                                         row);
        detail.remove_prefix(std::min(end + 1, detail.size()));
    }
    return text + (review.detail.empty() ? "  " : "\n    ");
}

// Send the queued output of one session to the editor. The caller holds the session lock.
bool drain_lines(Session& session, bool several) {
    size_t bytes = 0;
    if (several && last_speaker != &session && !session.lines.empty() &&
        session.lines.front().rfind(session.speaker(), 0) != 0 &&
        !ic_queue_styled_notification(session.speaker().c_str())) {
        return false;
    }
    while (!session.lines.empty() && bytes < 32768) {
        const auto& line = session.lines.front();
        if (!ic_queue_styled_notification(line.c_str())) {
            return false;
        }
        last_speaker = &session;
        session.queued -= line.size();
        bytes += line.size();
        session.lines.pop_front();
    }
    for (auto& review : session.pending) {
        if (review.announced) {
            continue;
        }
        if (bytes >= 32768) {
            ic_notify_readline();
            break;
        }
        const auto message = review_text(session, review) + "Press " +
                             agent_text::escape(session.review_key) + " to review.";
        review.announced = ic_queue_styled_notification(message.c_str());
        bytes += message.size();
        last_speaker = &session;
    }
    return true;
}

// Open the picker now if the user is not typing.
void offer_choice(Session& session) {
    if ((!session.choosing && session.asking.empty()) || session.offered) {
        return;
    }
    session.offered = true;
    ic_keycode_t key = IC_KEY_NONE;
    const char* input = ic_get_buffer();
    if (input == nullptr || *input != '\0' ||
        !ic_parse_key_spec(session.review_key.c_str(), &key) || has_custom_keybinding(key) ||
        !ic_push_key_event(key)) {
        session.notice(
            "Press " + session.review_key + " to choose " +
            (session.choosing ? "a saved session." : "a value for /" + session.asking + "."));
    }
}

void answer_review(Session& session) {
    std::unique_lock<std::mutex> guard(session.mutex);
    const auto review = session.pending.front();
    const bool confirm = session.armed == review.serial && ic_key_serial() == session.confirm_key;
    session.armed = 0;
    guard.unlock();
    const size_t choice = confirm ? session.confirm_choice : review.select();
    if (choice == 0 || choice > review.choices.size()) {
        return;
    }
    guard.lock();
    if (session.pending.empty() || session.pending.front().serial != review.serial) {
        (void)ic_queue_notification("This request is no longer pending.");
        return;
    }
    const auto& selected = review.choices[choice - 1];
    if (selected.grant && !confirm) {
        const auto text =
            review_text(session, review) + "Press " +
            agent_text::escape(session.review_key + " again to confirm " + selected.label + ".");
        if (ic_queue_styled_notification(text.c_str())) {
            session.armed = review.serial;
            session.confirm_key = ic_key_serial() + 1;
            session.confirm_choice = choice;
        }
        return;
    }
    if (session.answer(review, selected.result)) {
        session.pending.pop_front();
    }
    ic_notify_readline();
}

std::string describe_choice(const Option& option, const OptionValue& choice) {
    if (choice.value != option.current) {
        return choice.description;
    }
    return choice.description.empty() ? "current" : "current · " + choice.description;
}

void choose_value(Session& session) {
    std::unique_lock<std::mutex> guard(session.mutex);
    const auto name = std::exchange(session.asking, {});
    const auto settings = session.settings();
    guard.unlock();
    const auto* option = find_option(settings, name);
    if (option == nullptr || option->choices.empty()) {
        (void)ic_queue_notification("The harness no longer offers these values.");
        return;
    }
    std::vector<ic_menu_item_t> items;
    std::vector<std::string> details;
    items.reserve(option->choices.size());
    details.reserve(option->choices.size());
    for (const auto& choice : option->choices) {
        details.push_back(describe_choice(*option, choice));
        items.push_back({choice.value.c_str(), details.back().c_str(), nullptr});
    }
    size_t selected = 0;
    if (!ic_show_menu((name + ": ").c_str(), items.data(), items.size(), &selected) ||
        selected >= option->choices.size() || option->choices[selected].value == option->current) {
        return;
    }
    guard.lock();
    if (session.failed || !session.request.empty() || !session.query.empty()) {
        (void)ic_queue_notification("Agent busy. cjsh did not change the setting.");
        return;
    }
    const auto started = session.started;
    join(session);
    if (!session.turn.empty()) {
        session.started = started;
    }
    (void)session.send_setting(*option, option->choices[selected].value);
}

void choose_session(Session& session) {
    std::unique_lock<std::mutex> guard(session.mutex);
    session.choosing = false;
    auto saved = std::exchange(session.saved, {});
    const auto current = session.thread;
    guard.unlock();
    const auto selected = choose(std::move(saved), current);
    if (!selected || selected->id == current) {
        return;
    }
    guard.lock();
    if (!session.failed && current.empty()) {
        session.resume_id = selected->id;
        session.saved_title = selected->title;
        join(session);
        (void)session.restore();
        return;
    }
    guard.unlock();
    // One server process keeps one conversation, so start another process for this one.
    Config options = session.config;
    const auto error = resume(options, selected->id);
    if (!error.empty()) {
        (void)ic_queue_notification(error.c_str());
    }
}

bool refuse(const std::string& text) {
    (void)ic_queue_notification(text.c_str());
    return false;
}

// A server that starts can queue one message.
bool opening(const Session& session) {
    return session.warming && session.query.empty() && !session.cancelling;
}

void show_status(Session* session, const std::string& name) {
    if (session == nullptr) {
        (void)ic_queue_notification("The session does not run. Your next message starts it.");
        return;
    }
    const auto summary = status(name);
    std::lock_guard<std::mutex> guard(session->mutex);
    prepare(*session);
    const auto detail = [&](const std::string& text) {
        if (!text.empty()) {
            session->put(std::string(margin, ' ') + session->style("cjsh-agent-dim", text));
        }
    };
    session->notice(summary.substr(0, summary.find("  ID ")));
    detail(session->stats());
    std::string next;
    for (const auto& option : session->settings()) {
        const auto text = option.name + " " + prompt::caret_notation(option.current, false);
        if (session->overrides.count(option.name) != 0) {
            next += (next.empty() ? "Next message: " : " · ") + text;
        } else if (option.name != "model" && option.name != "effort" && option.name != "mode" &&
                   !option.current.empty()) {
            detail("/" + text);
        }
    }
    detail(next);
    detail(session->goal);
    detail(session->thread.empty() ? "" : "ID " + prompt::caret_notation(session->thread, false));
    session->wake_editor();
}

// Use the running server again if it can serve the current directory.
bool start_conversation(const Config& configured, const std::string& entry) {
    Config options = configured;
    options.resume_id.clear();
    const auto* previous = find(options.name);
    std::map<std::string, std::string> selected;
    if (auto* session = find(options.name)) {
        std::lock_guard<std::mutex> guard(session->mutex);
        if (session->working()) {
            return refuse("Interrupt or finish the current turn before you start a conversation.");
        }
        if (!session->draft.empty()) {
            return refuse("Press " + session->review_key +
                          " to recover your unsent message first.");
        }
        selected = session->selected;
        // The server continues an active goal, so a new conversation needs another process.
        if (!session->failed && !session->goal_active() &&
            session->directory == working_directory()) {
            join(*session);
            session->saved_entries.push_back(entry);
            if (session->busy()) {
                // The conversation that opens now has no message.
                session->renewed = true;
                return true;
            }
            return session->renew();
        }
    }
    auto* session = main_shell() ? start(options) : nullptr;
    if (session == nullptr) {
        return refuse("cjsh could not start the agent. Check the session command.");
    }
    if (previous != nullptr) {
        close(*previous);
    }
    std::lock_guard<std::mutex> guard(session->mutex);
    join(*session);
    session->selected = std::move(selected);
    session->saved_entries.push_back(entry);
    session->warming = true;
    session->renewed = true;
    return initialize(*session);
}

// Run a command that cjsh supplies. Return nothing if the server must receive the text.
std::optional<bool> run_builtin(Config& options, const std::string& query,
                                const std::string& entry) {
    const auto command = parse_request(query);
    if (!command || !is_builtin(command->name)) {
        return std::nullopt;
    }
    auto* session = find(options.name);
    const auto& name = command->name;
    if (name == "new" || name == "clear") {
        return start_conversation(options, entry);
    }
    if (name == "resume") {
        const auto error = resume(options, command->argument);
        if (!error.empty()) {
            return refuse(error);
        }
    } else if (name == "status") {
        show_status(session, options.name);
    } else {
        if (session == nullptr) {
            return refuse("The session does not run.");
        }
        stop(options.name);
        (void)ic_queue_notification(("[" + options.name + "] Session ended.").c_str());
    }
    record_agent_query(entry);
    return true;
}

std::vector<Completion> completions(const std::vector<Command>& commands) {
    std::vector<Completion> result;
    result.reserve(commands.size());
    for (const auto& command : commands) {
        result.push_back({command.name, command.description});
    }
    return result;
}

// Return the settings of a session. Codex has the same settings before its server starts.
std::vector<Option> settings_of(const Config& options) {
    if (auto* session = find(options.name)) {
        std::lock_guard<std::mutex> guard(session->mutex);
        return session->settings();
    }
    return options.protocol == "acp" ? std::vector<Option>() : Session(options).settings();
}

}  // namespace

bool running(const std::string& name) {
    return name.empty() ? !running_sessions().empty() : find(name) != nullptr;
}

bool busy() {
    const auto active = running_sessions();
    return std::any_of(active.begin(), active.end(), [](Session* session) {
        std::lock_guard<std::mutex> guard(session->mutex);
        return session->working();
    });
}

bool owns_child(pid_t pid) {
    const auto active = running_sessions();
    return std::any_of(active.begin(), active.end(),
                       [&](const Session* session) { return session->transport.owns(pid); });
}

void check_child_exit() {
    for (const auto* session : running_sessions()) {
        session->transport.terminate_group();
    }
}

bool submit(Config& options, const std::string& query, const std::string& entry) {
    if (query.size() > max_frame / 2 || !agent_json::valid_utf8(query)) {
        (void)ic_queue_notification(
            "cjsh cannot send this message. Check its size and UTF-8 encoding.");
        return false;
    }
    if (const auto done = run_builtin(options, query, entry)) {
        return *done;
    }
    auto* session = find(options.name);
    if (session != nullptr) {
        std::unique_lock<std::mutex> guard(session->mutex);
        // A server that failed before its first message has nothing to recover.
        if (session->failed && session->thread.empty() && session->draft.empty()) {
            guard.unlock();
            close(*session);
            session = nullptr;
        }
    }
    const bool fresh = session == nullptr;
    if (fresh) {
        session = main_shell() ? start(options) : nullptr;
        if (session == nullptr) {
            (void)ic_queue_notification(
                "cjsh could not start the agent. Check the session command.");
            return false;
        }
    }
    std::lock_guard<std::mutex> guard(session->mutex);
    if (session->failed || !session->draft.empty()) {
        (void)ic_queue_notification("Review the unsent message or stop this session.");
        return false;
    }
    if (opening(*session)) {
        join(*session);
        session->warming = false;
        session->query = query;
        session->entry = entry;
        return true;
    }
    if (!session->request.empty() || !session->query.empty() || session->cancelling ||
        session->saved_entries.size() >= 16 ||
        (!session->turn.empty() && !session->allowed_during_turn(query))) {
        return refuse("Agent busy. cjsh kept your draft.");
    }
    if (const auto command = parse_request(query);
        command && !session->acp && !session->thread.empty() && session->lookups.empty() &&
        !session->known_command(command->name) && !names_file(command->name)) {
        return refuse("Unknown command /" + command->name +
                      ". Press Tab after / to see the commands.");
    }
    const auto started = session->started;
    join(*session);
    if (!session->turn.empty()) {
        session->started = started;
    }
    // The next reply can follow a message to another session, so it needs a name again.
    last_speaker = nullptr;
    session->choosing = false;
    session->asking.clear();
    session->query = query;
    session->entry = entry;
    if (fresh) {
        session->resume_id.swap(options.resume_id);
        return initialize(*session);
    }
    return session->thread.empty() ? session->open() : session->dispatch();
}

std::string resume(Config& options, const std::string& id) {
    if (!main_shell()) {
        return "Resume a session from the interactive shell.";
    }
    options.resume_id.clear();
    const auto* previous = find(options.name);
    if (auto* session = find(options.name)) {
        std::lock_guard<std::mutex> guard(session->mutex);
        if (session->working()) {
            return "Interrupt or finish the current turn before you resume a session.";
        }
        if (!session->draft.empty()) {
            return "Press " + session->review_key + " to recover your unsent message first.";
        }
        if (!session->failed && session->directory != working_directory()) {
            return "The session uses another directory. Stop it before you resume a session.";
        }
        if (!session->failed && id.empty() && !session->warming) {
            join(*session);
            session->saved.clear();
            session->last_cursor.clear();
            session->choosing = false;
            session->asking.clear();
            session->listing = true;
            (void)(session->can_list() && session->list());
            return {};
        }
    }
    auto* session = start(options);
    if (session == nullptr) {
        return "cjsh could not start the agent. Check the session command.";
    }
    if (previous != nullptr) {
        close(*previous);
    }
    std::lock_guard<std::mutex> guard(session->mutex);
    join(*session);
    session->resume_id = id;
    session->listing = id.empty();
    (void)initialize(*session);
    return {};
}

void drain() {
    std::vector<std::string> entries;
    const auto active = running_sessions();
    for (auto* session : active) {
        bool failed;
        {
            std::lock_guard<std::mutex> guard(session->mutex);
            prepare(*session);
            session->wake_pending = false;
            failed = session->failed;
            const std::string cwd = working_directory();
            if (cwd != session->previous_directory) {
                session->previous_directory = cwd;
                if (cwd != session->directory) {
                    session->notice("Session directory: " + session->directory);
                }
            }
            offer_choice(*session);
            if (drain_lines(*session, active.size() > 1)) {
                for (auto& entry : session->saved_entries) {
                    entries.push_back(std::move(entry));
                }
                session->saved_entries.clear();
            }
            if (session->lines.empty()) {
                session->omitted = false;
            } else {
                ic_notify_readline();
            }
        }
        if (failed) {
            session->transport.stop();
        }
    }
    for (const auto& entry : entries) {
        record_agent_query(entry);
    }
}

std::vector<Display> displays() {
    std::vector<Display> rows;
    const auto active = running_sessions();
    const auto* target = interrupt_target();
    for (auto* session : active) {
        std::lock_guard<std::mutex> guard(session->mutex);
        auto row = session->snapshot();
        row.interruptible = session == target;
        if (active.size() == 1) {
            row.name.clear();
        }
        rows.push_back(std::move(row));
    }
    return rows;
}

void review(const std::vector<std::string>& names) {
    Session* confirmed = nullptr;
    Session* drafted = nullptr;
    Session* choosing = nullptr;
    Session* waiting = nullptr;
    unsigned oldest = 0;
    for (const auto& name : names) {
        auto* session = find(name);
        if (session == nullptr) {
            continue;
        }
        std::lock_guard<std::mutex> guard(session->mutex);
        if (session->choosing || !session->asking.empty()) {
            choosing = session;
        }
        if (!session->draft.empty() &&
            (drafted == nullptr || session->last_use > drafted->last_use)) {
            drafted = session;
        }
        if (session->pending.empty()) {
            continue;
        }
        const unsigned serial = session->pending.front().serial;
        if (session->armed == serial && ic_key_serial() == session->confirm_key) {
            confirmed = session;
        }
        if (waiting == nullptr || serial < oldest) {
            waiting = session;
            oldest = serial;
        }
    }
    if (confirmed != nullptr) {
        answer_review(*confirmed);
        return;
    }
    const char* input = ic_get_buffer();
    if (drafted != nullptr && input != nullptr && *input == '\0') {
        std::unique_lock<std::mutex> guard(drafted->mutex);
        const auto draft = drafted->draft;
        guard.unlock();
        // The editor can read the session state while it draws the draft.
        if (ic_set_buffer(draft.c_str()) && ic_set_cursor_pos(draft.size())) {
            guard.lock();
            drafted->draft.clear();
            return;
        }
    }
    if (choosing != nullptr) {
        std::unique_lock<std::mutex> guard(choosing->mutex);
        const bool saved = choosing->choosing;
        guard.unlock();
        if (saved) {
            choose_session(*choosing);
        } else {
            choose_value(*choosing);
        }
    } else if (waiting != nullptr) {
        answer_review(*waiting);
    } else {
        (void)ic_queue_notification("No request awaits review.");
    }
}

bool interrupt(const std::string& name) {
    bool sent = false;
    for (auto* session : running_sessions()) {
        if (name.empty() || session->config.name == name) {
            sent = cancel(*session) || sent;
        }
    }
    return sent;
}

bool interrupt_recent() {
    if (auto* target = interrupt_target()) {
        return cancel(*target);
    }
    if (busy()) {
        (void)ic_queue_notification(
            "The harness has not confirmed the interrupt. Use 'cjshopt agent-mode stop' to end the "
            "session.");
    }
    return false;
}

void stop(const std::string& name) {
    for (const auto* session : running_sessions()) {
        if (name.empty() || session->config.name == name) {
            close(*session);
        }
    }
}

std::string recent(const std::vector<std::string>& names) {
    const Session* target = nullptr;
    for (const auto& name : names) {
        const auto* session = find(name);
        if (session != nullptr && (target == nullptr || session->last_use > target->last_use)) {
            target = session;
        }
    }
    return target == nullptr ? "" : target->config.name;
}

std::string status(const std::string& name) {
    auto* target = find(name);
    if (target == nullptr) {
        return "stopped";
    }
    auto& session = *target;
    std::lock_guard<std::mutex> guard(session.mutex);
    std::string state = session.failed             ? "disconnected"
                        : session.cancelling       ? "interrupting"
                        : !session.turn.empty()    ? "running"
                        : !session.request.empty() ? "starting"
                                                   : "idle";
    const auto stats = session.stats();
    std::string names;
    for (const auto& command : session.commands) {
        // Codex skills are not commands of the server.
        if (session.acp && names.size() + command.name.size() < 2048) {
            names += " /" + command.name;
        }
    }
    return state + " in " + prompt::caret_notation(session.directory, false) + "  ID " +
           prompt::caret_notation(session.thread, false) + "  Pending " +
           std::to_string(session.pending.size()) + (stats.empty() ? "" : "  " + stats) + names;
}

std::vector<Completion> command_names(const Config& options) {
    std::vector<Completion> result;
    for (const auto& command : builtin_commands()) {
        result.push_back({command.name, command.description});
    }
    const auto add = [&](Completion item) {
        if (std::none_of(result.begin(), result.end(),
                         [&](const auto& known) { return known.text == item.text; })) {
            result.push_back(std::move(item));
        }
    };
    for (const auto& option : settings_of(options)) {
        add({option.name, "Change this setting" +
                              (option.current.empty()
                                   ? ""
                                   : ". Now: " + prompt::caret_notation(option.current, false))});
    }
    if (auto* session = find(options.name)) {
        std::lock_guard<std::mutex> guard(session->mutex);
        for (auto& item : completions(session->commands)) {
            add(std::move(item));
        }
    }
    return result;
}

std::vector<Completion> skill_names(const Config& options) {
    auto* session = find(options.name);
    if (session == nullptr || session->acp) {
        return {};
    }
    std::lock_guard<std::mutex> guard(session->mutex);
    return completions(session->commands);
}

std::vector<Completion> command_values(const Config& options, const std::string& name) {
    std::vector<Completion> result;
    const auto settings = settings_of(options);
    if (const auto* option = find_option(settings, name)) {
        for (const auto& choice : option->choices) {
            result.push_back({choice.value, describe_choice(*option, choice)});
        }
    }
    return result;
}

bool known_command(const Config& options, const std::string& name) {
    if (auto* session = find(options.name)) {
        std::lock_guard<std::mutex> guard(session->mutex);
        return session->known_command(name);
    }
    return is_builtin(name) || find_option(settings_of(options), name) != nullptr;
}

bool load_commands(Config& options) {
    auto* session = find(options.name);
    const bool fresh = session == nullptr;
    if (fresh) {
        session = main_shell() ? start(options) : nullptr;
        if (session == nullptr) {
            return false;
        }
    }
    std::lock_guard<std::mutex> guard(session->mutex);
    if (fresh) {
        mark_used(*session);
        session->warming = true;
        session->resume_id.swap(options.resume_id);
        return initialize(*session);
    }
    if (!session->failed && session->thread.empty() && session->request.empty() &&
        !session->choosing) {
        mark_used(*session);
        session->warming = true;
        return session->open();
    }
    return session->loading();
}

bool loading_commands(const std::string& name) {
    auto* session = find(name);
    if (session == nullptr) {
        return false;
    }
    std::lock_guard<std::mutex> guard(session->mutex);
    return session->loading();
}

}  // namespace agent_session
