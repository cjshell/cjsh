/*
  agent_transcript.cpp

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

#include "agent_transcript.h"

#include <sys/types.h>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "agent_markdown.h"
#include "agent_text.h"
#include "prompt.h"
#include "unicode.h"

namespace agent_session {
std::string Stream::clean(std::string_view input) {
    std::string result;
    while (!input.empty()) {
        unicode_codepoint_t c;
        ssize_t size;
        if (!unicode_decode_utf8(reinterpret_cast<const uint8_t*>(input.data()),
                                 static_cast<ssize_t>(input.size()), &c, &size)) {
            input.remove_prefix(1);
            continue;
        }
        const auto bytes = input.substr(0, static_cast<size_t>(size));
        input.remove_prefix(bytes.size());
        if (escape == Escape::String || escape == Escape::EndString) {
            if (c == 7 || c == 0x9c || (escape == Escape::EndString && c == '\\')) {
                escape = Escape::Text;
            } else {
                escape = c == 27 ? Escape::EndString : Escape::String;
            }
        } else if (c == 27) {
            escape = Escape::Start;
        } else if (escape == Escape::Csi) {
            if (c >= 0x40 && c <= 0x7e) {
                escape = Escape::Text;
            }
        } else if (escape == Escape::Start || (c >= 0x80 && c < 0xa0)) {
            if (c >= 0x80) {
                c -= 0x40;
            }
            if (c == '[') {
                escape = Escape::Csi;
            } else if (c == ']' || c == 'P' || c == '_' || c == '^' || c == 'X') {
                escape = Escape::String;
            } else {
                escape = Escape::Text;
            }
        } else if (!unicode_is_control_codepoint(c) || c == '\n' || c == '\t') {
            result += bytes;
        }
    }
    return result;
}

std::string Transcript::style(std::string_view name, std::string_view text) const {
    return styled_output ? agent_text::styled(name, text) : agent_text::escape(text);
}

std::string Transcript::speaker() const {
    return style("cjsh-agent-name", label);
}

void Transcript::put(std::string markup) {
    queued += markup.size();
    lines.push_back(std::move(markup));
}

void Transcript::notice(std::string_view text) {
    put(speaker() + " " + agent_text::escape(prompt::caret_notation(text, true)));
}

bool Transcript::room(size_t size) {
    if (!omitted && (size > max_line || lines.size() >= 1024 || queued + size > max_transcript)) {
        omitted = true;
        notice("cjsh omitted excess output.");
    }
    return !omitted;
}

void Transcript::line(std::string_view text) {
    if (room(text.size())) {
        notice(text);
    }
}

void Transcript::print(Stream& stream, const std::string& row) {
    if (!room(0)) {
        return;
    }
    if (row.empty()) {
        put("\n");
    } else {
        put(style(stream.prefix.front() == ' ' ? "" : "cjsh-agent-dim", stream.prefix) + row);
        stream.prefix.assign(margin, ' ');
    }
}

void Transcript::print(Stream& stream, const std::vector<std::string>& rows) {
    for (const auto& row : rows) {
        print(stream, row);
    }
}

void Transcript::publish(Stream& stream, bool newline) {
    const auto text = prompt::caret_notation(stream.fragment, true);
    if (stream.markdown) {
        stream.markdown->set_width(text_columns());
        print(stream, stream.markdown->line(text));
    } else {
        print(stream, agent_text::escape(text));
    }
    if (newline) {
        stream.fragment.push_back('\n');
    }
    stream.published += stream.fragment.size();
    stream.checksum = Stream::digest(stream.fragment, stream.checksum);
    stream.fragment.clear();
}

size_t Transcript::text_columns() const {
    return columns > margin + 21 ? columns - margin - 1 : 20;
}

void Transcript::append_text(Stream& stream, std::string_view text) {
    if (stream.prefix.empty()) {
        stream.prefix = prompt::format_time("%H:%M:%S  ");
    }
    if (styled_output && !stream.markdown && stream.published == 0) {
        stream.markdown = std::make_unique<agent_markdown::Renderer>(text_columns(), highlight);
    }
    while (!text.empty()) {
        const size_t end = text.find('\n');
        auto part = text.substr(0, end);
        while (stream.fragment.size() + part.size() > max_line) {
            size_t cut = max_line - stream.fragment.size();
            while (cut > 0 && (part[cut] & 0xc0) == 0x80) {
                --cut;
            }
            stream.fragment.append(part.substr(0, cut));
            publish(stream, false);
            part.remove_prefix(cut);
        }
        stream.fragment.append(part);
        if (end == std::string_view::npos) {
            break;
        }
        publish(stream, true);
        text.remove_prefix(end + 1);
    }
    const auto& fragment = stream.fragment;
    size_t start = fragment.size() > 120 ? fragment.size() - 120 : 0;
    while (start < fragment.size() && (fragment[start] & 0xc0) == 0x80) {
        ++start;
    }
    preview = fragment.substr(start);
}

void Transcript::append(Stream& stream, std::string_view raw) {
    append_text(stream, stream.clean(raw));
}

void Transcript::finish_markdown(Stream& stream) {
    if (stream.markdown) {
        print(stream, stream.markdown->finish());
    }
}

void Transcript::finish(Stream& stream, std::string_view final_text) {
    if (!final_text.empty()) {
        auto clean = Stream{}.clean(final_text);
        if (!clean.empty() && clean.back() != '\n') {
            clean.push_back('\n');
        }
        std::string_view remaining(clean);
        if (remaining.size() >= stream.published &&
            Stream::digest(remaining.substr(0, stream.published)) == stream.checksum) {
            remaining.remove_prefix(stream.published);
        } else {
            finish_markdown(stream);
            line("The server revised earlier output.");
            stream.prefix.clear();
        }
        stream.fragment.clear();
        append_text(stream, remaining);
    }
    if (!stream.fragment.empty()) {
        publish(stream, false);
    }
    finish_markdown(stream);
    preview.clear();
}

}  // namespace agent_session
