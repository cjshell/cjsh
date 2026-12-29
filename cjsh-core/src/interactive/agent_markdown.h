/*
  agent_markdown.h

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

#ifndef CJSH_CORE_SRC_INTERACTIVE_AGENT_MARKDOWN_H
#define CJSH_CORE_SRC_INTERACTIVE_AGENT_MARKDOWN_H

#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "agent_text.h"

namespace agent_markdown {
struct Span {
    std::string text;
    unsigned style{0};
};
using Text = std::vector<Span>;

// Render Markdown one source line at a time. Each output line is cjsh markup.
// The input must be valid UTF-8 without control characters other than tab.
class Renderer {
   public:
    Renderer(size_t width, bool highlight) : width_(width), highlight_(highlight) {
    }

    void set_width(size_t width) {
        width_ = width;
    }

    // Some lines wait for more input, such as a table or an open emphasis marker.
    std::vector<std::string> line(std::string_view source);

    // Render the text that still waits.
    std::vector<std::string> finish();

   private:
    void emit(const std::string& markup);
    void emit_text(const Text& text, const std::string& marker, size_t hang);
    void feed(std::string_view source);
    bool feed_quote(std::string_view rest, size_t indent, bool plain);
    bool feed_fence(std::string_view source, std::string_view rest, size_t indent);
    bool feed_item(std::string_view rest, size_t indent);
    void feed_text(std::string_view rest, size_t indent, unsigned style);
    bool feed_table_start(std::string_view rest);
    void add_row(std::string_view rest);
    void add_text(std::string_view rest);
    void flush();
    void flush_text();
    void flush_quote();
    void flush_table();

    size_t width_;
    bool highlight_;
    std::vector<std::string> output_;

    // The open paragraph, list item or heading. Held text is not yet in the output.
    std::string held_;
    std::string marker_;
    size_t hang_{0};
    unsigned style_{0};
    bool paragraph_{false};
    bool header_{false};

    bool blank_{true};
    bool indented_{false};
    size_t list_{0};
    std::unique_ptr<Renderer> quote_;
    size_t depth_{0};

    char fence_{0};
    size_t fence_size_{0};
    size_t fence_indent_{0};
    size_t code_hang_{0};
    agent_text::Highlighter code_;

    std::vector<std::vector<std::string>> rows_;
    std::vector<char> columns_;
    std::string source_rows_;
    size_t table_hang_{0};
    bool table_header_{false};
};
}  // namespace agent_markdown
#endif
