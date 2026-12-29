/*
  agent_markdown.cpp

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

#include "agent_markdown.h"

#include <sys/types.h>
#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "agent_text.h"
#include "unicode.h"

namespace agent_markdown {
namespace {
using agent_text::escape;
using agent_text::styled;

constexpr auto npos = std::string_view::npos;
// An open marker holds at most this much text. A longer paragraph prints the marker.
constexpr size_t max_held = 4096;
constexpr size_t max_table = 65536;
// Each quote in a quote uses more of the stack. A deeper marker is literal text.
constexpr size_t max_depth = 16;

enum Style : std::uint8_t {
    Strong = 1,
    Emphasis = 2,
    Code = 4,
    Link = 8,
    Heading = 16,
};

std::string markup(const Span& span) {
    static constexpr std::array<std::string_view, 5> names{
        "[cjsh-agent-strong]", "[cjsh-agent-emphasis]", "[cjsh-agent-code]", "[cjsh-agent-link]",
        "[cjsh-agent-heading]"};
    std::string result;
    std::string closing;
    // The last style in this order controls the color.
    for (const size_t index : {4U, 0U, 1U, 3U, 2U}) {
        if ((span.style & (1U << index)) != 0) {
            result += names[index];
            closing += "[/]";
        }
    }
    return result + escape(span.text) + closing;
}

std::string marker_text(std::string_view text) {
    return styled("cjsh-agent-marker", text);
}

size_t display_width(std::string_view text) {
    return unicode_calculate_utf8_width(text.data(), text.size());
}

size_t text_width(const Text& text) {
    size_t width = 0;
    for (const auto& span : text) {
        width += display_width(span.text);
    }
    return width;
}

void add(Text& text, std::string_view piece, unsigned style) {
    if (piece.empty()) {
        return;
    }
    if (text.empty() || text.back().style != style) {
        text.push_back({{}, style});
    }
    text.back().text += piece;
}

// Take one UTF-8 character. Invalid input gives one byte.
unicode_codepoint_t decode(std::string_view text, size_t& size) {
    unicode_codepoint_t code = 0;
    ssize_t length = 0;
    if (!unicode_decode_utf8(reinterpret_cast<const uint8_t*>(text.data()),
                             static_cast<ssize_t>(text.size()), &code, &length) ||
        length < 1) {
        code = static_cast<unsigned char>(text.front());
        length = 1;
    }
    size = static_cast<size_t>(length);
    return code;
}

// Break text at blanks and between wide characters. A longer word stays whole, so that a
// copied URL or path stays correct. A table cell must split it to keep its column.
std::vector<Text> wrap(const Text& text, size_t width, bool split = false) {
    std::vector<Text> rows(1);
    Text word;
    Span gap;
    size_t used = 0;
    size_t word_width = 0;
    auto place = [&] {
        if (word.empty()) {
            return;
        }
        if (used > 0 && used + gap.text.size() + word_width > width) {
            rows.emplace_back();
            used = 0;
        } else {
            add(rows.back(), gap.text, gap.style);
            used += gap.text.size();
        }
        gap.text.clear();
        for (const auto& piece : word) {
            add(rows.back(), piece.text, piece.style);
        }
        used += word_width;
        word.clear();
        word_width = 0;
    };
    bool joined = false;
    for (const auto& span : text) {
        std::string_view rest(span.text);
        while (!rest.empty()) {
            size_t size = 0;
            const auto code = decode(rest, size);
            const auto bytes = rest.substr(0, size);
            rest.remove_prefix(size);
            if (code == '\n') {
                place();
                rows.emplace_back();
                used = 0;
                gap.text.clear();
            } else if (code == ' ' || code == '\t') {
                place();
                gap.text += ' ';
                gap.style = span.style;
            } else {
                const auto columns =
                    static_cast<size_t>(std::max(0, unicode_codepoint_width(code)));
                const bool wide = columns > 1 && !joined;
                if (wide || (split && word_width + columns > width)) {
                    place();
                }
                add(word, bytes, span.style);
                word_width += columns;
                if (wide && !split) {
                    // A later combining character must stay with this character.
                    size_t next = 0;
                    if (!rest.empty() && unicode_codepoint_width(decode(rest, next)) > 0) {
                        place();
                    }
                }
            }
            joined = code == 0x200d;
        }
    }
    place();
    return rows;
}

bool is_space(unicode_codepoint_t c) {
    return c == ' ' || c == '\t' || c == '\n' || c == 0xa0 || (c >= 0x2000 && c <= 0x200a) ||
           c == 0x3000;
}

bool is_punctuation(unicode_codepoint_t c) {
    if (c < 0x80) {
        return std::ispunct(static_cast<int>(c)) != 0;
    }
    return (c >= 0xa1 && c <= 0xbf && c != 0xaa && c != 0xb5 && c != 0xba) ||
           (c >= 0x2010 && c <= 0x2027) || (c >= 0x2030 && c <= 0x205e) ||
           (c >= 0x3001 && c <= 0x3003) || (c >= 0x3008 && c <= 0x3011) ||
           (c >= 0xff01 && c <= 0xff0f) || (c >= 0xff1a && c <= 0xff20);
}

size_t run_length(std::string_view text, size_t at) {
    const size_t end = text.find_first_not_of(text[at], at);
    return (end == npos ? text.size() : end) - at;
}

// Parse inline Markdown with the CommonMark delimiter rules.
class Inline {
   public:
    // Set `open` if later text can complete a marker.
    static Text parse(std::string_view source, unsigned style, bool* open = nullptr,
                      bool links = true) {
        Inline parser(source, style, links);
        parser.scan();
        parser.match_emphasis();
        Text text;
        for (const auto& node : parser.nodes_) {
            if (node.mark != 0) {
                add(text, std::string(node.count, node.mark), node.style);
                parser.open_ = parser.open_ || (node.opens && node.count > 0);
            } else {
                add(text, node.text, node.style);
            }
        }
        if (open != nullptr) {
            *open = parser.open_;
        }
        return text;
    }

   private:
    struct Node {
        std::string text;
        unsigned style{0};
        char mark{0};
        size_t count{0};
        size_t original{0};
        bool opens{false};
        bool closes{false};
    };

    Inline(std::string_view source, unsigned style, bool links)
        : source_(source), style_(style), links_(links), brackets_(source.size(), npos) {
        // Find each bracket pair once, so that nested brackets cannot cause repeated scans.
        std::vector<size_t> stack;
        for (size_t at = 0; at < source.size(); ++at) {
            if (source[at] == '\\') {
                ++at;
            } else if (source[at] == '`') {
                const size_t size = run_length(source, at);
                const size_t end = code_end(at, size);
                at = (end == npos ? at : end) + size - 1;
            } else if (source[at] == '[') {
                stack.push_back(at);
            } else if (source[at] == ']' && !stack.empty()) {
                brackets_[stack.back()] = at;
                stack.pop_back();
            }
        }
        unclosed_.clear();
    }

    // Find the run of backticks that closes a code span.
    size_t code_end(size_t at, size_t size) {
        if (unclosed_.count(size) != 0) {
            return npos;
        }
        size_t next = source_.find('`', at + size);
        while (next != npos) {
            const size_t length = run_length(source_, next);
            if (length == size) {
                return next;
            }
            next = source_.find('`', next + length);
        }
        unclosed_.insert(size);
        return npos;
    }

    void append(std::string_view text, unsigned style = 0) {
        if (nodes_.empty() || nodes_.back().mark != 0 || nodes_.back().style != (style_ | style)) {
            Node node;
            node.style = style_ | style;
            nodes_.push_back(std::move(node));
        }
        nodes_.back().text += text;
    }

    void code(size_t& at) {
        const size_t size = run_length(source_, at);
        const size_t end = code_end(at, size);
        if (end == npos) {
            open_ = true;
            append(source_.substr(at, size));
            at += size;
            return;
        }
        std::string text(source_.substr(at + size, end - at - size));
        std::replace(text.begin(), text.end(), '\n', ' ');
        if (text.size() > 2 && text.front() == ' ' && text.back() == ' ' &&
            text.find_first_not_of(' ') != std::string::npos) {
            text = text.substr(1, text.size() - 2);
        }
        append(text, Code);
        at = end + size;
    }

    void delimiter(size_t& at) {
        const size_t size = run_length(source_, at);
        const size_t end = at + size;
        unicode_codepoint_t before = '\n';
        unicode_codepoint_t after = '\n';
        size_t ignored = 0;
        if (at > 0) {
            size_t start = at - 1;
            while (start > 0 && (source_[start] & 0xc0) == 0x80) {
                --start;
            }
            before = decode(source_.substr(start, at - start), ignored);
        }
        if (end < source_.size()) {
            after = decode(source_.substr(end), ignored);
        }
        const bool left = !is_space(after) &&
                          (!is_punctuation(after) || is_space(before) || is_punctuation(before));
        const bool right = !is_space(before) &&
                           (!is_punctuation(before) || is_space(after) || is_punctuation(after));
        Node node;
        node.style = style_;
        node.mark = source_[at];
        node.count = node.original = size;
        const bool word = node.mark == '_';
        node.opens = left && (!word || !right || is_punctuation(before));
        node.closes = right && (!word || !left || is_punctuation(after));
        nodes_.push_back(std::move(node));
        at = end;
    }

    // Parse a target and an optional title after `](`.
    bool target(size_t& at, std::string& url) const {
        auto skip = [&] { at = std::min(source_.find_first_not_of(" \n", at), source_.size()); };
        skip();
        if (at < source_.size() && source_[at] == '<') {
            const size_t end = source_.find_first_of(">\n", at);
            if (end == npos || source_[end] != '>') {
                return false;
            }
            url = source_.substr(at + 1, end - at - 1);
            at = end + 1;
        } else {
            size_t depth = 0;
            for (; at < source_.size() && source_[at] != ' ' && source_[at] != '\n'; ++at) {
                if (source_[at] == ')' && depth == 0) {
                    break;
                }
                if (source_[at] == '\\' && at + 1 < source_.size() &&
                    is_punctuation(static_cast<unsigned char>(source_[at + 1]))) {
                    ++at;
                } else if (source_[at] == '(') {
                    ++depth;
                } else if (source_[at] == ')') {
                    --depth;
                }
                url += source_[at];
            }
        }
        skip();
        if (at < source_.size() && std::string_view("\"'(").find(source_[at]) != npos) {
            const size_t end = source_.find(source_[at] == '(' ? ')' : source_[at], at + 1);
            if (end == npos) {
                return false;
            }
            at = end + 1;
            skip();
        }
        return at < source_.size() && source_[at] == ')';
    }

    bool link(size_t& at) {
        const size_t start = source_[at] == '!' ? at + 1 : at;
        const size_t end = brackets_[start];
        if (end == npos) {
            open_ = true;
            return false;
        }
        size_t next = end + 1;
        if (!links_ || next >= source_.size() || source_[next] != '(') {
            return false;
        }
        ++next;
        std::string url;
        if (!target(next, url)) {
            open_ = open_ || next >= source_.size();
            return false;
        }
        const auto label =
            parse(source_.substr(start + 1, end - start - 1), style_ | Link, nullptr, false);
        std::string name;
        for (const auto& span : label) {
            name += span.text;
        }
        // Show the target once if the label only repeats its end, such as a file name.
        const bool repeats = !name.empty() && url.size() >= name.size() &&
                             url.compare(url.size() - name.size(), name.size(), name) == 0;
        if (!repeats && !name.empty()) {
            for (const auto& span : label) {
                append(span.text, span.style);
            }
        }
        if (repeats || name.empty()) {
            append(url, Link);
        } else if (!url.empty()) {
            append(" (");
            append(url, Link);
            append(")");
        }
        at = next + 1;
        return true;
    }

    // Parse <https://example.com> and <name@example.com>.
    bool autolink(size_t& at) {
        const size_t end = source_.find_first_of("> \n<", at + 1);
        if (end == npos || source_[end] != '>') {
            return false;
        }
        const auto url = source_.substr(at + 1, end - at - 1);
        const size_t colon = url.find(':');
        const auto scheme = url.substr(0, colon == npos ? 0 : colon);
        const bool address = url.find('@') != npos && url.find('/') == npos;
        const bool valid = scheme.size() >= 2 && scheme.size() <= 32 &&
                           std::all_of(scheme.begin(), scheme.end(), [](unsigned char c) {
                               return std::isalnum(c) != 0 || c == '+' || c == '.' || c == '-';
                           });
        if (!valid && !address) {
            return false;
        }
        append(url, Link);
        at = end + 1;
        return true;
    }

    // Keep the punctuation characters of a plain URL out of the emphasis rules.
    bool url(size_t& at) {
        const auto rest = source_.substr(at);
        if (rest.substr(0, 7) != "http://" && rest.substr(0, 8) != "https://") {
            return false;
        }
        auto text = rest.substr(0, rest.find_first_of(" \n\t<>\"`"));
        while (!text.empty()) {
            const char last = text.back();
            const char opening = last == ')' ? '(' : last == ']' ? '[' : 0;
            const bool extra = opening != 0 && std::count(text.begin(), text.end(), last) >
                                                   std::count(text.begin(), text.end(), opening);
            if (!extra && std::string_view("?!.,:;*_~'").find(last) == npos) {
                break;
            }
            text.remove_suffix(1);
        }
        append(text, Link);
        at += text.size();
        return true;
    }

    void scan() {
        size_t at = 0;
        while (at < source_.size()) {
            const char c = source_[at];
            const bool more = at + 1 < source_.size();
            if (c == '\\' && more &&
                std::ispunct(static_cast<unsigned char>(source_[at + 1])) != 0) {
                append(source_.substr(at + 1, 1));
                at += 2;
            } else if (c == '`') {
                code(at);
            } else if (c == '*' || c == '_') {
                delimiter(at);
            } else if ((c == '[' || (c == '!' && more && source_[at + 1] == '[')) && link(at)) {
                continue;
            } else if (c == '<' && autolink(at)) {
                continue;
            } else if (c == 'h' &&
                       (at == 0 ||
                        std::isalnum(static_cast<unsigned char>(source_[at - 1])) == 0) &&
                       url(at)) {
                continue;
            } else {
                append(source_.substr(at, 1));
                ++at;
            }
        }
    }

    void match_emphasis() {
        std::vector<size_t> openers;
        // Skip openers that an equal closer already failed to match.
        std::array<size_t, 12> floors{};
        for (size_t index = 0; index < nodes_.size(); ++index) {
            auto& closer = nodes_[index];
            if (closer.mark == 0) {
                continue;
            }
            auto& floor = floors[(closer.mark == '*' ? 6U : 0U) + (closer.opens ? 3U : 0U) +
                                 closer.original % 3];
            while (closer.closes && closer.count > 0) {
                size_t depth = openers.size();
                while (depth > floor && !matches(nodes_[openers[depth - 1]], closer)) {
                    --depth;
                }
                if (depth <= floor) {
                    floor = openers.size();
                    break;
                }
                auto& opener = nodes_[openers[depth - 1]];
                const size_t size = opener.count >= 2 && closer.count >= 2 ? 2 : 1;
                for (size_t inner = openers[depth - 1] + 1; inner < index; ++inner) {
                    nodes_[inner].style |= size == 2 ? Strong : Emphasis;
                    nodes_[inner].opens = false;
                }
                opener.count -= size;
                closer.count -= size;
                openers.resize(opener.count == 0 ? depth - 1 : depth);
                for (auto& limit : floors) {
                    limit = std::min(limit, openers.size());
                }
            }
            if (closer.opens && closer.count > 0) {
                openers.push_back(index);
            }
        }
    }

    static bool matches(const Node& opener, const Node& closer) {
        return opener.mark == closer.mark &&
               ((!opener.closes && !closer.opens) || (opener.original + closer.original) % 3 != 0 ||
                (opener.original % 3 == 0 && closer.original % 3 == 0));
    }

    std::string_view source_;
    unsigned style_;
    bool links_;
    bool open_{false};
    // No later run of backticks has one of these lengths.
    std::set<size_t> unclosed_;
    std::vector<size_t> brackets_;
    std::vector<Node> nodes_;
};

std::string_view trim(std::string_view text) {
    const size_t start = text.find_first_not_of(" \t");
    return start == npos ? std::string_view()
                         : text.substr(start, text.find_last_not_of(" \t") - start + 1);
}

// Return the marker of a rule such as --- or * * *.
char rule_marker(std::string_view rest) {
    const char mark = rest.front();
    if ((mark != '-' && mark != '*' && mark != '_') ||
        rest.find_first_not_of(std::string{mark, ' ', '\t'}) != npos) {
        return 0;
    }
    return std::count(rest.begin(), rest.end(), mark) >= 3 ? mark : '\0';
}

// Split a table row at each | that has no backslash.
std::vector<std::string> split_row(std::string_view row) {
    row = trim(row);
    if (!row.empty() && row.front() == '|') {
        row.remove_prefix(1);
    }
    std::vector<std::string> cells(1);
    for (size_t at = 0; at < row.size(); ++at) {
        if (row[at] == '\\' && at + 1 < row.size()) {
            if (row[at + 1] != '|') {
                cells.back() += '\\';
            }
            cells.back() += row[++at];
        } else if (row[at] != '|') {
            cells.back() += row[at];
        } else if (at + 1 < row.size()) {
            cells.emplace_back();
        }
    }
    for (auto& cell : cells) {
        cell = trim(cell);
    }
    return cells;
}

// Read the alignment of each column. Return nothing if this is not a delimiter row.
std::vector<char> table_columns(std::string_view row) {
    std::vector<char> columns;
    for (const auto& cell : split_row(row)) {
        const bool left = !cell.empty() && cell.front() == ':';
        const bool right = cell.size() > 1 && cell.back() == ':';
        const auto dashes =
            cell.substr(left ? 1 : 0, cell.size() - (left ? 1 : 0) - (right ? 1 : 0));
        if (dashes.empty() || dashes.find_first_not_of('-') != std::string::npos) {
            return {};
        }
        columns.push_back(right ? (left ? 'c' : 'r') : 'l');
    }
    return columns;
}

std::string repeat(std::string_view text, size_t count) {
    std::string result;
    for (size_t index = 0; index < count; ++index) {
        result += text;
    }
    return result;
}
}  // namespace

void Renderer::emit(const std::string& markup) {
    output_.push_back(markup);
}

void Renderer::emit_text(const Text& text, const std::string& marker, size_t hang) {
    std::string prefix = marker.empty() ? std::string(hang, ' ') : marker;
    for (const auto& row : wrap(text, width_ > hang + 8 ? width_ - hang : 8)) {
        std::string line = prefix;
        for (const auto& span : row) {
            line += markup(span);
        }
        emit(line);
        prefix.assign(hang, ' ');
    }
}

void Renderer::flush_text() {
    if (!held_.empty()) {
        const auto text = Inline::parse(held_, style_);
        held_.clear();
        emit_text(text, marker_, hang_);
        marker_.clear();
    }
    header_ = false;
}

void Renderer::flush_quote() {
    if (quote_ == nullptr) {
        return;
    }
    const auto quote = std::move(quote_);
    for (const auto& row : quote->finish()) {
        emit(std::string(hang_, ' ') + styled("cjsh-agent-quote", "│") + " " + row);
    }
}

void Renderer::flush_table() {
    if (columns_.empty()) {
        return;
    }
    const size_t count = columns_.size();
    std::vector<std::vector<Text>> cells;
    std::vector<size_t> widths(count, 1);
    for (size_t row = 0; row < rows_.size(); ++row) {
        auto& texts = cells.emplace_back();
        for (size_t column = 0; column < count; ++column) {
            texts.push_back(Inline::parse(rows_[row][column],
                                          row == 0 && table_header_ ? unsigned{Strong} : 0U));
            widths[column] = std::max(widths[column], text_width(texts.back()));
        }
    }
    rows_.clear();
    const size_t borders = 3 * (count - 1) + table_hang_;
    const size_t space = width_ > borders ? width_ - borders : 0;
    auto total = [&](size_t limit) {
        size_t sum = 0;
        for (const size_t width : widths) {
            sum += std::min(width, limit);
        }
        return sum;
    };
    // Reduce only the widest columns until the table fits.
    size_t limit = *std::max_element(widths.begin(), widths.end());
    if (total(limit) > space) {
        size_t low = 0;
        while (low < limit) {
            const size_t middle = (low + limit + 1) / 2;
            if (total(middle) <= space) {
                low = middle;
            } else {
                limit = middle - 1;
            }
        }
    }
    const std::string hang(table_hang_, ' ');
    if (total(4) > space) {
        // The terminal is too narrow for columns. Show the source of the table.
        std::string_view source(source_rows_);
        while (!source.empty()) {
            const size_t end = source.find('\n');
            emit(hang + escape(source.substr(0, end)));
            source.remove_prefix(end + 1);
        }
        source_rows_.clear();
        table_header_ = false;
        return;
    }
    source_rows_.clear();
    std::string rule = hang;
    for (size_t column = 0; column < count; ++column) {
        widths[column] = std::min(widths[column], limit);
        rule += repeat("─", widths[column]) + (column + 1 < count ? "─┼─" : "");
    }
    std::vector<std::vector<std::vector<Text>>> wrapped;
    bool tall = false;
    for (const auto& row : cells) {
        auto& texts = wrapped.emplace_back();
        for (size_t column = 0; column < count; ++column) {
            texts.push_back(wrap(row[column], widths[column], true));
            tall = tall || texts.back().size() > 1;
        }
    }
    for (size_t row = 0; row < wrapped.size(); ++row) {
        size_t height = 1;
        for (const auto& cell : wrapped[row]) {
            height = std::max(height, cell.size());
        }
        for (size_t line = 0; line < height; ++line) {
            std::string result = hang;
            for (size_t column = 0; column < count; ++column) {
                const auto& cell = wrapped[row][column];
                const Text text = line < cell.size() ? cell[line] : Text();
                const size_t used = std::min(text_width(text), widths[column]);
                const size_t room = widths[column] - used;
                const size_t left = columns_[column] == 'r'   ? room
                                    : columns_[column] == 'c' ? room / 2
                                                              : 0;
                result.append(left, ' ');
                for (const auto& span : text) {
                    result += markup(span);
                }
                if (column + 1 < count) {
                    result.append(room - left, ' ');
                    result += " " + marker_text("│") + " ";
                }
            }
            emit(result);
        }
        // Separate the rows if one of them has more than one line.
        if ((row == 0 && table_header_) || (tall && row + 1 < wrapped.size())) {
            emit(marker_text(rule));
        }
    }
    table_header_ = false;
}

void Renderer::flush() {
    flush_text();
    flush_quote();
    flush_table();
    columns_.clear();
    paragraph_ = false;
}

// Print the text now, unless later text can complete one of its markers.
void Renderer::add_text(std::string_view rest) {
    if (!held_.empty()) {
        held_ += '\n';
    }
    held_ += rest;
    paragraph_ = true;
    header_ = marker_.empty() && style_ == 0 && held_.find('\n') == std::string::npos &&
              held_.find('|') != std::string::npos;
    bool open = false;
    (void)Inline::parse(held_, style_, &open);
    if ((!open && !header_) || held_.size() > max_held) {
        flush_text();
    }
}

void Renderer::feed_text(std::string_view rest, size_t indent, unsigned style) {
    if (!paragraph_) {
        if (indent == 0) {
            list_ = 0;
        }
        hang_ = list_ > 0 ? std::min(indent, width_ / 2) : 0;
        marker_.clear();
        style_ = style;
    }
    if (rest.size() > 1 && rest.back() == '\\' && rest[rest.size() - 2] != '\\') {
        rest.remove_suffix(1);
    }
    add_text(rest);
    if (style != 0) {
        flush();
    }
}

bool Renderer::feed_item(std::string_view rest, size_t indent) {
    size_t size = 0;
    if (rest.front() == '-' || rest.front() == '*' || rest.front() == '+') {
        size = 1;
    } else {
        while (size < rest.size() && size < 10 && rest[size] >= '0' && rest[size] <= '9') {
            ++size;
        }
        if (size == 0 || size > 9 || size >= rest.size() ||
            (rest[size] != '.' && rest[size] != ')')) {
            return false;
        }
        // Only a list that starts with 1 can interrupt a paragraph.
        if (paragraph_ && list_ == 0 && rest.substr(0, size) != "1") {
            return false;
        }
        ++size;
    }
    if (size < rest.size() ? rest[size] != ' ' && rest[size] != '\t' : paragraph_ && list_ == 0) {
        return false;
    }
    flush();
    const auto mark = rest.substr(0, size);
    const auto content = trim(rest.substr(size));
    // Four or more blanks after the marker belong to the content, so use one.
    const size_t gap = content.empty() ? 1 : rest.find(content, size) - size;
    list_ = indent + size + (gap > 4 ? 1 : gap);
    const size_t shown = std::min(indent, width_ / 2);
    hang_ = shown + size + 1;
    marker_ = std::string(shown, ' ') + marker_text(mark) + " ";
    style_ = 0;
    if (content.empty()) {
        emit(marker_);
        marker_.clear();
        paragraph_ = false;
        return true;
    }
    const auto marker = marker_;
    // An item can start with another block, such as a heading, a quote or a fence.
    if (content.front() == '#' || content.front() == '>' || content.substr(0, 3) == "```" ||
        content.substr(0, 3) == "~~~") {
        const size_t first = output_.size();
        const size_t hang = hang_;
        const size_t outer = list_;
        marker_.clear();
        blank_ = false;
        feed(std::string(list_, ' ') + std::string(content));
        list_ = outer;
        if (output_.size() > first) {
            // Put the marker in the blanks that the block leaves for it.
            auto& line = output_[first];
            line = marker + line.substr(std::min(line.find_first_not_of(' '), hang));
        } else {
            emit(marker);
        }
        return true;
    }
    add_text(content);
    return true;
}

bool Renderer::feed_quote(std::string_view rest, size_t indent, bool plain) {
    if (rest.front() == '>') {
        if (depth_ >= max_depth) {
            return false;
        }
        if (quote_ == nullptr) {
            flush();
            quote_ = std::make_unique<Renderer>(width_, highlight_);
            quote_->depth_ = depth_ + 1;
            hang_ = list_ > 0 ? std::min(indent, width_ / 2) : 0;
        }
        rest.remove_prefix(1);
        if (!rest.empty() && rest.front() == ' ') {
            rest.remove_prefix(1);
        }
    } else if (quote_ == nullptr || !plain || !quote_->paragraph_) {
        return false;
    }
    quote_->set_width(width_ > hang_ + 10 ? width_ - hang_ - 2 : 8);
    for (const auto& row : quote_->line(rest)) {
        emit(std::string(hang_, ' ') + styled("cjsh-agent-quote", "│") + " " + row);
    }
    return true;
}

bool Renderer::feed_fence(std::string_view source, std::string_view rest, size_t indent) {
    if (fence_ == 0) {
        if (rest.front() != '`' && rest.front() != '~') {
            return false;
        }
        const size_t size = run_length(rest, 0);
        const auto info = trim(rest.substr(size));
        if (size < 3 || (rest.front() == '`' && info.find('`') != npos)) {
            return false;
        }
        flush();
        fence_ = rest.front();
        fence_size_ = size;
        fence_indent_ = indent;
        code_hang_ = (indent == 0 ? 0 : std::min(indent, width_ / 2)) + 2;
        if (indent == 0) {
            list_ = 0;
        }
        // Some servers add attributes after the language, such as ```cpp title="a".
        const auto name = info.substr(0, info.find_first_of(" \t,{:"));
        code_ = agent_text::Highlighter(highlight_ ? name : std::string_view());
        return true;
    }
    if (!rest.empty() && rest.front() == fence_ && run_length(rest, 0) >= fence_size_ &&
        trim(rest.substr(run_length(rest, 0))).empty() && indent < fence_indent_ + 4) {
        fence_ = 0;
        blank_ = false;
        return true;
    }
    size_t skip = 0;
    while (skip < fence_indent_ && skip < source.size() && source[skip] == ' ') {
        ++skip;
    }
    const auto code = code_.line(source.substr(skip));
    emit(code.empty() ? code : std::string(code_hang_, ' ') + code);
    return true;
}

void Renderer::add_row(std::string_view rest) {
    auto cells = split_row(rest);
    std::string extra;
    while (cells.size() > columns_.size()) {
        // Keep the text of each extra cell in the last column.
        extra.insert(0, " | " + cells.back());
        cells.pop_back();
    }
    cells.resize(columns_.size());
    cells.back() += extra;
    rows_.push_back(std::move(cells));
    source_rows_.append(rest).append("\n");
    if (source_rows_.size() > max_table) {
        flush_table();
    }
}

// The held line can be the header of a table. The next line decides.
bool Renderer::feed_table_start(std::string_view rest) {
    if (!header_ || held_.empty()) {
        return false;
    }
    auto columns = table_columns(rest);
    auto cells = split_row(held_);
    if (columns.empty() || columns.size() != cells.size()) {
        return false;
    }
    source_rows_ = held_ + "\n" + std::string(rest) + "\n";
    held_.clear();
    header_ = false;
    paragraph_ = false;
    columns_ = std::move(columns);
    rows_ = {std::move(cells)};
    table_hang_ = hang_;
    table_header_ = true;
    return true;
}

void Renderer::feed(std::string_view source) {
    std::string expanded;
    // A tab moves to the next multiple of four columns.
    if (source.find('\t') != npos) {
        for (const char c : source) {
            if (c == '\t') {
                expanded.append(4 - expanded.size() % 4, ' ');
            } else {
                expanded += c;
            }
        }
        source = expanded;
    }
    const size_t indent = std::min(source.find_first_not_of(' '), source.size());
    const auto rest = trim(source);
    if (fence_ != 0) {
        (void)feed_fence(source, rest, indent);
        return;
    }
    if (rest.empty()) {
        flush();
        if (!std::exchange(blank_, true)) {
            emit({});
        }
        return;
    }
    if ((indented_ || (blank_ && !paragraph_)) && indent >= list_ + 4) {
        flush();
        emit(std::string(std::min(list_, width_ / 2) + 2, ' ') + escape(source.substr(list_ + 4)));
        indented_ = true;
        blank_ = false;
        return;
    }
    indented_ = false;
    const size_t level = rest.front() == '#' ? run_length(rest, 0) : 0;
    const bool heading = level > 0 && level <= 6 && (rest.size() == level || rest[level] == ' ');
    const bool underline = paragraph_ && rest.find_first_not_of('=') == npos;
    if (feed_fence(source, rest, indent)) {
        blank_ = false;
        return;
    }
    if (rest.front() == '>' && feed_quote(rest, indent, false)) {
        blank_ = false;
        return;
    }
    if (feed_table_start(rest)) {
        return;
    }
    if (rule_marker(rest) != 0 || underline) {
        flush();
        list_ = indent == 0 ? 0 : list_;
        emit(marker_text(repeat(underline ? "═" : "─", std::min(width_, size_t{40}))));
        blank_ = false;
        return;
    }
    if (heading) {
        flush();
        auto text = trim(rest.substr(level));
        // Remove the optional closing marker.
        const size_t end = text.find_last_not_of('#');
        if (end == npos) {
            text = {};
        } else if (end + 1 < text.size() && text[end] == ' ') {
            text = trim(text.substr(0, end));
        }
        blank_ = false;
        if (!text.empty()) {
            feed_text(text, indent, Heading);
        }
        return;
    }
    const bool was_blank = std::exchange(blank_, false);
    if (feed_item(rest, indent)) {
        return;
    }
    if (!columns_.empty()) {
        if (rest.find('|') != npos) {
            add_row(rest);
            return;
        }
        flush();
    }
    if (!was_blank && feed_quote(rest, indent, true)) {
        return;
    }
    flush_quote();
    feed_text(rest, indent, 0);
}

std::vector<std::string> Renderer::line(std::string_view source) {
    feed(source);
    return std::exchange(output_, {});
}

std::vector<std::string> Renderer::finish() {
    flush();
    fence_ = 0;
    list_ = 0;
    blank_ = true;
    indented_ = false;
    return std::exchange(output_, {});
}
}  // namespace agent_markdown
