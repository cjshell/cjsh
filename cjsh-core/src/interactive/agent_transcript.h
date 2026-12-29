/*
  agent_transcript.h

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

#ifndef CJSH_CORE_SRC_INTERACTIVE_AGENT_TRANSCRIPT_H
#define CJSH_CORE_SRC_INTERACTIVE_AGENT_TRANSCRIPT_H

#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "agent_markdown.h"

namespace agent_session {
constexpr size_t max_line = 16384;
constexpr size_t max_transcript = 256 * 1024;
// The time takes this many columns before each reply.
constexpr size_t margin = 10;

// One reply of the agent, from the first delta to the final text.
struct Stream {
    std::string prefix;
    std::string fragment;
    std::unique_ptr<agent_markdown::Renderer> markdown;
    size_t published{0};
    std::uint64_t checksum{0};
    enum class Escape : std::uint8_t {
        Text,
        Start,
        Csi,
        String,
        EndString
    };
    Escape escape{Escape::Text};

    // Compare the final item with the printed prefix without retaining the transcript.
    static std::uint64_t digest(std::string_view text, std::uint64_t value = 0) {
        for (unsigned char byte : text) {
            value = value * 131 + byte;
        }
        return value;
    }

    // Keep escape state across deltas so an OSC payload never becomes visible text.
    std::string clean(std::string_view input);
};

// The output that waits for the editor. Each entry is BBCode markup.
struct Transcript {
    explicit Transcript(const std::string& name) : label("[" + name + "]") {
    }

    const std::string label;
    // The editor updates these values before it reads or adds output.
    bool styled_output{false};
    bool highlight{false};
    size_t columns{80};
    std::deque<std::string> lines;
    size_t queued{0};
    bool omitted{false};
    std::string preview;

    // Add a style if the terminal has colors. The text is literal.
    std::string style(std::string_view name, std::string_view text) const;
    std::string speaker() const;
    // Add one line of markup.
    void put(std::string markup);
    // Add literal text after the session name.
    void notice(std::string_view text);
    // Report whether the queue has space. The first refusal adds a notice.
    bool room(size_t size);
    void line(std::string_view text);
    void print(Stream& stream, const std::string& row);
    void print(Stream& stream, const std::vector<std::string>& rows);
    void publish(Stream& stream, bool newline);
    // Leave the last column empty, so that a full row cannot add a blank line.
    size_t text_columns() const;
    void append_text(Stream& stream, std::string_view text);
    void append(Stream& stream, std::string_view raw);
    void finish_markdown(Stream& stream);
    void finish(Stream& stream, std::string_view final_text = {});
};
}  // namespace agent_session
#endif
