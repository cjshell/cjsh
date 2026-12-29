/*
  agent_json.h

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

#ifndef CJSH_CORE_SRC_INTERACTIVE_AGENT_JSON_H
#define CJSH_CORE_SRC_INTERACTIVE_AGENT_JSON_H

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace agent_json {

// The frame owns the raw bytes. Copy any request ID before the next frame.
struct Value {
    std::string_view raw;
    std::string text;
    std::map<std::string, Value, std::less<>> fields;
    std::vector<Value> items;
    const Value& operator[](std::string_view key) const;
    bool is(char first) const {
        return !raw.empty() && raw.front() == first;
    }
};

class Reader {
   public:
    explicit Reader(std::string_view input, size_t position = 0)
        : input_(input), position_(position) {
    }
    bool parse(Value& value);
    const std::string& error() const {
        return error_;
    }

   protected:
    bool read_value(Value* value, size_t depth = 0);
    bool parse_string(std::string* output);
    void skip_whitespace();
    bool peek(char expected);
    bool consume(char expected);
    bool fail(const std::string& message);
    std::string_view input_;
    size_t position_;

   private:
    bool parse_hex_quad(std::uint32_t* value);
    bool number();
    std::string error_;
    size_t nodes_{0};
};

bool valid_utf8(std::string_view input);
std::string quote(std::string_view text);

}  // namespace agent_json
#endif
