/*
  agent_json.cpp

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

#include "agent_json.h"

#include <sys/types.h>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "parser_utils.h"
#include "unicode.h"

namespace agent_json {

bool Reader::parse_string(std::string* output) {
    if (output == nullptr || !consume('"')) {
        return fail("expected a JSON string");
    }
    output->clear();
    while (position_ < input_.size()) {
        unsigned char ch = static_cast<unsigned char>(input_[position_++]);
        if (ch == '"') {
            return true;
        }
        if (ch < 0x20) {
            return fail("unescaped control character in JSON string");
        }
        if (ch != '\\') {
            output->push_back(static_cast<char>(ch));
            continue;
        }
        if (position_ >= input_.size()) {
            return fail("unterminated JSON escape");
        }
        char escaped = input_[position_++];
        switch (escaped) {
            case '"':
            case '\\':
            case '/':
                output->push_back(escaped);
                break;
            case 'b':
                output->push_back('\b');
                break;
            case 'f':
                output->push_back('\f');
                break;
            case 'n':
                output->push_back('\n');
                break;
            case 'r':
                output->push_back('\r');
                break;
            case 't':
                output->push_back('\t');
                break;
            case 'u': {
                std::uint32_t codepoint = 0;
                if (!parse_hex_quad(&codepoint)) {
                    return false;
                }
                if (codepoint >= 0xD800 && codepoint <= 0xDBFF) {
                    if (position_ + 2 > input_.size() || input_[position_] != '\\' ||
                        input_[position_ + 1] != 'u') {
                        return fail("high surrogate is missing its low surrogate");
                    }
                    position_ += 2;
                    std::uint32_t low = 0;
                    if (!parse_hex_quad(&low) || low < 0xDC00 || low > 0xDFFF) {
                        return fail("invalid low surrogate");
                    }
                    codepoint = 0x10000 + ((codepoint - 0xD800) << 10) + (low - 0xDC00);
                } else if (codepoint >= 0xDC00 && codepoint <= 0xDFFF) {
                    return fail("unexpected low surrogate");
                }
                append_utf8(*output, codepoint);
                break;
            }
            default:
                return fail("invalid JSON escape");
        }
    }
    return fail("unterminated JSON string");
}

bool Reader::parse_hex_quad(std::uint32_t* value) {
    if (value == nullptr || position_ + 4 > input_.size()) {
        return fail("incomplete Unicode escape");
    }
    std::uint32_t result = 0;
    for (size_t i = 0; i < 4; ++i) {
        unsigned char ch = static_cast<unsigned char>(input_[position_++]);
        result <<= 4;
        if (ch >= '0' && ch <= '9') {
            result += ch - '0';
        } else if (ch >= 'a' && ch <= 'f') {
            result += 10 + ch - 'a';
        } else if (ch >= 'A' && ch <= 'F') {
            result += 10 + ch - 'A';
        } else {
            return fail("invalid Unicode escape");
        }
    }
    *value = result;
    return true;
}

void Reader::skip_whitespace() {
    while (position_ < input_.size() &&
           std::string_view(" \t\r\n").find(input_[position_]) != std::string_view::npos) {
        ++position_;
    }
}

bool Reader::peek(char expected) {
    skip_whitespace();
    return position_ < input_.size() && input_[position_] == expected;
}

bool Reader::consume(char expected) {
    skip_whitespace();
    if (position_ >= input_.size() || input_[position_] != expected) {
        return false;
    }
    ++position_;
    return true;
}

bool Reader::fail(const std::string& message) {
    if (error_.empty()) {
        error_ = message + " near byte " + std::to_string(position_);
    }
    return false;
}

const Value& Value::operator[](std::string_view key) const {
    static const Value empty;
    auto it = fields.find(key);
    return it == fields.end() ? empty : it->second;
}

bool valid_utf8(std::string_view input) {
    while (!input.empty()) {
        if (static_cast<unsigned char>(input.front()) < 0x80) {
            input.remove_prefix(1);
            continue;
        }
        unicode_codepoint_t codepoint;
        ssize_t length;
        if (!unicode_decode_utf8(reinterpret_cast<const uint8_t*>(input.data()),
                                 static_cast<ssize_t>(input.size()), &codepoint, &length)) {
            return false;
        }
        input.remove_prefix(static_cast<size_t>(length));
    }
    return true;
}

bool Reader::number() {
    auto take = [&](char c) {
        if (position_ == input_.size() || input_[position_] != c) {
            return false;
        }
        ++position_;
        return true;
    };
    auto digits = [&] {
        const size_t start = position_;
        while (position_ < input_.size() && input_[position_] >= '0' && input_[position_] <= '9') {
            ++position_;
        }
        return position_ != start;
    };
    (void)take('-');
    if ((!take('0') && !digits()) || (take('.') && !digits())) {
        return false;
    }
    if (take('e') || take('E')) {
        if (!take('-')) {
            (void)take('+');
        }
        return digits();
    }
    return true;
}

bool Reader::read_value(Value* value, size_t depth) {
    if (depth > 64 || (value != nullptr && ++nodes_ > 65536)) {
        return fail("JSON exceeds the structure limit");
    }
    skip_whitespace();
    size_t start = position_;
    std::string scratch;
    if (consume('{')) {
        if (!consume('}')) {
            do {
                if (!parse_string(&scratch) || !consume(':')) {
                    return fail("expected a JSON field");
                }
                Value* field = nullptr;
                if (value != nullptr) {
                    auto [it, added] = value->fields.try_emplace(scratch);
                    if (!added) {
                        return fail("duplicate JSON field");
                    }
                    field = &it->second;
                }
                if (!read_value(field, depth + 1)) {
                    return false;
                }
            } while (consume(','));
            if (!consume('}')) {
                return fail("expected '}' in JSON object");
            }
        }
    } else if (consume('[')) {
        if (!consume(']')) {
            do {
                if (!read_value(value ? &value->items.emplace_back() : nullptr, depth + 1)) {
                    return false;
                }
            } while (consume(','));
            if (!consume(']')) {
                return fail("expected ']' in JSON array");
            }
        }
    } else if (peek('"')) {
        if (!parse_string(value ? &value->text : &scratch)) {
            return false;
        }
    } else if (input_.substr(position_, 4) == "null" || input_.substr(position_, 4) == "true") {
        position_ += 4;
    } else if (input_.substr(position_, 5) == "false") {
        position_ += 5;
    } else if (!number()) {
        return fail("invalid JSON value");
    }
    if (value != nullptr) {
        value->raw = input_.substr(start, position_ - start);
    }
    return true;
}

bool Reader::parse(Value& value) {
    if (!valid_utf8(input_) || !read_value(&value)) {
        return false;
    }
    skip_whitespace();
    return position_ == input_.size();
}

std::string quote(std::string_view text) {
    constexpr char hex[] = "0123456789abcdef";
    std::string result = "\"";
    for (unsigned char c : text) {
        if (c < 0x20) {
            result += "\\u00";
            result += hex[c >> 4];
            result += hex[c & 15];
        } else {
            if (c == '"' || c == '\\') {
                result += '\\';
            }
            result += static_cast<char>(c);
        }
    }
    return result + '"';
}

}  // namespace agent_json
