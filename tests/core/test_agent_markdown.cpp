/*
  test_agent_markdown.cpp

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

#include <cstddef>
#include <cstdio>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "agent_history.h"
#include "agent_json.h"
#include "agent_markdown.h"
#include "agent_text.h"
#include "shell.h"

std::unique_ptr<Shell> shell;

namespace {

// Show each style tag as <name> and remove the escape characters.
std::string readable(std::string_view markup, bool styles) {
    std::string result;
    for (size_t at = 0; at < markup.size(); ++at) {
        if (markup[at] == '\\' && at + 1 < markup.size()) {
            result += markup[++at];
        } else if (markup[at] == '[') {
            const size_t end = markup.find(']', at);
            auto name = markup.substr(at + 1, end - at - 1);
            for (const std::string_view prefix : {"cjsh-", "agent-"}) {
                if (name.substr(0, prefix.size()) == prefix) {
                    name.remove_prefix(prefix.size());
                }
            }
            if (styles) {
                result.append("<").append(name).append(">");
            }
            at = end;
        } else {
            result += markup[at];
        }
    }
    return result;
}

bool same(const std::string& name, const std::string& actual, const std::string& expected) {
    if (actual == expected) {
        return true;
    }
    (void)std::fprintf(stderr, "[FAIL] %s\n--- expected\n%s\n--- actual\n%s\n", name.c_str(),
                       expected.c_str(), actual.c_str());
    return false;
}

std::string render(std::string_view source, size_t width, bool styles) {
    agent_markdown::Renderer renderer(width, styles);
    std::string result;
    auto add = [&](const std::vector<std::string>& rows) {
        for (const auto& row : rows) {
            result += readable(row, styles) + "\n";
        }
    };
    while (!source.empty()) {
        const size_t end = source.find('\n');
        add(renderer.line(source.substr(0, end)));
        source.remove_prefix(end == std::string_view::npos ? source.size() : end + 1);
    }
    add(renderer.finish());
    return result;
}

struct Case {
    std::string name;
    std::string source;
    std::string expected;
    size_t width{40};
};

bool run_cases(const std::vector<Case>& cases, bool styles) {
    bool passed = true;
    for (const auto& test : cases) {
        passed = same(test.name, render(test.source, test.width, styles), test.expected) && passed;
    }
    return passed;
}

bool test_inline_styles() {
    return run_cases(
        {
            {"emphasis", "**a** *b* ***c*** __d__ _e_",
             "<strong>a</> <emphasis>b</> <strong><emphasis>c</></> <strong>d</> <emphasis>e</>\n"},
            {"nested emphasis", "**a *b* c**",
             "<strong>a </><strong><emphasis>b</></><strong> c</>\n"},
            {"literal markers", "2 * 3 * 4, snake_case_name, a**b, \\*c\\*, ~~d~~",
             "2 * 3 * 4, snake_case_name, a**b, *c*, ~~d~~\n", 60},
            {"code", "`a*b*` ``c ` d`` `e", "<code>a*b*</> <code>c ` d</> `e\n"},
            {"code in emphasis", "**a `b`**", "<strong>a </><strong><code>b</></>\n"},
            {"link", "[docs](https://a.b/c \"title\")", "<link>docs</> (<link>https://a.b/c</>)\n"},
            {"link with a style", "[**d** e](<x y>)",
             "<strong><link>d</></><link> e</> (<link>x y</>)\n"},
            {"link that repeats", "[m.cpp](/src/m.cpp) [](u) ![pic](p\\)(1).png)",
             "<link>/src/m.cpp</> <link>u</> <link>pic</> (<link>p)(1).png</>)\n"},
            {"text that is not a link", "a[0] [b](c d [e](\"f", "a[0] [b](c d [e](\"f\n"},
            {"plain addresses", "See https://a.b/c_d_e). <me@a.b> <ftp://x> a<b>",
             "See <link>https://a.b/c_d_e</>). <link>me@a.b</> <link>ftp://x</> a<b>\n", 60},
            {"address with parentheses", "(https://a.b/c_(d))", "(<link>https://a.b/c_(d)</>)\n"},
            {"Unicode punctuation",
             "**\xe2\x80\x9c"
             "a\xe2\x80\x9d**b",
             "**\xe2\x80\x9c"
             "a\xe2\x80\x9d**b\n"},
        },
        true);
}

bool test_blocks() {
    return run_cases(
               {
                   {"headings", "# One #\n## `two`\n#three\n#\n", "One\ntwo\n#three\n"},
                   {"underlined headings", "One\n===\nTwo\n---\n",
                    "One\n══════════\nTwo\n──────────\n", 10},
                   {"rules", "a\n\n* * *\n___\n", "a\n\n────────\n────────\n", 8},
                   {"blank lines", "\n\na\n\n\n\nb\n", "a\n\nb\n"},
                   {"emphasis on two lines", "a **b\nc** d\n", "a b\nc d\n"},
                   {"hard breaks", "a\\\nb  \nc", "a\nb\nc\n"},
                   {"lists", "- a\n  - b\n    c\n\n  d\n1. e\n2) f\n-\n-g\n",
                    "- a\n  - b\n    c\n\n  d\n1. e\n2) f\n- \n-g\n"},
                   {"number in a paragraph", "about\n1990. Then\n", "about\n1990. Then\n"},
                   {"blocks in a list", "- # a\n- > b\n  > c\n- ```\n  d\n  ```\n  e\n",
                    "- a\n- │ b\n  │ c\n- \n    d\n  e\n"},
                   {"quotes", "> a\nb\n> > c\n\nd\n", "│ a\n│ b\n│ │ c\n\nd\n"},
                   {"fences", "~~~\n```\n\n  a\n~~~\n````x\n```\n````\n```a`b\n",
                    "  ```\n\n    a\n  ```\n```a`b\n"},
                   {"open fence", "```\na [b] \\c", "  a [b] \\c\n"},
                   {"indented code", "\ta\n\t  b\n\nc\n    d\n", "  a\n    b\n\nc\nd\n"},
                   {"wrapped text", "- one two three four\n", "- one two\n  three\n  four\n", 11},
                   {"long word", "see /a/very/long/path here\n", "see\n/a/very/long/path\nhere\n",
                    10},
                   {"wide characters", "中文字符测试\n", "中文字符\n测试\n", 9},
               },
               false) &&
           run_cases(
               {
                   {"heading style", "## A *b*", "<heading>A </><heading><emphasis>b</></>\n"},
                   {"item style", "1. a", "<marker>1.</> a\n"},
                   {"quote style", "> a", "<quote>│</> a\n"},
               },
               true);
}

bool test_tables() {
    return run_cases(
        {
            {"alignment", "| a | b | c |\n|:--|:-:|--:|\n| 1 | 2 | 3 |\n| 111 | 222 | 333 |\n",
             "a   │  b  │   c\n────┼─────┼────\n1   │  2  │   3\n111 │ 222 │ 333\n"},
            {"cells", "a|b\n-|-\n`x`|y \\| z\nonly\\|one|\n1|2|3\n\nend",
             "a        │ b\n─────────┼──────\nx        │ y | z\nonly|one │ \n1        │ 2 | "
             "3\n\nend\n"},
            {"wide cells", "|名|b|\n|-|-|\n|a|中文|\n", "名 │ b\n───┼─────\na  │ 中文\n"},
            {"wrapped cells", "|a|b|\n|-|-|\n|1|one two three|\n|2|abcdefghijk|\n",
             "a │ b\n──┼─────────\n1 │ one two\n  │ three\n──┼─────────\n2 │ abcdefgh\n  │ ijk\n",
             12},
            {"narrow terminal", "|a1234|b1234|c1234|\n|-|-|-|\n|1|2|3|\n",
             "|a1234|b1234|c1234|\n|-|-|-|\n|1|2|3|\n", 12},
            {"text with a bar", "a | b\nc\n", "a | b\nc\n"},
            {"different columns", "a | b\n---|---|---\n", "a | b\n---|---|---\n"},
            {"table in an item", "- x\n\n  a|b\n  -|-\n  1|2\n",
             "- x\n\n  a │ b\n  ──┼──\n  1 │ 2\n"},
        },
        false);
}

bool test_size_limits() {
    // A long table prints in parts, and an open marker does not hold a long paragraph.
    std::string table = "a|b\n-|-\n";
    std::string paragraph = "**open\n";
    for (int index = 0; index < 9000; ++index) {
        table += "one|two\n";
    }
    agent_markdown::Renderer renderer(40, false);
    size_t rows = 0;
    size_t start = 0;
    while (start < table.size()) {
        const size_t end = table.find('\n', start);
        rows += renderer.line(std::string_view(table).substr(start, end - start)).size();
        start = end + 1;
    }
    const bool printed = rows > 8000 && rows + renderer.finish().size() == 9002;
    (void)renderer.line("**open");
    size_t held = 0;
    while (renderer.line("a line of the paragraph").empty()) {
        ++held;
    }
    const std::string nested(20000, '[');
    const auto deep = render(nested + "\n" + std::string(20000, '*') + "a\n", 40, false);
    std::string bars;
    for (int index = 0; index < 16; ++index) {
        bars += "│ ";
    }
    return same("table size", printed ? "yes" : "no", "yes") &&
           same("paragraph size", held > 10 && held < 1000 ? "yes" : "no", "yes") &&
           same("marker count", std::to_string(deep.size()), "40003") &&
           // The transport thread has a small stack.
           same("quote depth", render(std::string(16000, '>') + "a", 60, false),
                bars + std::string(16000 - 16, '>') + "a\n");
}

std::string highlight(std::string_view language, std::string_view source) {
    agent_text::Highlighter highlighter(language);
    std::string result;
    while (!source.empty()) {
        const size_t end = source.find('\n');
        result += readable(highlighter.line(source.substr(0, end)), true) + "\n";
        source.remove_prefix(end == std::string_view::npos ? source.size() : end + 1);
    }
    return result;
}

bool test_languages() {
    const std::vector<Case> cases{
        {"cpp", "#include <a>\nint x = 0x1f; // if\n/* a\nb */ y",
         "<keyword>#include</> <a>\n<keyword>int</> x = <number>0x1f</>; <comment>// if</>\n"
         "<comment>/*</><comment> a</>\n<comment>b */</> y\n"},
        {"Python", "def f(): \"\"\"a\nb\"\"\" # c\nx = 'it\\'s' + ''",
         "<keyword>def</> f(): <string>\"\"\"</><string>a</>\n<string>b\"\"\"</> <comment># c</>\n"
         "x = <string>'</><string>it\\'s'</> + <string>'</><string>'</>\n"},
        {"bash", "echo \"a\nb\" $x ${y} $1 a#b # c\n$ ls 'a\\' it's",
         "<keyword>echo</> <string>\"</><string>a</>\n<string>b\"</> <variable>$x</> "
         "<variable>${y}</> "
         "<variable>$1</> a#b <comment># c</>\n$ ls <string>'</><string>a\\'</> it"
         "<string>'</><string>s</>\n"},
        {"rust", "fn f<'a>(c: 'b') '\\n'",
         "<keyword>fn</> f<'a>(c: <string>'b'</>) <string>'\\n'</>\n"},
        {"sql", "Select 1 -- a", "<keyword>Select</> <number>1</> <comment>-- a</>\n"},
        {"json", "{\"a\": true, \"b\": 1.5}",
         "{<string>\"</><string>a\"</>: <keyword>true</>, <string>\"</><string>b\"</>: "
         "<number>1.5</>}\n"},
        {"html", "<a href=\"b\">c</a> <!-- d -->",
         "<keyword><a</> href=<string>\"</><string>b\"</>>c<keyword></a</>> "
         "<comment><!--</><comment> d --></>\n"},
        {"diff", "--- a\n@@ -1 @@\n-b\n+c\n d",
         "<strong>--- a</>\n<marker>@@ -1 @@</>\n<failure>-b</>\n<success>+c</>\n d\n"},
        {"text", "if [x] \\ \"y\"", "if [x] \\ \"y\"\n"},
        {"", "if 1", "if 1\n"},
    };
    bool passed = true;
    for (const auto& test : cases) {
        passed = same(test.name, highlight(test.name, test.source), test.expected) && passed;
    }
    return passed;
}

bool test_code_block() {
    const std::string source = "```sh title=\"a\"\nif x\n```\n```{.python}\nif x\n```\n";
    return same("code language", render(source, 40, true), "  <keyword>if</> x\n  if x\n") &&
           same("code without color", render(source, 40, false), "  if x\n  if x\n");
}

bool test_times() {
    using agent_session::duration_text;
    using agent_session::parse_time;
    bool passed = true;
    for (const auto& [text, expected] :
         std::vector<std::pair<std::string, long>>{{"1970-01-02T00:00:00Z", 86400},
                                                   {"2026-12-28T12:30:15.250Z", 1798461015},
                                                   {"2026-12-28T12:30:15+01:30", 1798455615},
                                                   {"2026-12-28T12:30:15-0230", 1798461015 + 7200},
                                                   {"2026-13-28T12:30:15Z", 0},
                                                   {"2026-12-28", 0},
                                                   {"yesterday", 0},
                                                   {"", 0}}) {
        passed = same("time " + text, std::to_string(parse_time(text)), std::to_string(expected)) &&
                 passed;
    }
    for (const auto& [seconds, expected] : std::vector<std::pair<long, std::string>>{
             {-5, "0s"}, {59, "59s"}, {185, "3m 5s"}, {7800, "2h 10m"}, {93600, "1d 2h"}}) {
        passed = same("duration", duration_text(seconds), expected) && passed;
    }
    return passed;
}

bool test_saved_sessions() {
    using agent_session::label_text;
    std::string wide = "a";
    for (int index = 0; index < 50; ++index) {
        wide += "\xe4\xb8\xad";
    }
    bool passed = same("first line", label_text("\n  a\tb  \n \n"), "a b  ") &&
                  same("more lines", label_text("a\nb"), "a ...") &&
                  same("control characters", label_text("a\x1b[2Jb"), "a^[[2Jb") &&
                  same("long label", label_text(wide), wide.substr(0, 55) + "...") &&
                  same("empty label", label_text(" \n"), "");
    const auto show = [](const agent_session::SavedSession& saved) {
        return saved.id + "|" + saved.title + "|" + std::to_string(saved.updated);
    };
    for (const auto& [source, expected] : std::vector<std::pair<std::string, std::string>>{
             {R"({"id":"a","name":"N","preview":"P","recencyAt":5,"updatedAt":4})", "a|N|5"},
             {R"({"id":"b","name":null,"preview":"P\nQ","recencyAt":null,"updatedAt":4})",
              "b|P ...|4"}}) {
        agent_json::Value value;
        passed = agent_json::Reader(source).parse(value) &&
                 same("Codex session", show(agent_session::codex_saved(value)), expected) && passed;
    }
    agent_json::Value value;
    return agent_json::Reader(R"({"sessionId":"c","updatedAt":"1970-01-01T00:01:00Z"})")
               .parse(value) &&
           same("ACP session", show(agent_session::acp_saved(value)), "c||60") && passed;
}

}  // namespace

int main() {
    const std::vector<std::pair<const char*, bool (*)()>> tests = {
        {"inline styles", test_inline_styles},
        {"blocks", test_blocks},
        {"tables", test_tables},
        {"size limits", test_size_limits},
        {"languages", test_languages},
        {"code block", test_code_block},
        {"times", test_times},
        {"saved sessions", test_saved_sessions},
    };
    size_t failed = 0;
    for (const auto& [name, test] : tests) {
        if (!test()) {
            (void)std::fprintf(stderr, "[FAIL] agent Markdown: %s\n", name);
            ++failed;
        }
    }
    if (failed != 0) {
        (void)std::fprintf(stderr, "%zu/%zu agent Markdown tests failed\n", failed, tests.size());
        return 1;
    }
    std::printf("All %zu agent Markdown tests passed\n", tests.size());
    return 0;
}
