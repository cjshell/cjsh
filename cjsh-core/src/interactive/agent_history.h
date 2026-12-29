/*
  agent_history.h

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

#ifndef CJSH_CORE_SRC_INTERACTIVE_AGENT_HISTORY_H
#define CJSH_CORE_SRC_INTERACTIVE_AGENT_HISTORY_H

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace agent_json {
struct Value;
}

namespace agent_session {
// The picker shows this many saved sessions. `resume --id` accepts all sessions.
constexpr size_t max_saved = 200;

// A label of this size and its age fit on one row of 80 columns.
constexpr size_t max_label = 60;

struct SavedSession {
    std::string id;
    std::string title;
    long updated{0};
};

// Convert an ISO 8601 time to seconds after the epoch. Invalid text gives zero.
long parse_time(std::string_view text);

// Describe a duration, such as "42s", "3m 5s" or "2h 10m".
std::string duration_text(long seconds);

// Keep terminal control characters and line breaks out of a one-line label.
std::string label_text(std::string_view text, size_t limit = max_label);

SavedSession codex_saved(const agent_json::Value& thread);
SavedSession acp_saved(const agent_json::Value& session);

// Open a menu with the newest session first.
std::optional<SavedSession> choose(std::vector<SavedSession> saved, const std::string& current);
}  // namespace agent_session
#endif
