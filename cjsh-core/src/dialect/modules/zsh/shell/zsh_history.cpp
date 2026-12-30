/*
  zsh_history.cpp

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

#include "zsh_history.h"
#include "dialect_services.h"

#include <fcntl.h>
#include <sys/file.h>  // IWYU pragma: keep
#include <sys/stat.h>
#include <unistd.h>
#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "builtin_option_parser.h"
#include "cjsh_filesystem.h"
#include "error_out.h"
#include "interpreter.h"
#include "isocline/isocline.h"
#include "numeric_utils.h"
#include "pattern_matcher.h"
#include "printf_command.h"
#include "shell.h"
#include "shell_env.h"
#include "signal_handler.h"
#include "variable_manager.h"

namespace {

int history_error(const std::string& command, const std::string& message) {
    print_error({ErrorType::INVALID_ARGUMENT, command, message, {}});
    return 1;
}

std::optional<std::string> parameter(const std::string& name) {
    if (!cjsh_env::shell_variable_is_set(name)) {
        return std::nullopt;
    }
    return cjsh_env::get_shell_variable_value(name);
}

void restore(const std::string& name, const std::optional<std::string>& value) {
    if (value) {
        (void)cjsh_env::set_shell_variable_value(name, *value);
    } else {
        (void)cjsh_env::unset_shell_variable_value(name);
    }
}

size_t history_limit(const std::string& name, long fallback) {
    long number = 0;
    const auto text = cjsh_env::get_shell_variable_value(name);
    return numeric_utils::parse_long_strict(text, number)
               ? static_cast<size_t>(std::max(0L, number))
               : static_cast<size_t>(fallback);
}

std::string display_line(std::string_view text) {
    std::string result;
    for (const unsigned char byte : text) {
        if (byte == '\n' || byte == '\t') {
            result += byte == '\n' ? "\\n" : "\\t";
        } else if (byte < 32 || byte == 127) {
            result += '^';
            result += byte == 127 ? '?' : static_cast<char>('@' + byte);
        } else {
            result += static_cast<char>(byte);
        }
    }
    return result;
}

}  // namespace

void ZshHistory::trim() const {
    const auto size = std::max(size_t{1}, history_limit("HISTSIZE", 30));
    while (current.events.size() > size) {
        current.events.pop_front();
    }
}

void ZshHistory::add(std::string text, std::optional<std::vector<std::string>> words) {
    current.events.push_back({++current.last, std::move(text), std::move(words)});
    trim();
}

void ZshHistory::start_command(const std::string& text, bool skip_write) {
    add(text);
    current.events.back().skip_write = skip_write;
    current.command = current.last;
    // The main loop records the input with its exit status before the next prompt.
    current.recalled = current.last;
    current.at_prompt = false;
    if (shell->get_shell_option(ShellOption::IncAppendHistory) ||
        (temporary() && shell->get_shell_option(ShellOption::IncAppendHistoryTime))) {
        (void)save(false);
    }
}

void ZshHistory::finish_command() {
    if (current.command > 0 && !current.events.empty() &&
        current.command >= current.events.front().number) {
        auto& event =
            current.events[static_cast<size_t>(current.command - current.events.front().number)];
        event.duration = std::max(0L, static_cast<long>(std::time(nullptr) - event.started));
        if (!temporary() && shell->get_shell_option(ShellOption::IncAppendHistoryTime) &&
            !shell->get_shell_option(ShellOption::IncAppendHistory)) {
            (void)save(false);
        }
    }
    current.at_prompt = true;
    current.command = 0;
}

void ZshHistory::update_editor(const std::string& directory) {
    if (temporary()) {
        std::vector<const char*> entries;
        for (const auto& event : events()) {
            entries.push_back(event.text.c_str());
        }
        entries.push_back(nullptr);
        if (ic_history_set_view(entries.data(), directory.c_str())) {
            temporary_view = true;
        }
        return;
    }
    if (temporary_view) {
        (void)ic_history_set_view(nullptr, nullptr);
        temporary_view = false;
    }
    if (current.recalled != current.last) {
        // Add commands that print -s, print -S or fc -R supplied after the input line.
        for (const auto& event : events()) {
            if (event.number > current.recalled) {
                (void)ic_history_add_session(event.text.c_str(), directory.c_str());
            }
        }
        current.recalled = current.last;
    }
}

long ZshHistory::current_number() const {
    return current.last + (current.at_prompt ? 1 : 0);
}

const std::deque<ZshHistory::Event>& ZshHistory::events() const {
    trim();
    return current.events;
}

std::optional<std::string> ZshHistory::find(const std::string& key) const {
    long number = 0;
    if (!numeric_utils::parse_long_strict(key, number) || key != std::to_string(number)) {
        return {};
    }
    const auto& list = events();
    if (list.empty() || number < list.front().number || number > list.back().number) {
        return {};
    }
    return list[static_cast<size_t>(number - list.front().number)].text;
}

namespace {

bool read_event(std::istream& input, ZshHistory::Event& event, bool* extended = nullptr) {
    auto& text = event.text;
    if (!std::getline(input, text)) {
        return false;
    }
    event.imported = true;
    if (text.rfind("\\:", 0) == 0) {
        text.erase(0, 1);
    } else if (text.rfind(": ", 0) == 0) {
        const auto colon = text.find(':', 2);
        const auto end = text.find(';', 2);
        long started = 0;
        long duration = 0;
        const std::string_view line(text);
        if (end != std::string::npos && colon < end &&
            numeric_utils::parse_long_strict(line.substr(2, colon - 2), started) &&
            numeric_utils::parse_long_strict(line.substr(colon + 1, end - colon - 1), duration) &&
            started >= 0 && duration >= 0) {
            if (extended) {
                *extended = true;
            }
            event.started = static_cast<std::time_t>(started);
            event.duration = duration > started ? duration - started : duration;
            text.erase(0, end + 1);
        }
    }
    while (!text.empty() && text.back() == '\\') {
        std::string next;
        if (!std::getline(input, next)) {
            break;
        }
        text.back() = '\n';
        text += next;
    }
    const auto last = text.find_last_not_of(' ');
    if (last != std::string::npos && last + 1 < text.size() && text[last] == '\\') {
        text.pop_back();
    }
    return true;
}

void encode_event(std::string& out, const ZshHistory::Event& event, bool extended) {
    const auto& text = event.text;
    if (extended) {
        out += ": " + std::to_string(event.started) + ":" + std::to_string(event.duration) + ";";
    } else if (!text.empty() && text.front() == ':') {
        out += '\\';
    }
    for (const auto ch : text) {
        if (ch == '\n') {
            out += '\\';
        }
        out += ch;
    }
    const auto last = text.find_last_not_of(' ');
    if (last != std::string::npos && text[last] == '\\') {
        out += ' ';
    }
    out += '\n';
}

bool unchanged_file(const std::string& path, const struct stat& original) {
    struct stat now{};
    return stat(path.c_str(), &now) == 0 && original.st_dev == now.st_dev &&
           original.st_ino == now.st_ino && original.st_size == now.st_size;
}

// Lock the current inode. If another session replaced it while we waited, reopen the file.
int lock_history(const std::string& path, struct stat& info) {
    for (;;) {
        const int fd =
            open(path.c_str(), O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC | O_NONBLOCK, 0600);
        if (fd < 0) {
            return -1;
        }
        int result = 0;
        do {
            result = flock(fd, LOCK_EX);
        } while (result < 0 && errno == EINTR);
        if (result < 0 || fstat(fd, &info) < 0 || !S_ISREG(info.st_mode)) {
            close(fd);
            return -1;
        }
        struct stat now{};
        if (stat(path.c_str(), &now) != 0) {
            close(fd);
            return -1;
        }
        if (info.st_dev == now.st_dev && info.st_ino == now.st_ino) {
            return fd;
        }
        close(fd);
    }
}

bool replace_history(const std::string& path, const struct stat& info, std::string_view text) {
    if (info.st_uid != geteuid()) {
        return false;
    }
    std::string name = path + ".cjsh-XXXXXX";
    const int fd = mkstemp(name.data());
    if (fd < 0) {
        return false;
    }
    const bool written =
        fchmod(fd, info.st_mode & 0777) == 0 && !cjsh_filesystem::write_all(fd, text).is_error();
    if (close(fd) != 0 || !written || !unchanged_file(path, info) ||
        rename(name.c_str(), path.c_str()) != 0) {
        unlink(name.c_str());
        return false;
    }
    return true;
}

bool store_history(int fd, const std::string& path, const struct stat& info,
                   const std::string& text, bool append, size_t limit, size_t count) {
    if (!append) {
        return replace_history(path, info, text);
    }
    if (limit > 0 && info.st_size > 0) {
        std::ifstream file(path);
        if (!file) {
            return false;
        }
        // Trim the file on disk, including records from other writers.
        std::deque<ZshHistory::Event> previous;
        const bool extended = shell->get_shell_option(ShellOption::ExtendedHistory);
        bool rewrite = false;
        while (file.peek() != std::char_traits<char>::eof()) {
            ZshHistory::Event event{0, {}, {}};
            bool stamped = false;
            if (!read_event(file, event, &stamped)) {
                break;
            }
            rewrite = rewrite || stamped != extended;
            previous.push_back(std::move(event));
            if (previous.size() + count > limit) {
                previous.pop_front();
                rewrite = true;
            }
        }
        if (file.bad()) {
            return false;
        }
        if (rewrite) {
            std::string combined;
            for (const auto& line : previous) {
                encode_event(combined, line, extended);
            }
            combined += text;
            return replace_history(path, info, combined);
        }
    }
    return !cjsh_filesystem::write_all(fd, text).is_error();
}

}  // namespace

void ZshHistory::read_file(const std::string& path, bool unique) {
    std::error_code error;
    if (!config::history_enabled || !std::filesystem::is_regular_file(path, error)) {
        return;
    }
    std::ifstream input(path);
    for (;;) {
        Event event{0, {}, {}};
        if (!read_event(input, event)) {
            break;
        }
        if (!event.text.empty() &&
            (!unique ||
             std::none_of(current.events.begin(), current.events.end(),
                          [&](const Event& other) { return other.text == event.text; }))) {
            event.number = ++current.last;
            current.events.push_back(std::move(event));
            trim();
        }
    }
}

int ZshHistory::write_file(const std::string& path, bool append, bool incremental, WriteMode mode) {
    if (!config::interactive_mode || path.empty() || !config::history_enabled ||
        !config::history_persistence_enabled || SignalHandler::is_forked_child()) {
        return 0;
    }
    const auto save = history_limit("SAVEHIST", 0);
    const auto& list = events();
    if (list.empty() || (mode != WriteMode::Explicit && save == 0)) {
        return 0;
    }
    std::string text;
    size_t count = 0;
    const bool extended = shell->get_shell_option(ShellOption::ExtendedHistory);
    // Zsh allows 20 percent growth between incremental writes and trims again at exit.
    const bool fast =
        mode == WriteMode::Incremental && static_cast<size_t>(current.written) <= save + save / 5;
    const size_t limit = incremental && !fast ? save : 0;
    size_t first = limit > 0 && limit < list.size() ? list.size() - limit : 0;
    if (incremental && current.written >= list.front().number) {
        first = std::max(first, static_cast<size_t>(current.written - list.front().number + 1));
    }
    for (size_t i = first; i < list.size(); ++i) {
        const auto& event = list[i];
        if (incremental && (event.imported || event.skip_write)) {
            continue;
        }
        encode_event(text, event, extended);
        ++count;
    }
    if (text.empty() && append && (mode != WriteMode::Final || current.written == 0)) {
        return 0;
    }
    std::error_code error;
    const auto resolved = std::filesystem::weakly_canonical(path, error);
    struct stat info{};
    const int fd = error ? -1 : lock_history(resolved.string(), info);
    if (fd < 0) {
        return history_error("fc", path + ": cannot open history file");
    }
    const bool saved = store_history(fd, resolved.string(), info, text, append, limit, count);
    if (close(fd) != 0 || !saved) {
        return history_error("fc", path + ": cannot write history file");
    }
    if (incremental) {
        current.written = current.last;
    }
    return 0;
}

bool ZshHistory::writes_editor_file() const {
    const auto file = temporary() ? stack.front().file : parameter("HISTFILE");
    const auto size = temporary() ? stack.front().save : parameter("SAVEHIST");
    long limit = 0;
    if (!size || !numeric_utils::parse_long_strict(*size, limit) || limit <= 0 || !file ||
        file->empty()) {
        return false;
    }
    const auto path = cjsh_filesystem::normalize_override_path(*file);
    const auto& editor = cjsh_filesystem::g_cjsh_history_path();
    std::error_code error;
    return path == editor || std::filesystem::equivalent(path, editor, error);
}

int ZshHistory::save(bool final) {
    const bool append = !final || shell->get_shell_option(ShellOption::AppendHistory) ||
                        shell->get_shell_option(ShellOption::IncAppendHistory) ||
                        shell->get_shell_option(ShellOption::IncAppendHistoryTime);
    return write_file(cjsh_env::get_shell_variable_value("HISTFILE"), append, append,
                      final ? WriteMode::Final : WriteMode::Incremental);
}

void ZshHistory::save_at_exit() {
    if (config::interactive_mode && shell->get_shell_option(ShellOption::Rcs)) {
        while (!stack.empty()) {
            (void)pop();
        }
        (void)save(true);
    }
}

int ZshHistory::push(const std::vector<std::string>& args, size_t first,
                     std::optional<size_t> depth) {
    if (args.size() - first > 3) {
        return history_error("fc", "expected a file name and up to two sizes");
    }
    const auto file = parameter("HISTFILE");
    const auto size = parameter("HISTSIZE");
    const auto save = parameter("SAVEHIST");
    stack.push_back({std::move(current), file, size, save, depth});
    current = {};
    if (first == args.size()) {
        restore("HISTFILE", {});
        restore("HISTSIZE", "30");
        restore("SAVEHIST", "0");
    } else {
        restore("HISTFILE", args[first]);
        if (first + 1 < args.size()) {
            restore("HISTSIZE", args[first + 1]);
            restore("SAVEHIST", args.back());
        }
        read_file(args[first], false);
        current.written = current.last;
    }
    return 0;
}

int ZshHistory::pop() {
    if (stack.empty()) {
        return 1;
    }
    const int result = save(true);
    auto previous = std::move(stack.back());
    stack.pop_back();
    current = std::move(previous.context);
    restore("HISTFILE", previous.file);
    restore("HISTSIZE", previous.size);
    restore("SAVEHIST", previous.save);
    return result;
}

void ZshHistory::restore_scope(size_t depth) {
    while (!stack.empty() && stack.back().depth && *stack.back().depth >= depth) {
        (void)pop();
    }
}

std::optional<int> ZshHistory::command(const std::vector<std::string>& args, Shell& owner) {
    const auto& command_name = args.front();
    const bool history = command_name == "history";
    std::vector<BuiltinParsedShortOption> options;
    size_t first = 1;
    if (!builtin_parse_short_options_ex(
            args, first, command_name,
            [history](char flag) {
                const std::string_view allowed = history ? "nrmLidEfDt" : "lnrmapPRWAIesLidEfDt";
                return allowed.find(flag) != std::string_view::npos;
            },
            [](char flag) { return flag == 'm' || flag == 'e' || flag == 't'; }, options, true,
            false, {}, BuiltinOptionEnd::DashOrNumber)) {
        return 1;
    }
    std::string flags;
    std::optional<std::string> pattern;
    std::string time_format;
    bool replay = false;
    for (const auto& option : options) {
        flags += option.option;
        if (option.option == 'm') {
            pattern = option.value;
        } else if (option.option == 'e') {
            replay = option.value == "-";
        } else if (option.option == 't') {
            time_format = option.value.value_or("");
        } else if (option.option == 'i') {
            time_format = "%Y-%m-%d %H:%M";
        } else if (option.option == 'd') {
            time_format = "%H:%M";
        } else if (option.option == 'E') {
            time_format = "%d.%m.%Y %H:%M";
        } else if (option.option == 'f') {
            time_format = "%m/%d/%Y %H:%M";
        }
    }
    const auto has = [&](char flag) { return flags.find(flag) != std::string::npos; };
    if (has('p')) {
        std::optional<size_t> depth;
        if (has('a')) {
            depth = owner.get_interpreter()->get_variable_manager().function_scope_depth();
        }
        return push(args, first, depth);
    }
    if (has('P')) {
        return pop();
    }
    if (has('R') || has('W') || has('A')) {
        const std::string path =
            first < args.size() ? args[first] : cjsh_env::get_shell_variable_value("HISTFILE");
        if (has('R')) {
            read_file(path, has('I'));
            return 0;
        }
        return write_file(path, has('A'), has('I'), WriteMode::Explicit);
    }
    const bool list_only = history || has('l');
    if (!list_only && !replay && !has('s')) {
        return std::nullopt;
    }

    const auto& list = events();
    const long newest =
        !list_only || current.last == current.command ? current.last - 1 : current.last;
    const auto event_number = [&](const std::string& operand) -> std::optional<long> {
        long number = 0;
        if (numeric_utils::parse_long_strict(operand, number)) {
            if (number < 0) {
                number = std::max(0L, current.command + number);
            }
            return number;
        }
        for (auto it = list.rbegin(); it != list.rend(); ++it) {
            if (it->number < current_number() && it->text.rfind(operand, 0) == 0) {
                return it->number;
            }
        }
        return {};
    };
    std::vector<std::pair<std::string, std::string>> substitutions;
    while (first < args.size()) {
        const auto at = args[first].find('=');
        if (at == 0 || at == std::string::npos) {
            break;
        }
        substitutions.emplace_back(args[first].substr(0, at), args[first].substr(at + 1));
        ++first;
    }
    if (args.size() - first > 2) {
        return history_error(command_name, "expected up to two history events");
    }
    const auto fallback =
        list_only ? std::max(1L, current_number() - 16) : std::max(1L, current.command - 1);
    auto start = first < args.size() ? event_number(args[first]) : std::optional<long>{fallback};
    auto end = first + 1 < args.size() ? event_number(args[first + 1])
               : list_only             ? std::optional<long>{newest}
                                       : start;
    if (!start || !end || list.empty() || (*start > current.last && first + 1 == args.size())) {
        return history_error(command_name, "no such history event");
    }
    const bool descending = *start > *end;
    if (descending) {
        std::swap(start, end);
    }
    const bool reverse = descending != has('r');
    const long low = std::max(list.front().number, *start);
    // A reversed replay can include a synthetic last event, but never its own input line.
    const long ceiling = !list_only && descending && current.command == 0 ? current.last : newest;
    const long high = std::min(ceiling, *end);
    if (high < low || (!list_only && (*start > newest || (reverse && *start != high)))) {
        return history_error(command_name, "no such history event");
    }

    const PatternMatcher matcher;
    std::string commands;
    bool matched = false;
    bool replaced = substitutions.empty();
    for (long i = 0; i <= high - low; ++i) {
        const long number = reverse ? high - i : low + i;
        const auto& event = list[static_cast<size_t>(number - list.front().number)];
        auto text = event.text;
        if ((has('I') && event.imported) || (pattern && !matcher.matches_pattern(text, *pattern))) {
            continue;
        }
        for (const auto& [old_text, replacement] : substitutions) {
            size_t pos = 0;
            while ((pos = text.find(old_text, pos)) != std::string::npos) {
                text.replace(pos, old_text.size(), replacement);
                pos += replacement.size();
                replaced = true;
            }
        }
        matched = true;
        if (!list_only) {
            commands += text;
            commands += '\n';
            continue;
        }
        if (!has('n')) {
            std::cout << std::setw(5) << number << "  ";
        }
        if (!time_format.empty()) {
            std::cout << format_local_time(event.started, time_format).value_or("") << "  ";
        }
        if (has('D')) {
            std::cout << event.duration / 60 << ':' << std::setfill('0') << std::setw(2)
                      << event.duration % 60 << std::setfill(' ') << "  ";
        }
        std::cout << display_line(text) << '\n';
    }
    if (!matched) {
        return history_error(command_name, "no matching history events");
    }
    if (!replaced) {
        return history_error(command_name, "substitution failed");
    }
    if (list_only) {
        return 0;
    }
    if (config::interactive_mode) {
        const int status = owner.execute_dialect_hooks("zshaddhistory", {commands});
        if (status == 0 || status == 2) {
            add(commands.substr(0, commands.size() - 1));
            current.events.back().skip_write = status == 2;
        }
    }
    return owner.execute(commands);
}

std::unique_ptr<DialectHistory> config::make_zsh_history() {
    return std::make_unique<ZshHistory>();
}
