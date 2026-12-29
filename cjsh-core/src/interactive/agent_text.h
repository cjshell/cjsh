/*
  agent_text.h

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

#ifndef CJSH_CORE_SRC_INTERACTIVE_AGENT_TEXT_H
#define CJSH_CORE_SRC_INTERACTIVE_AGENT_TEXT_H

#include <string>
#include <string_view>

namespace agent_text {
// Put a backslash before each character that starts a markup tag.
std::string escape(std::string_view text);

// Apply a cjsh style to literal text. An empty style name leaves the text plain.
std::string styled(std::string_view style, std::string_view text);

struct Language;

// Color source code one line at a time. The state follows strings and comments across lines.
class Highlighter {
   public:
    // An unknown language name leaves the code plain.
    explicit Highlighter(std::string_view name = {});
    std::string line(std::string_view code);

   private:
    std::string finish_region(std::string_view& code);
    const Language* language_{nullptr};
    std::string_view closing_;
    std::string_view style_;
    bool escapes_{false};
};
}  // namespace agent_text
#endif
