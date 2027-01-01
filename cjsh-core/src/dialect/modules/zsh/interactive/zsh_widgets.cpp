/*
  zsh_widgets.cpp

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

#include "zsh_editor.h"

#include <poll.h>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cwchar>
#include <cwctype>
#include <exception>
#include <iostream>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "dialect/modules/zsh/shell/zsh_modules.h"
#include "error_out.h"
#include "expansion_engine.h"
#include "interpreter.h"
#include "isocline/isocline.h"
#include "keybindings.h"
#include "keycodes.h"
#include "numeric_utils.h"
#include "pipeline_status_utils.h"
#include "prompt.h"
#include "shell.h"
#include "string_utils.h"
#include "variable_manager.h"

namespace {

std::string_view buffer() {
    const auto* line = ic_get_buffer();
    return line ? std::string_view(line) : std::string_view{};
}

size_t point() {
    size_t pos = 0;
    (void)ic_get_cursor_pos(&pos);
    return std::min(pos, buffer().size());
}

size_t byte_at(std::string_view text, size_t index) {
    if (index >= text.size()) {
        return text.size();
    }
    const auto offsets = string_utils::character_offsets(text);
    return offsets[std::min(index, offsets.size() - 1)];
}

void replace(const std::string& text, size_t pos) {
    (void)ic_set_buffer(text.c_str());
    (void)ic_set_cursor_pos(std::min(pos, text.size()));
}

bool queue_keys(std::string_view bytes) {
    return ic_prepend_raw_input(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size());
}

long key_timeout(Shell& owner) {
    long timeout = 40;
    const auto& variables = owner.get_interpreter()->get_variable_manager();
    (void)numeric_utils::parse_long_strict(variables.get_variable_value("KEYTIMEOUT"), timeout);
    return std::clamp(timeout, 0L, std::numeric_limits<long>::max() / 10) * 10;
}

// ZLE exposes every byte in KEYS, including the byte that ended an invalid character.
size_t read_character(std::string& sequence, std::string& character, Shell& owner) {
    std::mbstate_t state{};
    size_t count = 0;
    for (;;) {
        if (count == sequence.size()) {
            uint8_t byte = 0;
            if (!ic_read_continuation_byte(key_timeout(owner), &byte)) {
                break;
            }
            sequence += static_cast<char>(byte);
        }
        const auto length = std::mbrlen(sequence.data() + count, 1, &state);
        ++count;
        if (length == static_cast<size_t>(-1)) {
            break;
        }
        if (length != static_cast<size_t>(-2)) {
            character = sequence.substr(0, count);
            break;
        }
    }
    return count;
}

int move_line(long long count, bool up, std::optional<size_t>& column) {
    auto lines = up ? -count : count;
    const auto text = buffer();
    auto cursor = point();
    auto row = text.substr(0, cursor).rfind('\n') + 1;
    if (!column) {
        column = string_utils::character_count(text.substr(row, cursor - row));
    }
    if (lines == 0) {
        cursor = row + byte_at(text.substr(row, text.find('\n', row) - row), *column);
    }
    while (lines != 0) {
        if (lines < 0) {
            if (row == 0) {
                cursor = 0;
                break;
            }
            row = text.substr(0, row - 1).rfind('\n') + 1;
            ++lines;
        } else {
            const auto newline = text.find('\n', row);
            if (newline == std::string_view::npos) {
                if (lines != (up ? -count : count)) {
                    cursor = row;
                }
                break;
            }
            row = newline + 1;
            --lines;
        }
        cursor = row + byte_at(text.substr(row, text.find('\n', row) - row), *column);
    }
    (void)ic_set_cursor_pos(cursor);
    return static_cast<int>(up ? -lines : lines);
}

size_t word_position(std::string_view extra, bool backward, bool emacs, size_t steps) {
    const auto text = buffer();
    const auto offsets = string_utils::character_offsets(text);
    const auto word = [&](size_t index) {
        const auto ch = text.substr(offsets[index], offsets[index + 1] - offsets[index]);
        std::mbstate_t state{};
        wchar_t code = 0;
        return extra.find(ch) != std::string_view::npos ||
               (std::mbrtowc(&code, ch.data(), ch.size(), &state) == ch.size() &&
                std::iswalnum(static_cast<wint_t>(code)) != 0);
    };
    auto index = string_utils::character_count(text.substr(0, point()));
    for (size_t i = 0; i < steps; ++i) {
        if (backward) {
            if (index == 0) {
                break;
            }
            while (index && !word(index - 1)) {
                --index;
            }
            while (index && word(index - 1)) {
                --index;
            }
        } else {
            if (index + 1 >= offsets.size()) {
                break;
            }
            while (index + 1 < offsets.size() && word(index) != emacs) {
                ++index;
            }
            while (index + 1 < offsets.size() && word(index) == emacs) {
                ++index;
            }
        }
    }
    return offsets[index];
}

int action(const std::string& name) {
    static const std::map<std::string_view, ic_key_action_t> actions{
        {"transpose-chars", IC_KEY_ACTION_TRANSPOSE_CHARS},
        {"insert-last-word", IC_KEY_ACTION_YANK_LAST_ARG},
        {"up-line-or-history", IC_KEY_ACTION_CURSOR_UP},
        {"down-line-or-history", IC_KEY_ACTION_CURSOR_DOWN},
        {"up-history", IC_KEY_ACTION_HISTORY_PREV},
        {"down-history", IC_KEY_ACTION_HISTORY_NEXT},
        {"history-incremental-search-backward", IC_KEY_ACTION_HISTORY_SEARCH},
        {"clear-screen", IC_KEY_ACTION_CLEAR_SCREEN},
        {"undo", IC_KEY_ACTION_UNDO},
        {"redo", IC_KEY_ACTION_REDO},
    };
    const auto it = actions.find(name);
    return it != actions.end() && ic_execute_key_action(it->second) ? 0 : 1;
}

}  // namespace

bool ZshEditor::has_parameter(std::string_view name) const {
    // An unset numeric argument still hides a shell parameter with the same name.
    return active && (name == "NUMERIC" || !parameter_type(name).empty());
}

void ZshEditor::unset_numeric() {
    if (active) {
        active->numeric.reset();
    }
}

std::string_view ZshEditor::parameter_type(std::string_view name) const {
    if (!active) {
        return {};
    }
    if (name == "BUFFER" || name == "LBUFFER" || name == "RBUFFER" || name == "CUTBUFFER" ||
        name == "PREDISPLAY" || name == "POSTDISPLAY") {
        return "scalar-local-special";
    }
    if (name == "CURSOR" || name == "MARK" || name == "REGION_ACTIVE" || name == "YANK_START" ||
        name == "YANK_END" || (name == "NUMERIC" && active->numeric)) {
        return "integer-local-special";
    }
    if (name == "PENDING" || name == "KEYS_QUEUED_COUNT" || name == "ZLE_RECURSIVE" ||
        name == "YANK_ACTIVE" || name == "BUFFERLINES") {
        return "integer-local-readonly-special";
    }
    if (name == "WIDGET" || name == "WIDGETFUNC" || name == "KEYS" || name == "KEYMAP" ||
        name == "LASTWIDGET" || name == "CONTEXT" || name == "ZLE_STATE" || name == "PREBUFFER" ||
        name == "WIDGETSTYLE") {
        return "scalar-local-readonly-special";
    }
    return {};
}

std::optional<std::string> ZshEditor::value(std::string_view name) const {
    if (parameter_type(name).empty()) {
        return {};
    }
    if (name == "BUFFER") {
        return std::string(buffer());
    }
    if (name == "LBUFFER") {
        return std::string(buffer().substr(0, point()));
    }
    if (name == "RBUFFER") {
        return std::string(buffer().substr(point()));
    }
    if (name == "CURSOR") {
        return std::to_string(string_utils::character_count(buffer().substr(0, point())));
    }
    if (name == "MARK") {
        return std::to_string(mark);
    }
    if (name == "REGION_ACTIVE") {
        return region_active ? "1" : "0";
    }
    if (name == "CUTBUFFER") {
        return cut_buffer;
    }
    if (name == "PREDISPLAY" || name == "POSTDISPLAY") {
        const auto* text = ic_get_display_text(name == "PREDISPLAY");
        return text ? text : "";
    }
    if (name == "YANK_ACTIVE") {
        return std::to_string(yank_active);
    }
    if (name == "YANK_START" || name == "YANK_END") {
        return std::to_string(name == "YANK_START" ? yank_start : yank_end);
    }
    if (name == "PENDING") {
        return std::to_string(ic_pending_input_count());
    }
    if (name == "KEYS_QUEUED_COUNT") {
        return std::to_string(ic_prepended_input_count());
    }
    if (name == "BUFFERLINES") {
        return std::to_string(ic_input_rows());
    }
    if (name == "WIDGETSTYLE") {
        const auto widget = functions.find(active->name);
        return widget == functions.end() ? "" : widget->second.completion;
    }
    if (name == "NUMERIC") {
        return std::to_string(active->numeric.value_or(1));
    }
    if (name == "WIDGET") {
        return active->name;
    }
    if (name == "WIDGETFUNC") {
        return active->function;
    }
    if (name == "LASTWIDGET") {
        return last_widget;
    }
    if (name == "KEYS") {
        return active->keys;
    }
    if (name == "KEYMAP") {
        return keymap;
    }
    if (name == "ZLE_RECURSIVE") {
        return std::to_string(recursive_depth);
    }
    if (name == "CONTEXT") {
        return "start";
    }
    if (name == "PREBUFFER") {
        return "";
    }
    if (name == "ZLE_STATE") {
        return "globalhistory insert";
    }
    return "0";
}

bool ZshEditor::assign(std::string_view name, const std::string& text, bool append) {
    const std::string line(buffer());
    const auto pos = point();
    if (name == "BUFFER") {
        const auto next = append ? line + text : text;
        replace(next, byte_at(next, string_utils::character_count(line.substr(0, pos))));
    } else if (name == "LBUFFER") {
        const auto left = append ? line.substr(0, pos) + text : text;
        replace(left + line.substr(pos), left.size());
    } else if (name == "RBUFFER") {
        replace((append ? line : line.substr(0, pos)) + text, pos);
    } else if (name == "CUTBUFFER") {
        cut_buffer = append ? cut_buffer + text : text;
    } else if (name == "PREDISPLAY" || name == "POSTDISPLAY") {
        const auto next = append ? value(name).value_or("") + text : text;
        return ic_set_display_text(name == "PREDISPLAY", next.c_str());
    } else if (name == "MARK" || name == "CURSOR" || name == "NUMERIC" || name == "REGION_ACTIVE" ||
               name == "YANK_START" || name == "YANK_END") {
        long long number =
            text.empty() ? 0 : shell->get_interpreter()->evaluate_arithmetic_expression(text);
        if (append) {
            const auto previous =
                shell->get_interpreter()->evaluate_arithmetic_expression(value(name).value_or("1"));
            number = static_cast<long long>(static_cast<unsigned long long>(number) +
                                            static_cast<unsigned long long>(previous));
        }
        const auto index = static_cast<size_t>(std::max(0LL, number));
        if (name == "MARK") {
            mark = std::min(index, string_utils::character_count(line));
        } else if (name == "CURSOR") {
            (void)ic_set_cursor_pos(byte_at(line, index));
        } else if (name == "REGION_ACTIVE") {
            region_active = number != 0;
        } else if (name == "YANK_START") {
            yank_start = number;
        } else if (name == "YANK_END") {
            yank_end = number;
        } else {
            active->numeric = static_cast<int>(number);
        }
    } else {
        return false;
    }
    return true;
}

void ZshEditor::push(std::string line, size_t cursor) {
    lines.push_back({std::move(line), cursor});
}

std::optional<ZshEditor::SavedLine> ZshEditor::take_line() {
    if (lines.empty()) {
        return std::nullopt;
    }
    auto saved = std::move(lines.back());
    lines.pop_back();
    return saved;
}

std::optional<std::string> ZshEditor::pop_line() {
    if (auto saved = take_line()) {
        return std::move(saved->text);
    }
    return std::nullopt;
}

void ZshEditor::begin(Shell& owner) {
    if (editing) {
        return;
    }
    zsh_modules(owner).load_editor();
    if (maps.empty()) {
        reset_maps();
    }
    (void)widgets();
    editing = true;
    typed_character.clear();
    menu = {};
    for (const auto& handler : handlers) {
        if (!ic_monitor_fd(handler.fd, true)) {
            print_error({ErrorType::INVALID_ARGUMENT,
                         "zle",
                         "cannot monitor file descriptor " + std::to_string(handler.fd),
                         {}});
        }
    }
    keymap = "main";
    mark = 0;
    if (vi_recording) {
        vi_change.clear();
        vi_recording = false;
    }
    yank_start = 0;
    yank_end = 0;
    region_active = false;
    yank_active = 0;
    last_kill = false;
    column.reset();
    argument.reset();
    if (auto saved = take_line()) {
        replace(saved->text, saved->cursor);
    }
    if (functions.count("zle-line-init")) {
        (void)invoke("zle-line-init", owner);
    }
}

void ZshEditor::finish(Shell& owner) {
    if (!pending_widget.empty()) {
        last_widget = std::exchange(pending_widget, {});
    }
    if (functions.count("zle-line-finish")) {
        (void)invoke("zle-line-finish", owner);
    }
    for (const auto& handler : handlers) {
        (void)ic_monitor_fd(handler.fd, false);
    }
    editing = false;
}

bool ZshEditor::handle_descriptor(Shell& owner) {
    if (!editing || handlers.empty()) {
        return false;
    }
    short events = 0;
    const int fd = ic_take_ready_fd(&events);
    if (fd < 0) {
        return false;
    }
    const auto it = std::find_if(handlers.begin(), handlers.end(),
                                 [fd](const auto& item) { return item.fd == fd; });
    if (it == handlers.end() || (events & POLLNVAL)) {
        (void)ic_monitor_fd(fd, false);
        return false;
    }

    // Keep the registration for -FL. Wait for a replacement or the next edit
    // before polling a descriptor that has no callable handler.
    const auto widget = functions.find(it->name);
    if (it->widget && widget == functions.end()) {
        (void)ic_monitor_fd(fd, false);
        return false;
    }
    if ((!it->widget || (!widget->second.builtin && widget->second.completion.empty())) &&
        !owner.get_interpreter()->has_function(it->widget ? widget->second.function : it->name)) {
        (void)ic_monitor_fd(fd, false);
        return false;
    }

    std::vector<std::string> arguments{std::to_string(fd)};
    if (!(events & POLLIN)) {
        arguments.emplace_back(events & POLLHUP ? "hup" : "err");
    }
    if (it->widget) {
        if (!pending_widget.empty()) {
            last_widget = std::exchange(pending_widget, {});
        }
        last_keys.clear();
        typed_character.clear();
        // Copy the name because the widget can remove its own descriptor.
        (void)invoke(std::string(it->name), owner, arguments);
        // A nested edit leaves its final key in the interrupted key sequence.
        if (!last_keys.empty()) {
            key_prefix = std::exchange(last_keys, {});
        }
        return true;
    }

    const pipeline_status_utils::ScopedStatus saved_status;
    arguments.insert(arguments.begin(), it->name);
    const bool restore = ic_set_readline_widget_mode(true);
    try {
        (void)owner.get_interpreter()->invoke_function(arguments);
        std::cout.flush();
        std::cerr.flush();
    } catch (const std::exception& error) {
        print_error({ErrorType::INVALID_ARGUMENT, "zle", error.what(), {}});
    }
    if (restore) {
        (void)ic_set_readline_widget_mode(false);
    }
    refresh();
    return true;
}

void ZshEditor::select_keymap(std::string name, Shell& owner) {
    if (keymap != name) {
        const auto previous = std::exchange(keymap, std::move(name));
        if (functions.count("zle-keymap-select")) {
            (void)invoke("zle-keymap-select", owner, {previous});
        }
    }
}

void ZshEditor::mode_changed(Shell& owner) {
    const bool normal = ic_get_vi_mode() == IC_VI_MODE_NORMAL;
    if (normal) {
        vi_recording = false;
    }
    select_keymap(normal ? "vicmd" : "main", owner);
}

bool ZshEditor::handle_key(std::uint32_t key, Shell& owner) {
    typed_character.clear();
    if (!pending_widget.empty()) {
        last_widget = std::exchange(pending_widget, {});
    }
    if (key == IC_KEY_EVENT_INTERRUPT) {
        key_prefix.clear();
        last_keys.clear();
        return ic_request_interrupt();
    }
    if (key == IC_KEY_PASTE_END) {
        last_widget = "bracketed-paste";
        return false;
    }
    if (keymap == "vicmd") {
        const auto pos = point();
        const auto line = buffer();
        if (pos > 0 && line[pos - 1] != '\n' && (pos == line.size() || line[pos] == '\n')) {
            const auto index = string_utils::character_count(line.substr(0, pos));
            (void)ic_set_cursor_pos(byte_at(line, index - 1));
        }
    }
    const auto found = maps.find(keymap);
    if (found == maps.end()) {
        return false;
    }
    const auto& bindings = found->second->bindings;
    size_t size = 0;
    const char* bytes = ic_key_bytes(&size);
    if (!bytes || size == 0 ||
        (IC_KEY_NO_MODS(key) >= IC_KEY_EVENT_BASE && key != IC_KEY_EVENT_DEVICE_STATUS)) {
        return false;
    }
    auto sequence = std::exchange(key_prefix, {});
    const bool prefixed = !sequence.empty();
    const size_t initial = prefixed ? sequence.size() + 1 : size;
    sequence.append(bytes, size);
    const bool multibyte =
        !prefixed && static_cast<unsigned char>(sequence.front()) >= 0x80 && MB_CUR_MAX > 1;
    auto matched = multibyte ? bindings.find(sequence.substr(0, 1)) : bindings.end();
    for (;;) {
        bool more = false;
        for (auto it = bindings.lower_bound(sequence); it != bindings.end(); ++it) {
            if (it->first.compare(0, sequence.size(), sequence) != 0) {
                break;
            }
            if (it->first.size() > 1 && !it->second.macro && it->second.target == "undefined-key") {
                continue;
            }
            if (it->first.size() == sequence.size()) {
                matched = it;
            } else {
                const auto widget = functions.find(it->second.target);
                if (it->second.custom || (widget != functions.end() && !widget->second.builtin)) {
                    more = true;
                    break;
                }
            }
        }
        if (!more) {
            break;
        }
        ic_keycode_t next = IC_KEY_NONE;
        if (!ic_read_next_key_timeout(key_timeout(owner), &next) || next == IC_KEY_NONE) {
            break;
        }
        bytes = ic_key_bytes(&size);
        if (!bytes || !size) {
            (void)ic_push_key_sequence(&next, 1);
            break;
        }
        sequence.append(bytes, size);
    }
    size_t consumed = matched == bindings.end() ? initial : matched->first.size();
    const bool insert_byte = multibyte && matched != bindings.end() && !matched->second.macro &&
                             matched->second.target == "self-insert";
    if (insert_byte && sequence.size() == initial) {
        consumed = read_character(sequence, typed_character, owner);
        if (typed_character.empty()) {
            typed_character = "?";
        }
    }
    if (sequence.size() > consumed) {
        (void)queue_keys(std::string_view(sequence).substr(consumed));
    }
    if (matched == bindings.end()) {
        macro_depth = 0;
        if (prefixed || key == IC_KEY_CTRL_C) {
            last_keys = sequence.substr(0, consumed);
            (void)invoke("undefined-key", owner);
            return true;
        }
        if (key >= 32 && key <= IC_KEY_UNICODE_MAX) {
            const auto byte = bindings.find(sequence.substr(0, 1));
            if (byte == bindings.end() || byte->second.target == "undefined-key") {
                last_widget = "undefined-key";
                return true;
            }
            last_widget = "self-insert";
        }
        return key == IC_KEY_EVENT_DEVICE_STATUS;
    }
    // A widget can change its own binding or replace the active keymap.
    const auto binding = matched->second;
    last_keys = sequence.substr(0, consumed);
    if (!binding.macro && binding.target == "self-insert" && !multibyte) {
        typed_character = last_keys.front();
    }
    if (binding.macro && binding.custom) {
        if (++macro_depth <= 20 && !binding.target.empty()) {
            (void)queue_keys(binding.target);
        }
        return true;
    }
    if (vi_recording) {
        vi_change += last_keys;
    }
    macro_depth = 0;
    const auto widget = functions.find(binding.target);
    const auto& target = binding.target;
    if (widget != functions.end() && widget->second.builtin &&
        (target == "digit-argument" || target == "neg-argument")) {
        if (target == "neg-argument") {
            argument = argument && *argument < 0 ? 1 : -1;
        } else if (last_keys.back() >= '0' && last_keys.back() <= '9') {
            const auto sign = argument && *argument < 0 ? -1 : 1;
            const auto digits = last_widget == "neg-argument" ? 0 : argument.value_or(0);
            const auto value = 10LL * digits + sign * (last_keys.back() - '0');
            if (std::abs(value) <= std::numeric_limits<int>::max()) {
                argument = static_cast<int>(value);
            }
        }
        last_widget = target;
        return true;
    }
    auto numeric = std::exchange(argument, {});
    const bool edit =
        (insert_byte && (initial == 1 || typed_character != last_keys)) ||
        (target == "accept-line" && key == IC_KEY_LINEFEED) || target == "vi-repeat-change" ||
        target == "forward-char" || target == "backward-char" || target == "forward-word" ||
        target == "backward-word" || target == "kill-word" || target == "backward-kill-word" ||
        target == "set-mark-command" || target == "exchange-point-and-mark" ||
        target == "kill-line" || target == "backward-kill-line" || target == "kill-whole-line" ||
        target == "kill-buffer" || target == "yank";
    if (!binding.custom &&
        (widget == functions.end() ||
         (widget->second.builtin && widget->second.function == target && !numeric && !edit))) {
        // A keymap hook sees the previous widget until the editor completes this key.
        pending_widget = binding.target;
        column.reset();
        last_kill = false;
        yank_active = 0;
        return false;
    }
    (void)invoke(binding.target, owner, {}, true, &numeric);
    return true;
}

int ZshEditor::invoke(const std::string& name, Shell& owner,
                      const std::vector<std::string>& arguments, bool own_name,
                      std::optional<int>* numeric, bool no_last) {
    const auto it = functions.find(name);
    if (it == functions.end() || depth >= 128) {
        return 1;
    }
    const Widget widget = it->second;
    const pipeline_status_utils::ScopedStatus saved_status;
    auto* previous = active;
    std::optional<int> initial;
    auto& count = numeric ? *numeric : previous ? previous->numeric : initial;
    const bool nested = previous && !own_name;
    Frame frame{nested ? previous->name : name, nested ? previous->function : widget.function,
                nested ? previous->keys : last_keys, count};
    active = &frame;
    ++depth;
    const bool restore = !previous && !widget.builtin && ic_set_readline_widget_mode(true);
    int result = 1;
    try {
        if (widget.builtin) {
            result = run_builtin(widget.function, owner);
        } else if (!widget.completion.empty()) {
            result = complete(widget, owner);
        } else if (owner.get_interpreter()->has_function(widget.function)) {
            std::vector<std::string> args{widget.function};
            args.insert(args.end(), arguments.begin(), arguments.end());
            result = owner.get_interpreter()->invoke_function(args);
            std::cout.flush();
            std::cerr.flush();
        } else {
            print_error(
                {ErrorType::INVALID_ARGUMENT, "zle", widget.function + ": no such function", {}});
        }
    } catch (const std::exception& error) {
        print_error({ErrorType::INVALID_ARGUMENT, "zle", error.what(), {}});
    }
    if (!widget.builtin) {
        last_kill = frame.kill;
        yank_active = frame.yank;
        if (frame.vi_change) {
            vi_recording = keymap != "vicmd";
        }
    }
    if (widget.builtin && widget.function == "recursive-edit" && previous) {
        previous->keys = last_keys;
    }
    if (!no_last && widget.function != "reset-prompt") {
        last_widget = name;
    }
    if (restore) {
        (void)ic_set_readline_widget_mode(false);
    }
    if (!previous) {
        refresh();
    }
    --depth;
    active = previous;
    return result;
}

void ZshEditor::refresh() {
    for (const auto& message : messages) {
        (void)ic_queue_notification(message.c_str());
    }
    messages.clear();
    if (refresh_prompt || refresh_line) {
        const bool reset = std::exchange(refresh_prompt, false);
        refresh_line = false;
        if (reset) {
            left_prompt = prompt::render_primary_prompt();
            right_prompt = prompt::render_right_prompt();
            prompt::set_live_prompt_baseline(left_prompt, right_prompt);
        }
        (void)ic_current_loop_reset(nullptr, reset ? left_prompt.c_str() : nullptr,
                                    reset ? right_prompt.c_str() : nullptr);
    }
}

void ZshEditor::erase(size_t first, size_t end, bool kill, bool backward) {
    if (end <= first) {
        return;
    }
    const auto text = buffer();
    const auto removed = text.substr(first, end - first);
    if (kill) {
        if (!last_kill) {
            cut_buffer = removed;
        } else if (backward) {
            cut_buffer.insert(0, removed);
        } else {
            cut_buffer.append(removed);
        }
        last_kill = true;
    }
    const auto start = string_utils::character_count(text.substr(0, first));
    if (mark > start) {
        mark -= std::min(mark - start, string_utils::character_count(removed));
    }
    replace(std::string(text).erase(first, end - first), first);
    region_active = false;
}

int ZshEditor::insert(const std::string& text, long long count) {
    const auto copies = static_cast<size_t>(std::abs(count));
    if (text.empty() || copies == 0) {
        return 0;
    }
    if (copies > ExpansionEngine::MAX_EXPANSION_SIZE / text.size()) {
        return 1;
    }
    std::string added;
    added.reserve(copies * text.size());
    for (size_t i = 0; i < copies; ++i) {
        added += text;
    }
    const auto pos = point();
    if (mark > string_utils::character_count(buffer().substr(0, pos))) {
        mark += copies * string_utils::character_count(text);
    }
    replace(std::string(buffer()).insert(pos, added), count < 0 ? pos : pos + added.size());
    region_active = false;
    return 0;
}

int ZshEditor::run_builtin(const std::string& name, Shell& owner) {
    const long long count = active->numeric.value_or(1);
    const auto repeats = static_cast<size_t>(std::abs(count));
    yank_active = name == "yank" ? 1 : 0;
    if (name != "kill-region" && name != "kill-whole-line" && name != "kill-buffer" &&
        name != "kill-line" && name != "backward-kill-line" && name != "kill-word" &&
        name != "backward-kill-word") {
        last_kill = false;
    }
    if (name == "up-line" || name == "down-line") {
        return move_line(count, name == "up-line", column);
    }
    column.reset();
    if (name == "expand-or-complete" || name == "complete-word" || name == "menu-complete" ||
        name == "list-choices" || name == "expand-or-complete-prefix" ||
        name == "menu-expand-or-complete" || name == "reverse-menu-complete") {
        return native_completion();
    }
    if (name == "recursive-edit") {
        // A key in the inner editor starts its own widget invocation.
        auto* outer = std::exchange(active, nullptr);
        ++recursive_depth;
        const auto result = ic_recursive_edit();
        --recursive_depth;
        active = outer;
        pending_widget.clear();
        if (result == IC_READLINE_DISPOSITION_EOF) {
            last_keys = "\x04";
            return 0;
        }
        return result == IC_READLINE_DISPOSITION_SUBMIT ? 0 : 1;
    }
    if (name == "send-break") {
        if (ic_request_interrupt()) {
            owner.get_interpreter()->control_flow_state().request_return(1);
        }
        return 1;
    }
    if (name == "accept-line") {
        return ic_request_submit() ? 0 : 1;
    }
    if (name == "reset-prompt") {
        refresh_prompt = true;
        return 0;
    }
    if (name == "redisplay") {
        refresh_line = true;
        return 0;
    }
    if (name == "forward-word" || name == "backward-word" || name == "emacs-forward-word" ||
        name == "emacs-backward-word" || name == "kill-word" || name == "backward-kill-word" ||
        name == "delete-word" || name == "backward-delete-word") {
        const bool backward = (name.find("backward") != std::string::npos) != (count < 0);
        const bool kill = name.find("kill") != std::string::npos;
        const bool remove = kill || name.find("delete") != std::string::npos;
        const auto& vm = owner.get_interpreter()->get_variable_manager();
        const auto next = word_position(vm.get_variable_value("WORDCHARS"), backward,
                                        remove || name.rfind("emacs-", 0) == 0, repeats);
        if (remove) {
            const auto pos = point();
            erase(std::min(pos, next), std::max(pos, next), kill, backward);
            return 0;
        }
        return ic_set_cursor_pos(next) ? 0 : 1;
    }
    if (name == "forward-char" || name == "backward-char" || name == "delete-char" ||
        name == "backward-delete-char") {
        const auto pos = point();
        const auto chars = string_utils::character_offsets(buffer());
        const auto index =
            static_cast<size_t>(std::lower_bound(chars.begin(), chars.end(), pos) - chars.begin());
        const bool backward = (name.rfind("backward-", 0) == 0) != (count < 0);
        const auto available = backward ? index : chars.size() - 1 - index;
        const auto steps = std::min(repeats, available);
        const auto next = chars[backward ? index - steps : index + steps];
        if (name == "forward-char" || name == "backward-char") {
            return ic_set_cursor_pos(next) ? 0 : 1;
        }
        if (!backward && repeats > available) {
            (void)ic_set_cursor_pos(next);
            return 1;
        }
        erase(std::min(pos, next), std::max(pos, next), false, backward);
        return 0;
    }
    if (name == "beginning-of-line" || name == "end-of-line" || name == "kill-line" ||
        name == "backward-kill-line") {
        const bool kill = name == "kill-line" || name == "backward-kill-line";
        const bool backward =
            (name == "beginning-of-line" || name == "backward-kill-line") != (count < 0);
        const auto text = buffer();
        const auto start = point();
        auto pos = start;
        for (size_t i = 0; i < repeats; ++i) {
            if (backward) {
                if (pos == 0) {
                    break;
                }
                if (text[pos - 1] == '\n') {
                    --pos;
                    if (kill) {
                        continue;
                    }
                }
                pos = text.substr(0, pos).rfind('\n') + 1;
            } else {
                if (pos == text.size()) {
                    break;
                }
                if (text[pos] == '\n') {
                    ++pos;
                    if (kill) {
                        continue;
                    }
                }
                pos = std::min(text.find('\n', pos), text.size());
            }
        }
        if (kill) {
            erase(std::min(start, pos), std::max(start, pos), true, backward);
            return 0;
        }
        return ic_set_cursor_pos(pos) ? 0 : 1;
    }
    if (name == "set-mark-command") {
        mark = string_utils::character_count(buffer().substr(0, point()));
        region_active = true;
        return 0;
    }
    if (name == "exchange-point-and-mark") {
        region_active = true;
        const auto previous =
            std::exchange(mark, string_utils::character_count(buffer().substr(0, point())));
        return ic_set_cursor_pos(byte_at(buffer(), previous)) ? 0 : 1;
    }
    if (name == "deactivate-region") {
        region_active = false;
        return 0;
    }
    if (name == "kill-region" || name == "copy-region-as-kill") {
        const auto pos = point();
        const auto other = byte_at(buffer(), mark);
        const auto first = std::min(pos, other);
        const auto end = std::max(pos, other);
        if (name == "kill-region") {
            erase(first, end, true, other < pos);
        } else if (first != end) {
            cut_buffer = buffer().substr(first, end - first);
        }
        return 0;
    }
    if (name == "yank") {
        if (cut_buffer.empty() || count < 0) {
            return 1;
        }
        mark = string_utils::character_count(buffer().substr(0, point()));
        yank_start = static_cast<long long>(mark);
        const auto result = insert(cut_buffer, count);
        if (count && result == 0) {
            yank_end =
                static_cast<long long>(string_utils::character_count(buffer().substr(0, point())));
        }
        return result;
    }
    if (name == "push-line" || name == "push-input" || name == "push-line-or-edit") {
        push(std::string(buffer()), point());
        replace({}, 0);
        return 0;
    }
    if (name == "get-line") {
        auto saved = pop_line();
        if (!saved) {
            return 1;
        }
        std::string text(buffer());
        const auto pos = point();
        text.insert(pos, *saved);
        replace(text, pos + saved->size());
        return 0;
    }
    if (name == "vi-fetch-history") {
        const auto& variables = owner.get_interpreter()->get_variable_manager();
        const auto event = "history[" + std::to_string(active->numeric.value_or(1)) + "]";
        if (!variables.variable_is_set(event)) {
            return 1;
        }
        const auto line = variables.get_variable_value(event);
        replace(line, line.size());
        return 0;
    }
    if (name == "magic-space") {
        return insert(" ", count);
    }
    if (name == "self-insert") {
        if (typed_character.empty() && !active->keys.empty()) {
            std::string sequence(1, active->keys.back());
            if (MB_CUR_MAX == 1 || static_cast<unsigned char>(sequence.front()) < 0x80) {
                typed_character = sequence;
            } else {
                (void)read_character(sequence, typed_character, owner);
                if (typed_character.empty()) {
                    return 1;
                }
            }
        }
        return insert(typed_character, count);
    }
    if (name == "kill-buffer") {
        erase(0, buffer().size(), true, false);
        return 0;
    }
    if (name == "kill-whole-line") {
        if (count < 0) {
            return 1;
        }
        auto first = buffer().substr(0, point()).rfind('\n') + 1;
        for (size_t i = 0; i < repeats && first < buffer().size(); ++i) {
            const auto newline = buffer().find('\n', first);
            const auto end = newline == std::string_view::npos ? buffer().size() : newline + 1;
            if (i > 0) {
                last_kill = false;
            }
            erase(first, end, true, false);
        }
        return 0;
    }
    if (name == "vi-repeat-change") {
        // Replay the keys so a new binding takes effect.
        if (vi_recording || vi_change.empty() || vi_change == active->keys ||
            !queue_keys(vi_change)) {
            return 1;
        }
        argument = active->numeric ? active->numeric : vi_argument;
        return 0;
    }
    if (name == "vi-cmd-mode" || name == "vi-insert") {
        const bool normal = name == "vi-cmd-mode";
        if (normal) {
            vi_recording = false;
            const auto pos = point();
            if (pos > 0 && buffer()[pos - 1] != '\n') {
                const auto index = string_utils::character_count(buffer().substr(0, pos));
                (void)ic_set_cursor_pos(byte_at(buffer(), index - 1));
            }
        }
        if (ic_vi_mode_is_enabled()) {
            (void)ic_set_vi_mode(normal ? IC_VI_MODE_NORMAL : IC_VI_MODE_INSERT);
        }
        select_keymap(normal ? "vicmd" : "main", owner);
        return 0;
    }
    if (name == "undefined-key" || name == "beep") {
        return 1;
    }
    return action(name);
}

int ZshEditor::dispatch(const std::vector<std::string>& args, Shell& owner) {
    const auto& name = args[1];
    if (name == "-I") {
        refresh_line = true;
        return 0;
    }
    if (name == "-f") {
        if (!active || args.size() < 3) {
            return 1;
        }
        for (size_t i = 2; i < args.size(); ++i) {
            if (args[i] == "kill") {
                active->kill = true;
            } else if (args[i] == "yank") {
                active->yank = 2;
            } else if (args[i] == "yankbefore") {
                active->yank = std::max(active->yank, 1);
            } else if (args[i] == "vichange") {
                if (keymap == "vicmd") {
                    vi_change = active->keys;
                    vi_argument = active->numeric;
                    active->vi_change = true;
                }
            } else {
                return 1;
            }
        }
        return 0;
    }
    if (name == "-R" || name == "-M" || name == "-U") {
        size_t first = 2;
        if (name == "-R" && first < args.size() && args[first] == "-c") {
            ++first;
        }
        if (first < args.size() && args[first] == "--") {
            ++first;
        }
        if (name != "-R" && args.size() - first != 1) {
            return 1;
        }
        if (name == "-U") {
            return queue_keys(args[first]) ? 0 : 1;
        }
        if (name == "-R") {
            std::string status;
            for (; first < args.size(); ++first) {
                if (!status.empty()) {
                    status += '\n';
                }
                status += args[first];
            }
            return ic_redraw_input(status.c_str()) ? 0 : 1;
        }
        if (!ic_queue_notification(args[first].c_str())) {
            messages.push_back(args[first]);
        }
        refresh_line = true;
        return 0;
    }
    if (name == "-K") {
        if (args.size() != 3 || !maps.count(args[2])) {
            return 1;
        }
        select_keymap(args[2], owner);
        return 0;
    }
    bool own_name = false;
    bool no_last = false;
    bool local_count = false;
    std::optional<std::string> map;
    std::optional<int> numeric;
    size_t first = 2;
    while (first < args.size() && args[first].size() > 1 && args[first].front() == '-') {
        const auto& option = args[first++];
        if (option == "--") {
            break;
        }
        for (size_t i = 1; i < option.size(); ++i) {
            if (option[i] == 'w') {
                own_name = true;
            } else if (option[i] == 'N') {
                local_count = true;
                numeric.reset();
            } else if (first >= args.size() || i + 1 != option.size()) {
                return 1;
            } else if (option[i] == 'n') {
                const long number = std::strtol(args[first++].c_str(), nullptr, 10);
                numeric = static_cast<int>(std::clamp<long>(number, std::numeric_limits<int>::min(),
                                                            std::numeric_limits<int>::max()));
                local_count = true;
            } else if (option[i] == 'K' && maps.count(args[first])) {
                map = args[first++];
            } else if (option[i] == 'f' && args[first] == "nolast") {
                ++first;
                no_last = true;
            } else {
                return 1;
            }
        }
    }
    if (map) {
        const auto previous = keymap;
        select_keymap(*map, owner);
        map = previous;
    }
    const int result =
        invoke(name, owner, {args.begin() + static_cast<std::ptrdiff_t>(first), args.end()},
               own_name, local_count ? &numeric : nullptr, no_last);
    if (map) {
        select_keymap(*map, owner);
    }
    return result;
}
