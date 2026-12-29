/*
  agent_conversation.cpp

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

#include "agent_conversation.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <iomanip>
#include <ios>
#include <locale>
#include <mutex>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#include "agent_commands.h"
#include "agent_history.h"
#include "agent_json.h"
#include "agent_review.h"
#include "agent_session.h"
#include "agent_text.h"
#include "agent_transcript.h"
#include "isocline.h"
#include "numeric_utils.h"
#include "prompt.h"

namespace agent_session {
namespace {
using agent_json::quote;
using agent_json::Value;

std::atomic<unsigned> review_serial{0};

std::string request_key(const Value& id) {
    return id.is('"') ? quote(id.text) : std::string(id.raw);
}

// A status label must fit on a short line and end between UTF-8 characters.
std::string brief(std::string_view text) {
    if (text.size() <= 120) {
        return Stream{}.clean(text);
    }
    size_t end = 117;
    while ((text[end] & 0xc0) == 0x80) {
        --end;
    }
    return Stream{}.clean(text.substr(0, end)) + "...";
}

std::string tool_text(std::string_view title) {
    auto name = brief(title);
    // Keep script bodies out of the activity row and the transcript.
    if (const auto end = name.find('\n'); end != std::string::npos) {
        const bool more = name.find_first_not_of(" \t\n", end) != std::string::npos;
        name.resize(end);
        if (more) {
            name += " ...";
        }
    }
    std::replace(name.begin(), name.end(), '\t', ' ');
    return name;
}

std::string count_text(const Value& value) {
    const auto raw = value.raw;
    return raw.size() <= 20 && raw.find_first_not_of("0123456789") == std::string_view::npos
               ? std::string(raw)
               : "";
}

std::string quota_window(const Value& window) {
    long used;
    if (!numeric_utils::parse_long_strict(window["usedPercent"].raw, used) || used < 0 ||
        used > 100) {
        return {};
    }
    std::string duration;
    long minutes;
    if (numeric_utils::parse_long_strict(window["windowDurationMins"].raw, minutes) &&
        minutes > 0) {
        duration = minutes % 1440 == 0 ? std::to_string(minutes / 1440) + "d "
                   : minutes % 60 == 0 ? std::to_string(minutes / 60) + "h "
                                       : std::to_string(minutes) + "m ";
    }
    return duration + std::to_string(100 - used) + "%";
}

// A server can send a binary fraction such as 0.008579449999999999.
std::string cost_text(const Value& cost) {
    std::istringstream input{std::string(cost["amount"].raw)};
    input.imbue(std::locale::classic());
    double amount = -1;
    const auto& currency = cost["currency"].text;
    if (currency.empty() || currency.size() > 20 || !(input >> amount) || amount < 0 ||
        amount > 1e9) {
        return {};
    }
    std::ostringstream result;
    result.imbue(std::locale::classic());
    result << std::fixed << std::setprecision(4) << amount << ' ' << brief(currency);
    return result.str();
}

}  // namespace

std::string working_directory() {
    std::error_code error;
    auto path = std::filesystem::current_path(error);
    return error ? std::string() : path.string();
}

bool Session::busy() const {
    return !failed && (!turn.empty() || !request.empty() || !query.empty());
}

std::string Session::stats(bool compact) const {
    std::string result;
    auto add = [&](const std::string& field) {
        if (!result.empty()) {
            result += " · ";
        }
        result += field;
    };
    // The settings are not certain until the conversation opens.
    if (!thread.empty() && !applying) {
        for (const auto& [name, value] :
             {std::pair("Model ", brief(model)), {"Effort ", effort}, {"Mode ", mode}}) {
            if (!value.empty()) {
                add((compact ? "" : name) + value);
            }
        }
    }
    if (!tokens.empty()) {
        if (acp) {
            add(compact ? tokens + " ctx" : "Context " + tokens + " tokens");
        } else {
            add(compact ? tokens + " tok" : "Tokens " + tokens);
        }
    }
    if (!primary.empty() || !secondary.empty()) {
        std::string limits = primary;
        if (!primary.empty() && !secondary.empty()) {
            limits += compact ? ", " : " left, ";
        }
        add((compact ? "" : "Quota ") + limits + secondary + " left");
    }
    if (!cost.empty()) {
        add((compact ? "" : "Cost ") + cost);
    }
    return prompt::caret_notation(result, false);
}

Display Session::snapshot() const {
    if (failed) {
        return {};
    }
    Display display;
    display.name = config.name;
    display.started = started;
    display.stats = stats();
    display.compact_stats = stats(true);
    if (!busy()) {
        if (!joined || thread.empty()) {
            return {};
        }
        if (display.stats.empty()) {
            display.stats = display.compact_stats = "Idle";
        }
        display.leave = config.prefix + (config.prefix.back() == ' ' ? "" : " ") + "/quit to leave";
        return display;
    }
    if (cancelling) {
        display.action = "Interrupting";
    } else if (!pending.empty()) {
        display.action = "Review";
        display.detail = review_key + " (" + std::to_string(pending.size()) + " pending)";
    } else if (turn.empty()) {
        display.action = !resume_id.empty() && thread.empty() ? "Resuming"
                         : listing                            ? "Listing sessions"
                         : !thread.empty() && !applying && request != "turn/start" ? "Working"
                                                                                   : "Starting";
    } else if (!action.empty()) {
        display.action = action;
        display.detail = preview.empty() ? detail : preview;
    } else if (!plan.empty()) {
        display.action = "Following plan";
        display.detail = plan;
    } else {
        display.action = "Thinking";
    }
    return display;
}

void Session::activity(std::string_view id, std::string_view name, std::string_view description) {
    active_item = id;
    action = name;
    detail = brief(description);
    preview.clear();
}

void Session::update_plan(const Value& entries) {
    plan.clear();
    for (const auto& step : entries.items) {
        if (step["status"].text == (acp ? "in_progress" : "inProgress")) {
            plan = brief(step[acp ? "content" : "step"].text);
            break;
        }
    }
}

void Session::update_limits(const Value& limits) {
    const auto& bucket = limits["limitId"].text;
    if (!bucket.empty() && bucket != "codex") {
        return;
    }
    limits_id.clear();
    primary = quota_window(limits["primary"]);
    secondary = quota_window(limits["secondary"]);
}

void Session::start_tool(const std::string& id, std::string_view action_name,
                         std::string_view title) {
    if (title.empty() && active_item == id) {
        return;
    }
    activity(id, action_name, tool_text(title));
    // A later update can omit the title, even when several tools run together.
    if (!detail.empty() && (tools.size() < 64 || tools.count(id))) {
        tools[id].title = detail;
    }
}

std::string Session::tool_path(std::string_view path) const {
    if (path.size() > directory.size() && path[directory.size()] == '/' &&
        path.substr(0, directory.size()) == directory) {
        path.remove_prefix(directory.size() + 1);
    }
    return brief(path);
}

void Session::tool_result(const std::string& id, const Value& result, std::string verb,
                          std::string_view title) {
    auto saved = tools.extract(id);
    if (!saved.empty()) {
        const auto& tool = saved.mapped();
        if (title.empty()) {
            title = tool.title;
        }
        if (verb.empty() && !tool.path.empty()) {
            if (tool.kind == "read") {
                verb = "Read";
            } else if (tool.kind == "edit") {
                verb = "Edited";
            } else if (tool.kind == "delete") {
                verb = "Deleted";
            }
            if (!verb.empty()) {
                title = tool.path;
            }
        }
    }
    const auto& status = result["status"].text;
    if (status == "declined") {
        verb = "Declined";
    } else if (status == "interrupted") {
        verb = "Interrupted";
    } else if (status == "failed" || result["success"].raw == "false") {
        verb = "Failed";
    }
    auto name = prompt::caret_notation(tool_text(title), false);
    if (name.empty()) {
        name = "tool";
    }
    long code = 0;
    const bool failure =
        (numeric_utils::parse_long_strict(result["exitCode"].raw, code) && code != 0) ||
        verb == "Failed" || verb == "Declined" || verb == "Interrupted";
    if (!room(name.size())) {
        return;
    }
    put("  " + style(failure ? "cjsh-agent-failure" : "cjsh-agent-success", "•") + " " +
        (verb.empty() ? "" : style("cjsh-agent-strong", verb) + " ") + agent_text::escape(name) +
        (code == 0 ? "" : style("cjsh-agent-failure", " (exit " + std::to_string(code) + ")")));
}

void Session::flush() {
    for (auto& [id, stream] : streams) {
        finish(stream);
    }
    streams.clear();
    tools.clear();
    activity({}, {});
    plan.clear();
    changes.clear();
    pending.clear();
    armed = 0;
}

void Session::reject() {
    if (!entry.empty()) {
        draft = std::move(entry);
        entry.clear();
        notice("Press " + review_key + " on an empty prompt to recover your draft.");
    }
    query.clear();
    request.clear();
    request_id.clear();
    held = false;
    warming = false;
    if (turn.empty()) {
        cancelling = false;
    }
}

void Session::wake_editor() {
    if (!wake_pending) {
        wake_pending = true;
        ic_notify_readline();
    }
}

bool Session::fail() {
    failed = true;
    flush();
    reject();
    notice("Session lost. Check any changes before you start another session.");
    wake_editor();
    return false;
}

bool Session::send(const std::string& json) {
    return transport.send(acp ? "{\"jsonrpc\":\"2.0\"," + json.substr(1) : json) || fail();
}

bool Session::rpc(const std::string& method, const std::string& params) {
    request = method;
    request_id = std::to_string(++sequence);
    return send("{\"id\":" + request_id + ",\"method\":" + quote(method) + ",\"params\":" + params +
                "}");
}

bool Session::same_directory(const std::string& cwd) const {
    std::error_code error;
    return !cwd.empty() && cwd.front() == '/' && cwd.find('\0') == std::string::npos &&
           std::filesystem::equivalent(cwd, directory, error);
}

bool Session::prompt() {
    if (acp) {
        if (!rpc("session/prompt", "{\"sessionId\":" + quote(thread) +
                                       ",\"prompt\":[{\"type\":\"text\",\"text\":" + quote(query) +
                                       "}]}")) {
            return false;
        }
        if (turn.empty()) {
            turn = request_id;
        }
        return true;
    }
    std::string params = "{\"threadId\":" + quote(thread) + ",\"input\":[" + input_items() + "]";
    if (turn.empty()) {
        params += turn_overrides();
    } else {
        params += ",\"expectedTurnId\":" + quote(turn);
    }
    return rpc(turn.empty() ? "turn/start" : "turn/steer", params + "}");
}

void Session::accept() {
    if (!entry.empty()) {
        saved_entries.push_back(std::move(entry));
        entry.clear();
    }
    query.clear();
    request.clear();
    request_id.clear();
    if (turn.empty()) {
        cancelling = false;
    }
}

void Session::finish_turn(const std::string& status) {
    flush();
    if (status != "completed") {
        notice(status == "interrupted" ? "Turn interrupted." : "Turn failed.");
    }
    // The status row shows only the latest usage, so print the usage of each turn below its reply.
    const auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::steady_clock::now() - started);
    const auto usage = stats();
    put(std::string(margin, ' ') +
        style("cjsh-agent-dim", usage + (usage.empty() ? "" : " · ") +
                                    duration_text(static_cast<long>(elapsed.count()))));
    turn.clear();
    cancelling = false;
    interrupt_id.clear();
}

void Session::turn_started(const std::string& id) {
    if (turn.empty() && request != "turn/start" && id.size() <= 256) {
        turn = id;
        started = std::chrono::steady_clock::now();
    }
}

bool Session::cancel_turn() {
    if (acp) {
        return send("{\"method\":\"session/cancel\",\"params\":{\"sessionId\":" + quote(thread) +
                    "}}");
    }
    interrupt_id = std::to_string(++sequence);
    return send("{\"id\":" + interrupt_id +
                ",\"method\":\"turn/interrupt\",\"params\":{\"threadId\":" + quote(thread) +
                ",\"turnId\":" + quote(turn) + "}}");
}

bool Session::ready() {
    request.clear();
    request_id.clear();
    warming = false;
    if (std::exchange(renewed, false)) {
        notice("Started a new conversation.");
    }
    if (cancelling) {
        reject();
        return true;
    }
    return query.empty() || dispatch();
}

bool Session::open() {
    const auto context = "{\"cwd\":" + quote(directory);
    if (acp) {
        return rpc("session/new", context + ",\"mcpServers\":[]}");
    }
    return rpc("thread/start", context + model_override() + "}");
}

std::string Session::model_override() const {
    return model.empty() ? "" : ",\"model\":" + quote(model);
}

bool Session::restore() {
    if (acp) {
        return rpc(restore_method, "{\"cwd\":" + quote(directory) + ",\"sessionId\":" +
                                       quote(resume_id) + ",\"mcpServers\":[]}");
    }
    return rpc("thread/read", "{\"threadId\":" + quote(resume_id) + ",\"includeTurns\":false}");
}

bool Session::list(const std::string& cursor) {
    const auto page = cursor.empty() ? "" : ",\"cursor\":" + quote(cursor);
    if (acp) {
        return rpc("session/list", "{\"cwd\":" + quote(directory) + page + "}");
    }
    return rpc(
        "thread/list",
        "{\"cwd\":" + quote(directory) +
            R"(,"limit":100,"sortKey":"recency_at","sourceKinds":["cli","vscode","exec","appServer"])" +
            page + "}");
}

bool Session::listed(const Value& result) {
    for (const auto& item : result[acp ? "sessions" : "data"].items) {
        auto session = acp ? acp_saved(item) : codex_saved(item);
        const auto& cwd = item["cwd"].text;
        if (!session.id.empty() && session.id.size() <= 256 && same_directory(cwd) &&
            saved.size() < max_saved) {
            saved.push_back(std::move(session));
        }
    }
    const auto& cursor = result["nextCursor"].text;
    if (!cancelling && saved.size() < max_saved && !cursor.empty() && cursor.size() <= 1024 &&
        cursor != last_cursor) {
        last_cursor = cursor;
        return list(cursor);
    }
    listing = false;
    if (cancelling) {
        saved.clear();
        return ready();
    }
    choosing = !saved.empty();
    offered = false;
    if (saved.empty()) {
        notice("The harness has no saved session in this directory.");
    }
    return ready();
}

void Session::recap() {
    notice(saved_title.empty() ? "Resumed the saved session." : "Resumed: " + saved_title);
    const auto text = label_text(Stream{}.clean(last_request), text_columns() - 2);
    if (!text.empty()) {
        put(std::string(margin, ' ') + style("cjsh-agent-dim", "> " + text));
    }
    if (!last_reply.empty()) {
        Stream stream;
        stream.prefix.assign(margin, ' ');
        append(stream, last_reply);
        finish(stream);
    }
    last_request.clear();
    last_reply.clear();
}

void Session::replay(std::string_view kind, const Value& content) {
    const bool user = kind == "user_message_chunk";
    const bool agent = kind == "agent_message_chunk";
    if (user && !request_open) {
        last_request.clear();
        last_reply.clear();
    }
    if (agent && !reply_open) {
        last_reply.clear();
    }
    request_open = user;
    reply_open = agent;
    auto& text = user ? last_request : last_reply;
    if ((user || agent) && content["type"].text == "text" && text.size() < max_transcript) {
        text += content["text"].text;
    }
}

bool Session::acp_response(const Value& message) {
    const auto id = message["id"].raw;
    const auto& result = message["result"];
    if (id == turn && !turn.empty()) {
        // Either outstanding ACP prompt can finish first during steering.
        if (request == "session/prompt" && request_id != turn) {
            turn = request_id;
            return true;
        }
        if (request_id == turn) {
            if (result.is('{')) {
                accept();
            } else {
                reject();
            }
        }
        const auto& reason = result["stopReason"].text;
        if (message["error"]["code"].raw == "-32000") {
            line("Sign in to the harness before you send a prompt.");
        }
        if (reason != "end_turn" && reason != "cancelled" && !reason.empty()) {
            line("Stop reason " + reason);
        }
        finish_turn(reason == "end_turn"    ? "completed"
                    : reason == "cancelled" ? "interrupted"
                                            : "failed");
        return true;
    }
    if (id != request_id) {
        return true;
    }
    if (request == "session/prompt") {
        if (result.is('{')) {
            accept();
        } else {
            reject();
            notice("The harness rejected the steering message.");
        }
        return true;
    }
    if (request.rfind("session/set_", 0) == 0) {
        return setting_response(message);
    }
    if (!result.is('{')) {
        if (message["error"]["code"].raw == "-32000") {
            notice("Sign in to the harness before you start a session.");
        }
        if (listing && request == "session/list") {
            listing = false;
            notice("The harness cannot list saved sessions.");
            return ready();
        }
        return fail();
    }
    if (request == "initialize") {
        if (result["protocolVersion"].raw != "1") {
            return fail();
        }
        const auto& capabilities = result["agentCapabilities"];
        const auto& sessions = capabilities["sessionCapabilities"];
        // Only session/load returns the earlier messages.
        if (sessions["list"].is('{')) {
            restore_method = capabilities["loadSession"].raw == "true" ? "session/load"
                             : sessions["resume"].is('{')              ? "session/resume"
                                                                       : "";
        }
        if (listing) {
            return can_list() ? list() : ready();
        }
        if (resume_id.empty()) {
            return open();
        }
        if (restore_method.empty()) {
            notice("The harness cannot verify and resume this session.");
            return fail();
        }
        return list();
    }
    if (request == "session/list") {
        if (listing) {
            return listed(result);
        }
        for (const auto& session : result["sessions"].items) {
            if (session["sessionId"].text == resume_id && same_directory(session["cwd"].text)) {
                saved_title = acp_saved(session).title;
                return restore();
            }
        }
        const auto& cursor = result["nextCursor"].text;
        if (!cursor.empty() && cursor.size() <= 1024 && cursor != last_cursor) {
            last_cursor = cursor;
            return list(cursor);
        }
        notice("The harness did not list this session in the current directory.");
        return fail();
    }
    return acp_opened(result);
}

bool Session::acp_opened(const Value& result) {
    const auto& returned_id = result["sessionId"].text;
    if ((!returned_id.empty() && !resume_id.empty() && returned_id != resume_id) ||
        (!result["cwd"].text.empty() && !same_directory(result["cwd"].text))) {
        notice("The harness returned a different session or directory.");
        return fail();
    }
    thread = resume_id.empty() ? returned_id : resume_id;
    if (thread.empty() || thread.size() > 256) {
        return fail();
    }
    if (!resume_id.empty()) {
        recap();
    }
    options = acp_config_options(result["configOptions"]);
    add_acp_legacy_options(result, options);
    read_settings();
    opened = std::chrono::steady_clock::now();
    // The model can change the other values that the harness offers.
    unapplied.clear();
    if (const auto choice = selected.find("model"); choice != selected.end()) {
        unapplied.push_back(*choice);
    } else if (!config.model.empty()) {
        unapplied.emplace_back("model", config.model);
    }
    for (const auto& choice : selected) {
        if (choice.first != "model") {
            unapplied.push_back(choice);
        }
    }
    return apply();
}

bool Session::can_list() {
    if (acp && restore_method.empty()) {
        listing = false;
        notice("The harness cannot list and resume saved sessions.");
    }
    return listing;
}

bool Session::acp_event(const Value& params) {
    const auto& session = params["sessionId"].text;
    const auto& update = params["update"];
    const auto& kind = update["sessionUpdate"].text;
    // A server can send its commands before it answers session/new.
    if (kind == "available_commands_update" &&
        (session == thread || (thread.empty() && !request.empty()))) {
        commands = acp_commands(update["availableCommands"]);
        commands_known = true;
        return true;
    }
    const bool restoring = thread.empty() && !resume_id.empty() && request == restore_method;
    if (session.empty() || session != (restoring ? resume_id : thread)) {
        return true;
    }
    if (kind == "usage_update") {
        const auto used = count_text(update["used"]);
        const auto size = count_text(update["size"]);
        if (!used.empty() && !size.empty()) {
            tokens = used + "/" + size;
        }
        const auto price = cost_text(update["cost"]);
        if (!price.empty()) {
            cost = price;
        }
        return true;
    }
    if (kind == "config_option_update") {
        replace_options(update["configOptions"]);
        return true;
    }
    if (kind == "current_mode_update") {
        for (auto& option : options) {
            if (option.method == "session/set_mode") {
                option.current = update["currentModeId"].text;
            }
        }
        read_settings();
        return true;
    }
    if (restoring) {
        replay(kind, update["content"]);
    }
    if (turn.empty()) {
        return true;
    }
    if (request_id == turn) {
        accept();
    }
    const auto& content = update["content"];
    if (kind == "plan") {
        update_plan(update["entries"]);
    } else if (kind == "agent_message_chunk" && content["type"].text == "text") {
        activity("reply", "Writing reply");
        append(streams["reply"], content["text"].text);
    } else if (kind == "agent_thought_chunk" || kind == "tool_call" || kind == "tool_call_update") {
        if (auto reply = streams.extract("reply"); !reply.empty()) {
            finish(reply.mapped());
        }
        if (kind == "agent_thought_chunk") {
            activity({}, {});
            return true;
        }
        const auto& title = update["title"].text;
        const auto& status = update["status"].text;
        const auto& id = update["toolCallId"].text;
        if (id.empty() || id.size() > 256) {
            return fail();
        }
        // ACP can send the kind, location and outcome in three different updates.
        if (tools.size() < 64 || tools.count(id)) {
            auto& tool = tools[id];
            if (!update["kind"].text.empty()) {
                tool.kind = brief(update["kind"].text);
            }
            const auto& locations = update["locations"].items;
            if (!locations.empty()) {
                tool.path = tool_path(locations.front()["path"].text);
            }
            for (const auto& block : content.items) {
                if (block["type"].text == "diff" && !block["path"].text.empty()) {
                    tool.kind = "edit";
                    tool.path = tool_path(block["path"].text);
                    break;
                }
            }
        }
        if (status == "completed" || status == "failed") {
            if (active_item == id || active_item == "reply") {
                activity({}, {});
            }
            tool_result(id, update, "", title);
        } else {
            start_tool(id, "Running", title);
        }
    }
    return true;
}

bool Session::response(const Value& message) {
    if (acp) {
        return acp_response(message);
    }
    const auto id = message["id"].raw;
    const auto& result = message["result"];
    if (!limits_id.empty() && id == limits_id) {
        limits_id.clear();
        if (result["rateLimits"].is('{')) {
            update_limits(result["rateLimits"]);
        }
        return true;
    }
    if (id == interrupt_id) {
        if (!message["error"].raw.empty()) {
            cancelling = false;
            notice("The harness did not accept the interrupt.");
        }
        interrupt_id.clear();
        return true;
    }
    if (const auto lookup = lookups.extract(std::string(id)); !lookup.empty()) {
        return lookup_response(lookup.mapped(), result);
    }
    if (id != request_id) {
        return true;
    }
    if (request == "thread/turns/list") {
        // An older server does not have this method. The conversation still continues.
        for (const auto& turns : result["data"].items) {
            for (const auto& item : turns["items"].items) {
                if (item["type"].text == "agentMessage") {
                    last_reply = item["text"].text;
                } else if (item["type"].text == "userMessage") {
                    last_request.clear();
                    for (const auto& input : item["content"].items) {
                        last_request += input["text"].text;
                    }
                }
            }
        }
        recap();
        return ready();
    }
    if (!result.is('{')) {
        if (request == "turn/steer" || request == "turn/start") {
            reject();
            notice("The harness rejected the message.");
            return true;
        }
        if (request == "thread/list") {
            listing = false;
            notice("The harness cannot list saved sessions.");
            return ready();
        }
        return fail();
    }
    if (request == "initialize") {
        if (!send(R"({"method":"initialized","params":{}})") || !look_up("skills/list") ||
            !look_up("model/list")) {
            return false;
        }
        return listing ? list() : resume_id.empty() ? open() : restore();
    }
    if (request == "thread/list") {
        return listed(result);
    }
    if (request == "thread/read" || request == "thread/resume" || request == "thread/start") {
        const auto& info = result["thread"];
        const auto& id = info["id"].text;
        const auto& cwd = info["cwd"].text;
        if (id.empty() || id.size() > 256 || (!resume_id.empty() && id != resume_id)) {
            return fail();
        }
        if ((!resume_id.empty() || !cwd.empty()) && !same_directory(cwd)) {
            notice("The session uses a different directory. cjsh did not send your message.");
            return fail();
        }
        if (request == "thread/read") {
            saved_title = codex_saved(info).title;
            return rpc("thread/resume", "{\"threadId\":" + quote(id) + ",\"excludeTurns\":true" +
                                            model_override() + "}");
        }
        if (!model.empty() && model != result["model"].text) {
            notice("The harness did not select the requested model.");
            return fail();
        }
        thread = id;
        codex_opened(result);
        // Read the initial limits once. The turn does not wait for the account response.
        if (primary.empty() && secondary.empty()) {
            limits_id = std::to_string(++sequence);
            if (!send("{\"id\":" + limits_id + ",\"method\":\"account/rateLimits/read\"}")) {
                return false;
            }
        }
        if (request == "thread/resume") {
            return rpc("thread/turns/list", "{\"threadId\":" + quote(thread) + ",\"limit\":1}");
        }
        return ready();
    }
    if (request == "turn/start") {
        turn = result["turn"]["id"].text;
        if (turn.empty() || turn.size() > 256) {
            return fail();
        }
        apply_overrides();
        accept();
        // The user can interrupt before the turn has an ID.
        return !cancelling || cancel_turn();
    }
    if (request == "turn/steer" && (turn.empty() || result["turnId"].text != turn)) {
        reject();
        notice("The turn ended before the harness accepted the message.");
        return true;
    }
    accept();
    return true;
}

void Session::codex_opened(const Value& result) {
    model = result["model"].text.substr(0, 256);
    effort = brief(result["reasoningEffort"].text);
    for (const auto& [name, value] : selected) {
        if (value != (name == "model" ? model : effort)) {
            overrides[name] = value;
        }
    }
}

bool Session::answer(const Review& review, const std::string& result) {
    return send("{\"id\":" + review.id + ",\"result\":" + result + "}");
}

bool Session::requested(const Value& message) {
    const auto& id = message["id"];
    if (id.raw.size() > 256 ||
        (!id.is('"') && id.raw.find_first_not_of("-0123456789") != std::string_view::npos)) {
        return fail();
    }
    const auto& params = message["params"];
    const auto it = changes.find(params["itemId"].text);
    if (params.raw.size() > max_line) {
        return fail();
    }
    Review review;
    if (acp && message["method"].text == "session/request_permission") {
        review = acp_review(params, directory);
    } else if (!acp) {
        review = codex_review(message["method"].text, params, directory,
                              it == changes.end() ? "" : it->second.summary);
        if (!review.patch_id.empty()) {
            review.detail = it->second.detail;
        }
    }
    review.id = request_key(id);
    if (review.cancel.empty()) {
        line("cjsh declined an unsupported request.");
        return send("{\"id\":" + review.id +
                    R"(,"error":{"code":-32601,"message":"Unsupported request"}})");
    }
    const bool matches = acp ? params["sessionId"].text == thread
                             : params["turnId"].text == turn && params["threadId"].text == thread;
    if (turn.empty() || cancelling || !matches || review.choices.empty() ||
        review.summary.size() > max_line / 2) {
        line("cjsh cancelled an unsupported or stale request.");
        return answer(review, review.cancel);
    }
    if (pending.size() >= 32 ||
        std::any_of(pending.begin(), pending.end(),
                    [&](const Review& existing) { return existing.id == review.id; })) {
        return fail();
    }
    if (acp && request_id == turn) {
        accept();
    }
    review.serial = ++review_serial;
    review.summary = prompt::caret_notation("Request " + review.id + " " + review.summary, false);
    pending.push_back(std::move(review));
    return true;
}

bool Session::patch(const std::string& id, const Value& records, const Value* completed) {
    if (changes.size() >= 64 && !changes.count(id)) {
        return fail();
    }
    // A confirmation applies only to the version that the user reviewed.
    for (auto it = pending.begin(); it != pending.end();) {
        if (it->patch_id != id) {
            ++it;
            continue;
        }
        if (!answer(*it, it->cancel)) {
            return false;
        }
        line("The patch changed. cjsh cancelled the earlier request.");
        it = pending.erase(it);
    }
    Change proposal;
    bool show_preview = true;
    for (const auto& change : records.items) {
        const auto& path = change["path"].text;
        if (path.empty()) {
            return fail();
        }
        const auto& target = change["kind"]["move_path"].text;
        proposal.summary += quote(path) + " " + (target.empty() ? "" : "to " + quote(target) + " ");
        if (proposal.summary.size() > max_line / 2) {
            return fail();
        }
        if (!completed && show_preview) {
            const auto& diff = change["diff"].text;
            proposal.detail += quote(path) + "\n" + diff + (diff.empty() ? "" : "\n");
            show_preview = !diff.empty() && proposal.detail.size() < 4096;
        }
    }
    if (completed) {
        if (!records.items.empty()) {
            const auto& first = records.items.front();
            const auto& kind = first["kind"]["type"].text;
            std::string target = tool_path(first["path"].text);
            if (records.items.size() > 1) {
                target += " (+" + std::to_string(records.items.size() - 1) + " more)";
            }
            tool_result(id, *completed,
                        kind == "add"      ? "Added"
                        : kind == "delete" ? "Deleted"
                                           : "Edited",
                        target);
        }
        changes.erase(id);
    } else {
        if (!proposal.summary.empty() && !show_preview) {
            proposal.detail.clear();
            proposal.summary += "cjsh omitted the patch preview.";
        }
        changes[id] = std::move(proposal);
    }
    return true;
}

void Session::command_result(const std::string& id, const Value& item) {
    const auto& actions = item["commandActions"].items;
    if (actions.size() == 1) {
        const auto& entry = actions.front();
        const auto& kind = entry["type"].text;
        if (kind == "read" && !entry["name"].text.empty()) {
            return tool_result(id, item, "Read", entry["name"].text);
        }
        if (kind == "listFiles" && !entry["path"].text.empty()) {
            return tool_result(id, item, "Listed", entry["path"].text);
        }
        if (kind == "search" && !entry["query"].text.empty()) {
            return tool_result(id, item, "Searched for", entry["query"].text);
        }
        if (!entry["command"].text.empty()) {
            return tool_result(id, item, "Ran", entry["command"].text);
        }
    }
    tool_result(id, item, "Ran", item["command"].text);
}

bool Session::event(const std::string& method, const Value& params) {
    if (acp && method == "session/update") {
        return acp_event(params);
    }
    if (!acp && method == "account/rateLimits/updated") {
        update_limits(params["rateLimits"]);
        return true;
    }
    if (!acp && method == "skills/changed") {
        return request == "initialize" || look_up("skills/list");
    }
    if (!acp && (thread.empty() || params["threadId"].text != thread)) {
        return true;
    }
    if ((acp && method == "$/cancel_request") || (!acp && method == "serverRequest/resolved")) {
        const auto id = request_key(params["requestId"]);
        auto it = std::find_if(pending.begin(), pending.end(),
                               [&](const Review& review) { return review.id == id; });
        if (it != pending.end()) {
            pending.erase(it);
        }
        return true;
    }
    if (acp) {
        return true;
    }
    if (method == "thread/settings/updated") {
        const auto& settings = params["threadSettings"];
        if (!settings["model"].text.empty()) {
            model = settings["model"].text.substr(0, 256);
        }
        effort = brief(settings["effort"].text);
        return true;
    }
    if (method == "turn/started") {
        turn_started(params["turn"]["id"].text);
        return true;
    }
    if (method == "thread/goal/updated") {
        show_goal(params["goal"]);
        return true;
    }
    if (method == "thread/goal/cleared") {
        goal.clear();
        return true;
    }
    if (method == "turn/completed" && !turn.empty() && params["turn"]["id"].text == turn) {
        finish_turn(params["turn"]["status"].text);
        return true;
    }
    // The server also sends the earlier usage after it resumes a thread.
    if (method == "thread/tokenUsage/updated" && (turn.empty() || turn == params["turnId"].text)) {
        const auto count = count_text(params["tokenUsage"]["total"]["totalTokens"]);
        if (!count.empty()) {
            tokens = count;
        }
        return true;
    }
    if (turn.empty() || turn != params["turnId"].text) {
        return true;
    }
    if (method == "model/rerouted" && !params["toModel"].text.empty()) {
        model = brief(params["toModel"].text);
        return true;
    }
    if (method == "turn/plan/updated") {
        update_plan(params["plan"]);
        return true;
    }
    const auto& item = params["item"];
    const auto& id = method == "item/completed" || method == "item/started" ? item["id"].text
                                                                            : params["itemId"].text;
    if (id.empty() || id.size() > 256) {
        return true;
    }
    const auto& type = item["type"].text;
    if (method == "item/fileChange/patchUpdated") {
        return patch(id, params["changes"]);
    }
    if (method == "item/completed" && active_item == id) {
        activity({}, {});
    }
    if (type == "fileChange") {
        if (method == "item/started" && !item["changes"].items.empty()) {
            activity(id, "Editing", item["changes"].items.front()["path"].text);
        }
        return patch(id, item["changes"], method == "item/completed" ? &item : nullptr);
    }
    if (method == "item/started") {
        if (type == "commandExecution") {
            start_tool(id, "Running", item["command"].text);
        } else if (type == "mcpToolCall" || type == "dynamicToolCall" ||
                   type == "collabAgentToolCall") {
            start_tool(id, "Running", item["tool"].text);
        } else if (type == "webSearch") {
            start_tool(id, "Searching", item["query"].text);
        } else if (type == "contextCompaction") {
            activity(id, "Compacting");
        } else if (type == "reasoning") {
            activity({}, {});
        }
    } else if (method == "item/agentMessage/delta") {
        if (streams.size() >= 64 && !streams.count(id)) {
            return fail();
        }
        auto& stream = streams[id];
        if (active_item != id) {
            stream.prefix.clear();
        }
        activity(id, "Writing reply");
        append(stream, params["delta"].text);
    } else if (method == "item/completed") {
        if (type == "agentMessage") {
            finish(streams[id], item["text"].text);
            streams.erase(id);
        } else if (type == "commandExecution") {
            command_result(id, item);
        } else if (type == "webSearch") {
            tool_result(id, item, "Searched for", item["query"].text);
        } else if (type == "contextCompaction") {
            tool_result(id, item, "Compacted", "the conversation");
        } else if (type == "mcpToolCall" || type == "dynamicToolCall" ||
                   type == "collabAgentToolCall") {
            tool_result(id, item, "Ran", item["tool"].text);
        }
    }
    return true;
}

bool Session::receive(std::string_view frame) {
    Value message;
    const bool valid = agent_json::Reader(frame).parse(message) && message.is('{');
    std::lock_guard<std::mutex> lock(mutex);
    if (failed) {
        return false;
    }
    bool ok = false;
    if (!valid || (acp && message["jsonrpc"].text != "2.0")) {
        ok = fail();
    } else if (message["method"].is('"')) {
        if (!message["id"].raw.empty()) {
            ok = requested(message);
        } else {
            ok = event(message["method"].text, message["params"]);
        }
    } else if (!message["id"].raw.empty()) {
        ok = response(message);
    } else {
        ok = fail();
    }
    wake_editor();
    return ok;
}

}  // namespace agent_session
