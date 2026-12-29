/*
  agent_history.cpp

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

#include "agent_history.h"

#include <algorithm>
#include <cstddef>
#include <ctime>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "agent_json.h"
#include "isocline.h"
#include "numeric_utils.h"
#include "prompt.h"

namespace agent_session {
namespace {
using agent_json::Value;

// Read a number of a fixed size, and report invalid text as -1.
long digits(std::string_view text, size_t at, size_t size) {
    long value = -1;
    const auto field = at < text.size() ? text.substr(at, size) : std::string_view();
    if (field.size() != size || field.find_first_not_of("0123456789") != std::string_view::npos ||
        !numeric_utils::parse_long_strict(field, value)) {
        return -1;
    }
    return value;
}

long number(const Value& value) {
    long result = 0;
    return numeric_utils::parse_long_strict(value.raw, result) ? result : 0;
}
}  // namespace

long parse_time(std::string_view text) {
    std::tm fields{};
    const long year = digits(text, 0, 4);
    const long month = digits(text, 5, 2);
    const long day = digits(text, 8, 2);
    const long hour = digits(text, 11, 2);
    const long minute = digits(text, 14, 2);
    const long second = digits(text, 17, 2);
    if (year < 1970 || month < 1 || month > 12 || day < 1 || day > 31 || hour < 0 || hour > 23 ||
        minute < 0 || minute > 59 || second < 0 || second > 60) {
        return 0;
    }
    fields.tm_year = static_cast<int>(year - 1900);
    fields.tm_mon = static_cast<int>(month - 1);
    fields.tm_mday = static_cast<int>(day);
    fields.tm_hour = static_cast<int>(hour);
    fields.tm_min = static_cast<int>(minute);
    fields.tm_sec = static_cast<int>(second);
    long offset = 0;
    const size_t zone = text.find_first_of("+-", 19);
    if (zone != std::string_view::npos) {
        const long hours = digits(text, zone + 1, 2);
        const long minutes = std::max(0L, digits(text, zone + 4, 2));
        offset = (std::max(0L, hours) * 3600 + minutes * 60) * (text[zone] == '-' ? -1 : 1);
    }
    return static_cast<long>(timegm(&fields)) - offset;
}

std::string duration_text(long seconds) {
    seconds = std::max(0L, seconds);
    if (seconds < 60) {
        return std::to_string(seconds) + "s";
    }
    if (seconds < 3600) {
        return std::to_string(seconds / 60) + "m " + std::to_string(seconds % 60) + "s";
    }
    if (seconds < 86400) {
        return std::to_string(seconds / 3600) + "h " + std::to_string(seconds % 3600 / 60) + "m";
    }
    return std::to_string(seconds / 86400) + "d " + std::to_string(seconds % 86400 / 3600) + "h";
}

std::string label_text(std::string_view text, size_t limit) {
    const size_t start = text.find_first_not_of(" \t\r\n");
    if (start == std::string_view::npos) {
        return {};
    }
    text.remove_prefix(start);
    size_t end = std::min(text.find_first_of("\r\n"), text.size());
    const bool more = text.find_first_not_of(" \t\r\n", end) != std::string_view::npos;
    bool cut = false;
    if (end > limit) {
        cut = true;
        end = limit - 3;
        while ((text[end] & 0xc0) == 0x80) {
            --end;
        }
    }
    std::string label(text.substr(0, end));
    std::replace(label.begin(), label.end(), '\t', ' ');
    return prompt::caret_notation(label, false) + (cut ? "..." : more ? " ..." : "");
}

SavedSession codex_saved(const Value& thread) {
    const auto& name = thread["name"].text;
    const long recent = number(thread["recencyAt"]);
    return {thread["id"].text, label_text(name.empty() ? thread["preview"].text : name),
            recent > 0 ? recent : number(thread["updatedAt"])};
}

SavedSession acp_saved(const Value& session) {
    return {session["sessionId"].text, label_text(session["title"].text),
            parse_time(session["updatedAt"].text)};
}

std::optional<SavedSession> choose(std::vector<SavedSession> saved, const std::string& current) {
    std::stable_sort(saved.begin(), saved.end(), [](const SavedSession& a, const SavedSession& b) {
        return a.updated > b.updated;
    });
    const auto now = static_cast<long>(std::time(nullptr));
    std::vector<std::string> details;
    details.reserve(saved.size());
    std::vector<ic_menu_item_t> items;
    items.reserve(saved.size());
    for (auto& session : saved) {
        if (session.title.empty()) {
            session.title = label_text(session.id);
        }
        auto& detail = details.emplace_back();
        if (session.id == current) {
            detail = "current session";
        } else if (session.updated > 0) {
            detail = duration_text(now - session.updated) + " ago";
        }
        items.push_back({session.title.c_str(), detail.c_str(), nullptr});
    }
    size_t selected = 0;
    if (!ic_show_menu("resume session: ", items.data(), items.size(), &selected) ||
        selected >= saved.size()) {
        return std::nullopt;
    }
    return saved[selected];
}
}  // namespace agent_session
