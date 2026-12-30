/*
  dash_job_text.cpp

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

#include "dash_dialect.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "syntax_tree.h"

namespace {

// Dash describes the parsed job before expansion. It omits assignment prefixes,
// abbreviates substitutions and uses double quotes for both quote styles.
class JobText {
   public:
    explicit JobText(std::string_view source) : source_(source) {
    }

    std::string render(const syntax::Command& value) {
        command(value);
        return std::move(text_);
    }

   private:
    enum class Quote : std::uint8_t {
        None,
        Single,
        Double
    };

    std::string_view span(syntax::Span range) const {
        return source_.substr(range.begin, range.end - range.begin);
    }

    void literal(std::string_view bytes, Quote quote) {
        for (size_t i = 0; i < bytes.size(); ++i) {
            const char c = bytes[i];
            if (c == '\\' && quote != Quote::Single && i + 1 < bytes.size() &&
                (quote == Quote::None ||
                 std::string_view("$`\"\\\n").find(bytes[i + 1]) != std::string_view::npos)) {
                if (bytes[++i] != '\n') {
                    text_ += bytes[i];
                }
                continue;
            }
            if (c == '$' || c == '"' || c == '\'') {
                text_ += '\\';
            }
            text_ += c;
        }
    }

    void parts(syntax::Span range, const syntax::WordPart::Parts& values, Quote quote) {
        using syntax::WordPartKind;
        size_t start = range.begin;
        for (const auto& part : values) {
            literal(span({start, part.span.begin}), quote);
            start = part.span.end;
            const auto raw = span(part.span);
            switch (part.kind) {
                case WordPartKind::Escape:
                case WordPartKind::Literal:
                    literal(raw, quote);
                    break;
                case WordPartKind::SingleQuoted:
                case WordPartKind::DoubleQuoted: {
                    const auto inner =
                        part.kind == WordPartKind::SingleQuoted ? Quote::Single : Quote::Double;
                    text_ += '"';
                    parts({part.span.begin + 1, part.span.end - 1}, part.parts(), inner);
                    text_ += '"';
                    break;
                }
                case WordPartKind::Parameter: {
                    const bool braced = raw.size() > 1 && raw[1] == '{';
                    text_ += "${";
                    parts(
                        {part.span.begin + (braced ? 2U : 1U), part.span.end - (braced ? 1U : 0U)},
                        part.parts(), quote);
                    text_ += '}';
                    break;
                }
                case WordPartKind::Arithmetic:
                    text_ += "$((";
                    parts({part.span.begin + 3, part.span.end - 2}, part.parts(), quote);
                    text_ += "))";
                    break;
                case WordPartKind::CommandSubstitution:
                case WordPartKind::Backquote:
                    text_ += "$(...)";
                    break;
                default:
                    text_ += raw;
                    break;
            }
        }
        literal(span({start, range.end}), quote);
    }

    void word(const syntax::Word& value) {
        parts(value.span, value.parts, Quote::None);
    }

    void words(const std::vector<syntax::Word>& values) {
        for (const auto& arg : values) {
            if (&arg != &values.front()) {
                text_ += ' ';
            }
            word(arg);
        }
    }

    void redirect(const syntax::Redirection& value) {
        text_ += ' ';
        if (value.here_document) {
            text_ += "<<...";
            return;
        }
        const int fd = value.fd >= 0 ? value.fd : (value.op.front() == '<' ? 0 : 1);
        text_ += std::to_string(fd);
        text_ += value.op;
        if (value.op == "<&" || value.op == ">&") {
            const auto target = span(value.target.span);
            if (target.size() == 1 && target.front() >= '0' && target.front() <= '9') {
                text_ += target.front();
            } else {
                // The descriptor field holds -1 for a close and zero for a dynamic target.
                text_ += target == "-" ? '/' : '0';
            }
        } else {
            word(value.target);
        }
    }

    void list(const syntax::List& value) {
        for (const auto& item : value.items) {
            if (&item != &value.items.front()) {
                text_ += "; ";
            }
            const auto& chain = item.and_or;
            for (size_t i = 0; i < chain.pipelines.size(); ++i) {
                if (i != 0) {
                    text_ += " " + chain.operators[i - 1] + " ";
                }
                const auto& pipeline = chain.pipelines[i];
                if (pipeline.negated) {
                    text_ += '!';
                }
                for (const auto& stage : pipeline.commands) {
                    if (&stage != &pipeline.commands.front()) {
                        text_ += " | ";
                    }
                    command(stage);
                }
            }
        }
    }

    void conditional(const syntax::Command& value) {
        size_t i = 0;
        while (i < value.lists.size()) {
            if (i != 0) {
                text_ += "; else ";
            }
            if (i + 1 == value.lists.size()) {
                list(value.lists[i]);
                break;
            }
            text_ += "if ";
            list(value.lists[i]);
            text_ += "; then ";
            list(value.lists[i + 1]);
            i += 2;
        }
        for (size_t n = 0; n < value.lists.size() / 2; ++n) {
            text_ += "; fi";
        }
    }

    void command(const syntax::Command& value) {
        using syntax::CommandKind;
        switch (value.kind) {
            case CommandKind::Simple:
                words(value.words);
                for (const auto& operation : value.redirections) {
                    redirect(operation);
                }
                break;
            case CommandKind::Group:
                list(value.lists.front());
                break;
            case CommandKind::Subshell:
                text_ += '(';
                list(value.lists.front());
                text_ += ')';
                break;
            case CommandKind::Function:
                text_ += value.name + "() { ... }";
                break;
            case CommandKind::If:
                conditional(value);
                break;
            case CommandKind::While:
            case CommandKind::Until:
                text_ += value.kind == CommandKind::While ? "while " : "until ";
                list(value.lists.front());
                text_ += "; do ";
                list(value.lists.back());
                text_ += "; done";
                break;
            case CommandKind::For:
                text_ += "for " + value.name + " in ";
                if (!value.has_in) {
                    text_ += "\"${@}\"";
                }
                words(value.words);
                text_ += "; do ";
                list(value.lists.front());
                text_ += "; done";
                break;
            case CommandKind::Case:
                text_ += "case ";
                word(value.words.front());
                text_ += " in ";
                for (const auto& item : value.items) {
                    if (!item.patterns.empty()) {
                        word(item.patterns.front());
                    }
                    text_ += ") ";
                    if (item.body) {
                        list(*item.body);
                    }
                    text_ += ";; ";
                }
                text_ += "esac";
                break;
            default:
                text_ += span(value.span);
                break;
        }
    }

    const std::string_view source_;
    std::string text_;
};

}  // namespace

std::string config::dash_job_text(const syntax::Command& value, std::string_view source) {
    return JobText(source).render(value);
}
