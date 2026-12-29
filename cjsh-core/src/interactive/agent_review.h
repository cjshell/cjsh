/*
  agent_review.h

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

#ifndef CJSH_CORE_SRC_INTERACTIVE_AGENT_REVIEW_H
#define CJSH_CORE_SRC_INTERACTIVE_AGENT_REVIEW_H

#include <cstddef>
#include <string>
#include <vector>

namespace agent_json {
struct Value;
}

namespace agent_session {
struct Choice {
    std::string label;
    std::string result;
    bool grant{false};
};

struct Review {
    unsigned serial{0};
    bool announced{false};
    std::string id;
    std::string patch_id;
    std::string summary;
    // The proposed patch, with one line for each row.
    std::string detail;
    std::vector<Choice> choices;
    std::string cancel;

    size_t select() const;
};

Review acp_review(const agent_json::Value& params, const std::string& directory);
Review codex_review(const std::string& method, const agent_json::Value& params,
                    const std::string& directory, const std::string& changes);
}  // namespace agent_session
#endif
