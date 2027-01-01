/*
  zsh_prompt.cpp

  This file is part of cjsh, CJ's Shell

  MIT License

  Copyright (c) 2027 Caden Finley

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

#include <unistd.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdlib>
#include <ctime>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "interpreter.h"
#include "job_control.h"
#include "pipeline_status_utils.h"
#include "shell.h"
#include "shell_env.h"
#include "string_utils.h"

namespace prompt {
namespace {

std::string directory(bool abbreviate) {
    auto path = cjsh_env::get_shell_variable_value("PWD");
    if (abbreviate) {
        const auto home = cjsh_env::get_shell_variable_value("HOME");
        if (!home.empty() && (path == home || (home != "/" && path.rfind(home + "/", 0) == 0))) {
            path.replace(0, home.size(), "~");
        }
    }
    return path;
}

std::string components(std::string value, char separator, int count) {
    if (count == 0 || value.empty()) {
        return value;
    }
    size_t pos = count < 0 ? 0 : value.size();
    for (int i = 0; i < std::abs(count); ++i) {
        if (count > 0) {
            pos = value.rfind(separator, pos - 1);
            if (pos == 0 || pos == std::string::npos) {
                return value;
            }
        } else {
            pos = value.find(separator, pos + (pos != 0 || value.front() == separator ? 1 : 0));
            if (pos == std::string::npos) {
                return value;
            }
        }
    }
    return count < 0 ? value.substr(0, pos) : value.substr(pos + 1);
}

std::string date_text(const std::string& format) {
    const auto now = std::time(nullptr);
    std::tm local{};
    (void)localtime_r(&now, &local);
    std::array<char, 1024> buffer{};
    const auto length = std::strftime(buffer.data(), buffer.size(), format.c_str(), &local);
    return std::string(buffer.data(), length);
}

std::string color_code(bool foreground, std::string_view color, bool palette) {
    const std::string start = foreground ? "\x1b[3" : "\x1b[4";
    if ((color.size() == 4 || color.size() == 7) && color.front() == '#') {
        std::string code = start + "8;2";
        const size_t width = (color.size() - 1) / 3;
        for (size_t offset = 1; offset < color.size(); offset += width) {
            unsigned component = 0;
            const auto* end = color.data() + offset + width;
            const auto parsed = std::from_chars(color.data() + offset, end, component, 16);
            if (parsed.ec != std::errc{} || parsed.ptr != end) {
                return start + "9m";
            }
            code += ";" + std::to_string(component * (width == 1 ? 17 : 1));
        }
        return code + "m";
    }
    constexpr std::array<std::string_view, 8> names{"black", "red",     "green", "yellow",
                                                    "blue",  "magenta", "cyan",  "white"};
    const auto found = std::find(names.begin(), names.end(), color);
    unsigned index = static_cast<unsigned>(found - names.begin());
    if (found == names.end()) {
        const auto* end = color.data() + color.size();
        const auto parsed = std::from_chars(color.data(), end, index);
        if (parsed.ec != std::errc{} || parsed.ptr != end || index > 255) {
            return start + "9m";
        }
    }
    return start + (index >= 8 && palette ? "8;5;" : "") + std::to_string(index) + "m";
}

class ZshPrompt {
   public:
    ZshPrompt(std::string_view text, bool percent, bool bang)
        : input(text), percent_enabled(percent), bang_enabled(bang) {
        const auto term = cjsh_env::get_shell_variable_value("TERM");
        style = !term.empty() && term != "dumb";
        palette = style && (term.find("256") != std::string::npos ||
                            term.find("direct") != std::string::npos);
    }

    std::string render() {
        segment(0, true, 0);
        return std::move(output);
    }

   private:
    std::string_view input;
    size_t pos = 0;
    std::string output;
    bool percent_enabled;
    bool bang_enabled;
    bool style;
    bool palette;
    bool underline = false;
    bool standout = false;
    std::string foreground;
    std::string background;
    int status = pipeline_status_utils::last_status();

    int number(int fallback = 0) {
        if (pos == input.size()) {
            return fallback;
        }
        const bool negative = input[pos] == '-';
        if (negative) {
            ++pos;
        }
        const auto start = pos;
        int value = 0;
        while (pos < input.size() && input[pos] >= '0' && input[pos] <= '9') {
            value = std::min(1000000, value * 10 + input[pos++] - '0');
        }
        if (pos == start) {
            return negative ? -1 : fallback;
        }
        return negative ? -value : value;
    }

    std::string argument(std::string fallback) {
        if (pos == input.size() || input[pos] != '{') {
            return fallback;
        }
        const auto begin = ++pos;
        const auto end = input.find('}', begin);
        pos = end == std::string_view::npos ? input.size() : end + 1;
        return std::string(
            input.substr(begin, pos - begin - (end != std::string_view::npos ? 1 : 0)));
    }

    std::string event() const {
        return std::to_string(config::interactive_mode ? cjsh_env::command_sequence() + 1 : 0);
    }

    std::string psvar(int index) const {
        return cjsh_env::get_shell_variable_value("psvar[" + std::to_string(index ? index : 1) +
                                                  "]");
    }

    bool condition(char code, int count) const {
        switch (code) {
            case '?':
                return status == count;
            case '!':
                return geteuid() == 0;
            case '#':
                return static_cast<int>(geteuid()) == count;
            case 'g':
                return static_cast<int>(getegid()) == count;
            case 'e':
                return static_cast<int>(shell->dialect_state.evaluations().size()) >= count;
            case 'j':
                return static_cast<int>(JobManager::instance().get_all_jobs().size()) >= count;
            case 'V':
                return !psvar(count).empty();
            case 'v':
                return static_cast<int>(shell->get_interpreter()
                                            ->get_variable_manager()
                                            .get_array_entries("psvar")
                                            .size()) >= count;
            case '~':
            case '/':
            case 'c':
            case 'C':
            case '.': {
                const auto path = directory(code != '/' && code != 'C');
                const auto depth =
                    path.empty() || path == "/"
                        ? 0
                        : std::count(path.begin(), path.end(), '/') + (path.front() == '~' ? 1 : 0);
                return depth >= count;
            }
            case 'l':
                return static_cast<int>(string_utils::character_count(output)) >= count;
            default:
                return false;
        }
    }

    void attributes(char code) {
        if (!style) {
            return;
        }
        switch (code) {
            case 'B':
                output += "\x1b[1m";
                break;
            case 'b':
                output += "\x1b[0m";
                if (underline) {
                    output += "\x1b[4m";
                }
                if (standout) {
                    output += "\x1b[7m";
                }
                break;
            case 'U':
            case 'u':
                underline = code == 'U';
                output += underline ? "\x1b[4m" : "\x1b[24m";
                break;
            case 'S':
            case 's':
                standout = code == 'S';
                output += standout ? "\x1b[7m" : "\x1b[27m";
                break;
        }
        output += foreground;
        output += background;
    }

    void escape(char code, int count) {
        switch (code) {
            case '%':
            case ')':
                output += code;
                break;
            case '#':
                output += geteuid() == 0 ? '#' : '%';
                break;
            case '?':
                output += std::to_string(status);
                break;
            case 'n':
                output += cjsh_env::get_shell_variable_value("USERNAME");
                break;
            case 'm':
            case 'M':
                output += components(cjsh_env::get_shell_variable_value("HOST"), '.',
                                     code == 'M' ? 0 : -(count ? count : 1));
                break;
            case '~':
            case '/':
            case 'd':
            case 'C':
            case 'c':
            case '.':
                if (!count && (code == 'c' || code == 'C' || code == '.')) {
                    count = 1;
                }
                output +=
                    components(directory(code == '~' || code == 'c' || code == '.'), '/', count);
                break;
            case 'v':
                output += psvar(count);
                break;
            case '!':
            case 'h':
                output += event();
                break;
            case 'j':
                output += std::to_string(JobManager::instance().get_all_jobs().size());
                break;
            case 'L':
                output += cjsh_env::get_shell_variable_value("SHLVL");
                break;
            case 'e':
                output += std::to_string(shell->dialect_state.evaluations().size());
                break;
            case 'x':
            case 'N': {
                std::string name;
                for (auto it = shell->dialect_state.evaluations().rbegin();
                     it != shell->dialect_state.evaluations().rend(); ++it) {
                    if (!it->name.empty() && (code == 'N' || it->context == "file")) {
                        name = it->name;
                        break;
                    }
                }
                if (name.empty()) {
                    name = cjsh_env::get_shell_variable_value("0");
                    if (name.empty() || name == "cjsh" ||
                        (name.size() > 5 && name.compare(name.size() - 5, 5, "/cjsh") == 0)) {
                        name = "zsh";
                    }
                }
                output += components(std::move(name), '/', count);
                break;
            }
            case 'i':
            case 'I':
                output += cjsh_env::get_shell_variable_value("LINENO");
                break;
            case 'y':
            case 'l': {
                const char* tty = ttyname(STDIN_FILENO);
                std::string device = tty ? tty : "()";
                if (device.rfind("/dev/", 0) == 0) {
                    device.erase(0, 5);
                }
                if (code == 'l' && device.rfind("tty", 0) == 0) {
                    device.erase(0, 3);
                }
                output += device;
                break;
            }
            case 'D':
                output += date_text(argument("%y-%m-%d"));
                break;
            case 'w':
                output += date_text("%a %e");
                break;
            case 'W':
                output += date_text("%m/%d/%y");
                break;
            case 'T':
                output += date_text("%H:%M");
                break;
            case '*':
                output += date_text("%H:%M:%S");
                break;
            case 't':
            case '@':
                output += date_text("%l:%M%p");
                break;
            case 'B':
            case 'b':
            case 'U':
            case 'u':
            case 'S':
            case 's':
                attributes(code);
                break;
            case 'F':
            case 'K': {
                auto& active = code == 'F' ? foreground : background;
                active = color_code(code == 'F', argument(std::to_string(count)), palette);
                output += active;
                break;
            }
            case 'f':
                foreground.clear();
                output += "\x1b[39m";
                break;
            case 'k':
                background.clear();
                output += "\x1b[49m";
                break;
        }
    }

    void truncate(char direction, int count, bool emit, size_t depth) {
        const auto end = input.find(direction, pos);
        if (end == std::string_view::npos) {
            pos = input.size();
            return;
        }
        const auto marker = input.substr(pos, end - pos);
        pos = end + 1;
        const auto begin = output.size();
        segment(direction, emit, depth + 1);
        const auto offsets =
            string_utils::character_offsets(std::string_view(output).substr(begin));
        const auto width = static_cast<size_t>(count);
        if (offsets.size() <= width + 1) {
            return;
        }
        const auto keep = width - std::min(width, string_utils::character_count(marker));
        if (direction == '<') {
            output.replace(begin, offsets[offsets.size() - 1 - keep], marker);
        } else {
            output.resize(begin + offsets[keep]);
            output += marker;
        }
    }

    void segment(char stop, bool emit, size_t depth) {
        if (depth >= 128) {
            pos = input.size();
            return;
        }
        while (pos < input.size()) {
            const auto ch = input[pos++];
            if (ch == stop && stop != '<' && stop != '>') {
                return;
            }
            if (bang_enabled && ch == '!') {
                const bool doubled = pos < input.size() && input[pos] == '!';
                if (doubled) {
                    ++pos;
                }
                if (emit) {
                    output += doubled ? "!" : event();
                }
                continue;
            }
            if (!percent_enabled || ch != '%') {
                if (emit) {
                    output += ch;
                }
                continue;
            }
            auto count = number();
            if (pos == input.size()) {
                return;
            }
            const auto code = input[pos++];
            if (code == '(') {
                count = number(count);
                if (pos + 1 >= input.size()) {
                    return;
                }
                const char test = input[pos++];
                const char separator = input[pos++];
                const bool matched = emit && condition(test, count);
                segment(separator, matched, depth + 1);
                segment(')', emit && !matched, depth + 1);
            } else if (code == '<' || code == '>') {
                if (count > 0) {
                    truncate(code, count, emit, depth);
                } else if (pos < input.size() && input[pos] == code) {
                    ++pos;
                    if (stop == code) {
                        return;
                    }
                }
            } else if (emit) {
                escape(code, count);
            } else if (code == 'F' || code == 'K' || code == 'D') {
                (void)argument({});
            }
        }
    }
};

}  // namespace

std::string decode_zsh_prompt(std::string text, bool use_options) {
    if (!shell) {
        return text;
    }
    const pipeline_status_utils::ScopedStatus saved;
    if (use_options && !config::secure_mode && shell->get_shell_option(ShellOption::PromptSubst) &&
        shell->get_interpreter() && text.find_first_of("$`\\") != std::string::npos) {
        text = shell->get_interpreter()->expand_prompt_substitutions(std::move(text));
    }
    return ZshPrompt(text, !use_options || shell->get_shell_option(ShellOption::PromptPercent),
                     use_options && shell->get_shell_option(ShellOption::PromptBang))
        .render();
}

}  // namespace prompt
