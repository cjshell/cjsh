/*
  zsh_editor.cpp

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
#include "dialect_services.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <iostream>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "dialect/modules/zsh/shell/zsh_modules.h"
#include "error_out.h"
#include "isocline/isocline.h"
#include "numeric_utils.h"
#include "shell.h"
#include "shell_env.h"

namespace {

constexpr const char* builtin_names = R"ZLE(
accept-and-hold accept-and-infer-next-history accept-and-menu-complete accept-line
accept-line-and-down-history accept-search argument-base auto-suffix-remove auto-suffix-retain
backward-char backward-delete-char backward-delete-word backward-kill-line backward-kill-word
backward-word beep beginning-of-buffer-or-history beginning-of-history beginning-of-line
beginning-of-line-hist bracketed-paste capitalize-word clear-screen complete-word
copy-prev-shell-word copy-prev-word copy-region-as-kill deactivate-region delete-char
delete-char-or-list delete-word describe-key-briefly digit-argument down-case-word
down-history down-line down-line-or-history down-line-or-search emacs-backward-word
emacs-forward-word end-of-buffer-or-history end-of-history end-of-line end-of-line-hist
end-of-list exchange-point-and-mark execute-last-named-cmd execute-named-cmd expand-cmd-path
expand-history expand-or-complete expand-or-complete-prefix expand-word forward-char
forward-word get-line gosmacs-transpose-chars history-beginning-search-backward
history-beginning-search-forward history-incremental-pattern-search-backward
history-incremental-pattern-search-forward history-incremental-search-backward
history-incremental-search-forward history-search-backward history-search-forward
infer-next-history insert-last-word kill-buffer kill-line kill-region kill-whole-line
kill-word list-choices list-expand magic-space menu-complete menu-expand-or-complete
neg-argument overwrite-mode pound-insert push-input push-line push-line-or-edit
put-replace-selection quote-line quote-region quoted-insert read-command recursive-edit
redisplay redo reset-prompt reverse-menu-complete run-help select-a-blank-word
select-a-shell-word select-a-word select-in-blank-word select-in-shell-word select-in-word
self-insert self-insert-unmeta send-break set-local-history set-mark-command spell-word
split-undo transpose-chars transpose-words undefined-key undo universal-argument up-case-word
up-history up-line up-line-or-history up-line-or-search vi-add-eol vi-add-next
vi-backward-blank-word vi-backward-blank-word-end vi-backward-char vi-backward-delete-char
vi-backward-kill-word vi-backward-word vi-backward-word-end vi-beginning-of-line
vi-caps-lock-panic vi-change vi-change-eol vi-change-whole-line vi-cmd-mode vi-delete
vi-delete-char vi-digit-or-beginning-of-line vi-down-case vi-down-line-or-history
vi-end-of-line vi-fetch-history vi-find-next-char vi-find-next-char-skip vi-find-prev-char
vi-find-prev-char-skip vi-first-non-blank vi-forward-blank-word vi-forward-blank-word-end
vi-forward-char vi-forward-word vi-forward-word-end vi-goto-column vi-goto-mark
vi-goto-mark-line vi-history-search-backward vi-history-search-forward vi-indent vi-insert
vi-insert-bol vi-join vi-kill-eol vi-kill-line vi-match-bracket vi-open-line-above
vi-open-line-below vi-oper-swap-case vi-pound-insert vi-put-after vi-put-before
vi-quoted-insert vi-repeat-change vi-repeat-find vi-repeat-search vi-replace vi-replace-chars
vi-rev-repeat-find vi-rev-repeat-search vi-set-buffer vi-set-mark vi-substitute vi-swap-case
vi-undo-change vi-unindent vi-up-case vi-up-line-or-history vi-yank vi-yank-eol
vi-yank-whole-line visual-line-mode visual-mode what-cursor-position where-is which-command
yank yank-pop
)ZLE";

int zle_error(const std::string& message) {
    print_error({ErrorType::INVALID_ARGUMENT, "zle", message, {}});
    return 1;
}

bool completion_widget(std::string_view name) {
    if (!name.empty() && name.front() == '.') {
        name.remove_prefix(1);
    }
    constexpr std::array<std::string_view, 7> names{
        "complete-word", "expand-or-complete",      "expand-or-complete-prefix", "list-choices",
        "menu-complete", "menu-expand-or-complete", "reverse-menu-complete"};
    return std::find(names.begin(), names.end(), name) != names.end();
}

}  // namespace

std::string ZshEditor::Widget::describe() const {
    if (builtin) {
        return "builtin";
    }
    return completion.empty() ? "user:" + function : "completion:" + completion + ":" + function;
}

const std::map<std::string, ZshEditor::Widget>& ZshEditor::widgets() {
    if (functions.empty()) {
        std::istringstream names(builtin_names);
        std::string name;
        while (names >> name) {
            const Widget widget{name, {}, true};
            functions.emplace(name, widget);
            functions.emplace("." + name, widget);
        }
    }
    return functions;
}

int ZshEditor::list_widgets(const std::vector<std::string>& args, size_t first, bool all,
                            bool commands) {
    const auto show = [&](const std::string& name, const Widget& widget) {
        if (commands && (!all || first != args.size())) {
            if (widget.builtin) {
                return;
            }
            std::cout << (widget.completion.empty() ? "zle -N " : "zle -C ");
            if (!name.empty() && name.front() == '-') {
                std::cout << "-- ";
            }
            std::cout << cjsh_env::quote_reusable_value(name);
            if (widget.completion.empty()) {
                if (name != widget.function) {
                    std::cout << ' ' << cjsh_env::quote_reusable_value(widget.function);
                }
            } else {
                std::cout << ' ' << widget.completion << ' '
                          << cjsh_env::quote_reusable_value(widget.function);
            }
            std::cout << '\n';
        } else if (first == args.size()) {
            std::cout << name;
            if (!all && !widget.completion.empty()) {
                std::cout << " -C " << widget.completion << ' ' << widget.function;
            } else if (!all && widget.function != name) {
                std::cout << " (" << widget.function << ')';
            }
            std::cout << '\n';
        }
    };
    if (first == args.size()) {
        for (const auto& [name, widget] : functions) {
            if (all || !widget.builtin) {
                show(name, widget);
            }
        }
    } else {
        for (size_t index = first; index < args.size(); ++index) {
            const auto it = functions.find(args[index]);
            if (it == functions.end() || (!all && it->second.builtin)) {
                return 1;
            }
            show(it->first, it->second);
        }
    }
    return 0;
}

int ZshEditor::watch_descriptor(const std::vector<std::string>& args) {
    bool list = false;
    bool widget = false;
    size_t i = 1;
    for (; i < args.size() && args[i].size() > 1 && args[i].front() == '-'; ++i) {
        if (args[i] == "--") {
            ++i;
            break;
        }
        if (args[i].find_first_not_of("FwL", 1) != std::string::npos) {
            return zle_error("invalid option for -F");
        }
        list |= args[i].find('L') != std::string::npos;
        widget |= args[i].find('w') != std::string::npos;
    }
    if (args.size() - i > (list ? 1U : 2U)) {
        return zle_error("too many arguments for -F");
    }
    int fd = -1;
    if (i < args.size()) {
        // Zsh reads a decimal long and checks the resulting descriptor. An empty operand means 0.
        long value = 0;
        if ((!args[i].empty() && !numeric_utils::parse_long_strict(args[i], value)) ||
            static_cast<int>(value) < 0) {
            return zle_error("invalid file descriptor for -F: " + args[i]);
        }
        fd = static_cast<int>(value);
    }
    if (list || i == args.size()) {
        bool found = false;
        for (const auto& watch : handlers) {
            if (fd < 0 || watch.fd == fd) {
                std::cout << "zle -F " << (watch.widget ? "-w " : "") << watch.fd << ' '
                          << watch.name << '\n';
                found = true;
            }
        }
        return fd < 0 || found ? 0 : 1;
    }
    const auto existing = std::find_if(handlers.begin(), handlers.end(),
                                       [fd](const auto& item) { return item.fd == fd; });
    if (i + 1 == args.size()) {
        if (existing == handlers.end()) {
            return zle_error("no handler for file descriptor " + std::to_string(fd));
        }
        if (editing) {
            (void)ic_monitor_fd(fd, false);
        }
        handlers.erase(existing);
    } else if (editing && !ic_monitor_fd(fd, true)) {
        return zle_error("cannot monitor file descriptor " + std::to_string(fd));
    } else if (existing != handlers.end()) {
        *existing = {fd, args.back(), widget};
    } else {
        handlers.push_back({fd, args.back(), widget});
    }
    return 0;
}

int ZshEditor::zle(const std::vector<std::string>& args, Shell& owner) {
    zsh_modules(owner).load_editor();
    if (args.size() == 1) {
        return editing ? 0 : 1;
    }
    const auto& option = args[1];
    for (size_t i = 1; i < args.size() && args[i].size() > 1 && args[i].front() == '-'; ++i) {
        if (args[i].find('F') != std::string::npos) {
            return watch_descriptor(args);
        }
        if (args[i].find_first_not_of("wL", 1) != std::string::npos) {
            break;
        }
    }
    if (option == "-I" || option == "-R" || option == "-M" || option == "-K") {
        return editing ? dispatch(args, owner) : 1;
    }
    (void)widgets();
    if (option.size() > 1 && option.front() == '-' &&
        option.find_first_not_of("laL", 1) == std::string::npos) {
        std::string options;
        size_t first = 1;
        while (first < args.size() && args[first].size() > 1 && args[first][0] == '-' &&
               args[first].find_first_not_of("laL", 1) == std::string::npos) {
            options += args[first++].substr(1);
        }
        if (first < args.size() && args[first] == "--") {
            ++first;
        }
        if (options.find('l') != std::string::npos) {
            return list_widgets(args, first, options.find('a') != std::string::npos,
                                options.find('L') != std::string::npos);
        }
    }
    if (option != "-N" && option != "-C" && option != "-A" && option != "-D") {
        return editing ? dispatch(args, owner)
                       : zle_error("cannot call a widget outside the line editor");
    }
    const size_t first = args.size() > 2 && args[2] == "--" ? 3 : 2;
    const auto count = args.size() - first;
    if (count == 0 || (option == "-C" && count != 3) || (option == "-A" && count != 2) ||
        (option == "-N" && count > 2)) {
        return zle_error("invalid number of widget arguments");
    }
    const auto reserved = [&](const std::string& name) {
        const auto it = functions.find(name);
        return it != functions.end() && it->second.builtin && name == "." + it->second.function;
    };
    if (option == "-D") {
        int status = 0;
        for (size_t i = first; i < args.size(); ++i) {
            if (reserved(args[i])) {
                status = zle_error(args[i] + ": cannot remove a built-in widget");
            } else if (!functions.erase(args[i])) {
                status = zle_error(args[i] + ": no such widget");
            }
        }
        return status;
    }
    const auto& name = option == "-A" ? args.back() : args[first];
    if (reserved(name)) {
        return zle_error(name + ": cannot replace a built-in widget");
    }
    if (option == "-A") {
        const auto source = functions.find(args[first]);
        if (source == functions.end()) {
            return zle_error(args[first] + ": no such widget");
        }
        functions.insert_or_assign(name, source->second);
    } else if (option == "-C") {
        if (!completion_widget(args[first + 1])) {
            return zle_error(args[first + 1] + ": not a completion widget");
        }
        zsh_modules(owner).load_completion();
        functions[name] = Widget{args.back(), args[first + 1], false};
    } else {
        functions[name] = Widget{args.back(), {}, false};
    }
    return 0;
}

std::unique_ptr<DialectEditor> config::make_zsh_editor() {
    return std::make_unique<ZshEditor>();
}

ZshEditor& zsh_editor(Shell& owner) {
    return static_cast<ZshEditor&>(owner.editors.get(config::make_zsh_editor));
}
