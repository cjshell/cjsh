/*
  zsh_bindkey.cpp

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

#include "dialect/modules/zsh/interactive/zsh_editor.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <iostream>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "dialect/modules/zsh/shell/zsh_modules.h"
#include "error_out.h"
#include "shell.h"
#include "shell_env.h"

namespace {

int key_error(const std::string& message) {
    print_error({ErrorType::INVALID_ARGUMENT, "bindkey", message, {}});
    return 1;
}

std::string key_bytes(std::string_view spec) {
    std::string result;
    for (size_t i = 0; i < spec.size(); ++i) {
        bool control = false;
        bool meta = false;
        while (i + 1 < spec.size()) {
            if (spec[i] == '^') {
                control = true;
                ++i;
                break;
            }
            if (spec[i] != '\\' || (spec[i + 1] != 'C' && spec[i + 1] != 'M')) {
                break;
            }
            control |= spec[i + 1] == 'C';
            meta |= spec[i + 1] == 'M';
            i += 2;
            if (i < spec.size() && spec[i] == '-') {
                ++i;
            }
        }
        if (i == spec.size()) {
            break;
        }
        unsigned char ch = spec[i];
        if (ch == '\\' && i + 1 < spec.size()) {
            ch = spec[++i];
            constexpr std::string_view codes = "abeEfnrtv";
            constexpr std::string_view bytes = "\a\b\x1b\x1b\f\n\r\t\v";
            if (const auto at = codes.find(static_cast<char>(ch)); at != std::string_view::npos) {
                ch = bytes[at];
            } else if (ch == 'x' || (ch >= '0' && ch <= '7')) {
                const int base = ch == 'x' ? 16 : 8;
                const size_t limit = std::min(spec.size(), i + 3);
                if (base == 16) {
                    ++i;
                }
                int value = 0;
                while (i < limit) {
                    const auto digit = std::string_view("0123456789abcdef")
                                           .find(static_cast<char>(
                                               std::tolower(static_cast<unsigned char>(spec[i]))));
                    if (digit >= static_cast<size_t>(base)) {
                        break;
                    }
                    value = value * base + static_cast<int>(digit);
                    ++i;
                }
                --i;
                ch = static_cast<unsigned char>(value);
            }
        }
        if (control) {
            ch = ch == '?' ? 127 : ch & 31;
        }
        result += static_cast<char>(meta ? ch | 128 : ch);
    }
    return result;
}

std::string key_text(std::string_view bytes) {
    std::string result = "\"";
    for (size_t i = 0; i < bytes.size(); ++i) {
        auto ch = static_cast<unsigned char>(bytes[i]);
        if (ch >= 128) {
            result += "\\M-";
            ch &= 127;
        }
        if (ch == 127) {
            result += "^?";
            continue;
        }
        if (ch < 32) {
            result += '^';
            ch += '@';
        }
        if (ch == '\\') {
            result += "\\\\";
            // A following escape or closing quote needs one extra backslash.
            if (i + 1 == bytes.size() || static_cast<unsigned char>(bytes[i + 1]) >= 128 ||
                std::string_view("\\^\"$`").find(bytes[i + 1]) != std::string_view::npos) {
                result += '\\';
            }
        } else if (ch == '^' || ch == '"' || ch == '$' || ch == '`') {
            result += '\\';
        }
        result += static_cast<char>(ch);
    }
    return result + '"';
}

void show_binding(const std::string& map, const std::string& first, const std::string& last,
                  const std::string& target, bool macro, bool commands) {
    if (commands) {
        std::cout << "bindkey ";
        if (first != last) {
            std::cout << "-R ";
        }
        if (macro) {
            std::cout << "-s ";
        }
        if (map == "vicmd") {
            std::cout << "-a ";
        } else if (map != "main") {
            std::cout << "-M " << cjsh_env::quote_reusable_value(map) << ' ';
        }
    }
    std::cout << key_text(first);
    if (first != last) {
        std::cout << '-' << key_text(last);
    }
    std::cout << ' '
              << (macro      ? key_text(target)
                  : commands ? cjsh_env::quote_reusable_value(target)
                             : target)
              << '\n';
}

// The keymaps parameter follows Zsh bucket order. bindkey -l sorts the same names.
std::uint32_t keymap_hash(std::string_view name) {
    std::uint32_t hash = 0;
    for (const char ch : name) {
        auto byte = static_cast<unsigned char>(ch);
        // Zsh quotes NUL and its internal token bytes before indexing a name.
        if (byte == 0 || (byte >= 0x83 && byte <= 0xa2)) {
            hash = hash * 33U + 0x83U;
            byte ^= 0x20U;
        }
        hash = hash * 33U + byte;
    }
    return hash;
}

}  // namespace

std::vector<std::string> ZshEditor::keymap_names() const {
    if (map_order.empty()) {
        return {"visual", "viopp",   "command", ".safe", "vicmd",
                "main",   "isearch", "viins",   "emacs"};
    }
    return map_order;
}

void ZshEditor::set_keymap(const std::string& name, std::shared_ptr<Keymap> map) {
    const auto found = maps.find(name);
    if (found == maps.end()) {
        maps.emplace(name, std::move(map));
        const auto before = [&](const auto& a, const auto& b) {
            return keymap_hash(a) % map_buckets < keymap_hash(b) % map_buckets;
        };
        map_order.insert(std::lower_bound(map_order.begin(), map_order.end(), name, before), name);
        if (map_order.size() == map_buckets * 2) {
            map_buckets *= 4;
            // Each insertion during a resize places the entry first in its new bucket.
            std::reverse(map_order.begin(), map_order.end());
            std::stable_sort(map_order.begin(), map_order.end(), before);
        }
        return;
    }

    const auto old = found->second;
    if (old == map) {
        return;
    }
    if (!map) {
        maps.erase(found);
        map_order.erase(std::find(map_order.begin(), map_order.end(), name));
    }
    // A replacement still participates in the name scan. A deleted entry does not.
    if (old->name == name) {
        old->name = "main";
        for (const auto& [alias, target] : maps) {
            if (alias != "main" && target == old) {
                old->name = alias;
                break;
            }
        }
    }
    if (map) {
        found->second = std::move(map);
    }
}

void ZshEditor::reset_maps() {
    maps.clear();
    map_order.clear();
    const auto defaults = keymap_names();
    for (auto it = defaults.rbegin(); it != defaults.rend(); ++it) {
        set_keymap(*it, std::make_shared<Keymap>(Keymap{*it, {}}));
    }
    maps["main"] = maps.at("emacs");
    const auto assign = [](Keymap& map, const char* widget,
                           std::initializer_list<const char*> keys) {
        for (const auto* key : keys) {
            map.bindings[key_bytes(key)] = Binding{widget};
        }
    };
    const auto range = [](Keymap& map, int start, int end, const char* widget) {
        for (int ch = start; ch <= end; ++ch) {
            map.bindings[std::string(1, static_cast<char>(ch))] = Binding{widget};
        }
    };
    auto& emacs = *maps.at("emacs");
    auto& viins = *maps.at("viins");
    auto& vicmd = *maps.at("vicmd");
    auto& safe = *maps.at(".safe");
    range(safe, 0, 255, ".self-insert");
    assign(safe, ".accept-line", {"^J", "^M"});
    auto& command = *maps.at("command");
    assign(command, "send-break", {"^G"});
    assign(command, "accept-line", {"^J", "^M"});
    auto& visual = *maps.at("visual");
    auto& viopp = *maps.at("viopp");
    for (auto* map : {&visual, &viopp}) {
        assign(*map, "up-line", {"^[OA", "^[[A", "k"});
        assign(*map, "down-line", {"^[OB", "^[[B", "j"});
        assign(*map, "select-a-blank-word", {"aW"});
        assign(*map, "select-a-shell-word", {"aa"});
        assign(*map, "select-a-word", {"aw"});
        assign(*map, "select-in-blank-word", {"iW"});
        assign(*map, "select-in-shell-word", {"ia"});
        assign(*map, "select-in-word", {"iw"});
    }
    assign(viopp, "vi-cmd-mode", {"^["});
    assign(visual, "deactivate-region", {"^["});
    assign(visual, "vi-up-case", {"U"});
    assign(visual, "exchange-point-and-mark", {"o"});
    assign(visual, "put-replace-selection", {"p"});
    assign(visual, "vi-down-case", {"u"});
    assign(visual, "vi-delete", {"x"});
    assign(visual, "vi-oper-swap-case", {"~"});
    range(emacs, 32, 126, "self-insert");
    range(emacs, 128, 255, "self-insert");
    assign(emacs, "set-mark-command", {"^@"});
    assign(emacs, "beginning-of-line", {"^A"});
    assign(emacs, "backward-char", {"^B", "^[OD", "^[[D"});
    assign(emacs, "delete-char-or-list", {"^D"});
    assign(emacs, "end-of-line", {"^E"});
    assign(emacs, "forward-char", {"^F", "^[OC", "^[[C"});
    assign(emacs, "send-break", {"^G", "^[^G"});
    assign(emacs, "backward-delete-char", {"^H", "^?"});
    assign(emacs, "expand-or-complete", {"^I"});
    assign(emacs, "accept-line", {"^J", "^M"});
    assign(emacs, "kill-line", {"^K"});
    assign(emacs, "clear-screen", {"^L", "^[^L"});
    assign(emacs, "down-line-or-history", {"^N", "^[OB", "^[[B"});
    assign(emacs, "accept-line-and-down-history", {"^O"});
    assign(emacs, "up-line-or-history", {"^P", "^[OA", "^[[A"});
    assign(emacs, "push-line", {"^Q", "^[Q", "^[q"});
    assign(emacs, "history-incremental-search-backward", {"^R", "^Xr"});
    assign(emacs, "history-incremental-search-forward", {"^S", "^Xs"});
    assign(emacs, "transpose-chars", {"^T"});
    assign(emacs, "kill-whole-line", {"^U"});
    assign(emacs, "quoted-insert", {"^V"});
    assign(emacs, "backward-kill-word", {"^W", "^[^H", "^[^?"});
    assign(emacs, "vi-match-bracket", {"^X^B"});
    assign(emacs, "vi-find-next-char", {"^X^F"});
    assign(emacs, "vi-join", {"^X^J"});
    assign(emacs, "kill-buffer", {"^X^K"});
    assign(emacs, "infer-next-history", {"^X^N"});
    assign(emacs, "overwrite-mode", {"^X^O"});
    assign(emacs, "undo", {"^X^U", "^Xu", "^_"});
    assign(emacs, "vi-cmd-mode", {"^X^V"});
    assign(emacs, "exchange-point-and-mark", {"^X^X"});
    assign(emacs, "expand-word", {"^X*"});
    assign(emacs, "what-cursor-position", {"^X="});
    assign(emacs, "list-expand", {"^XG", "^Xg"});
    assign(emacs, "yank", {"^Y"});
    assign(emacs, "list-choices", {"^[^D"});
    assign(emacs, "self-insert-unmeta", {"^[^I", "^[^J", "^[^M"});
    assign(emacs, "copy-prev-word", {"^[^_"});
    assign(emacs, "expand-history", {"^[ ", "^[!"});
    assign(emacs, "quote-region", {"^[\""});
    assign(emacs, "spell-word", {"^[$", "^[S", "^[s"});
    assign(emacs, "quote-line", {"^['"});
    assign(emacs, "neg-argument", {"^[-"});
    assign(emacs, "insert-last-word", {"^[.", "^[_"});
    assign(emacs, "digit-argument",
           {"^[0", "^[1", "^[2", "^[3", "^[4", "^[5", "^[6", "^[7", "^[8", "^[9"});
    assign(emacs, "beginning-of-buffer-or-history", {"^[<"});
    assign(emacs, "end-of-buffer-or-history", {"^[>"});
    assign(emacs, "which-command", {"^[?"});
    assign(emacs, "accept-and-hold", {"^[A", "^[a"});
    assign(emacs, "backward-word", {"^[B", "^[b"});
    assign(emacs, "capitalize-word", {"^[C", "^[c"});
    assign(emacs, "kill-word", {"^[D", "^[d"});
    assign(emacs, "forward-word", {"^[F", "^[f"});
    assign(emacs, "get-line", {"^[G", "^[g"});
    assign(emacs, "run-help", {"^[H", "^[h"});
    assign(emacs, "down-case-word", {"^[L", "^[l"});
    assign(emacs, "history-search-forward", {"^[N", "^[n"});
    assign(emacs, "history-search-backward", {"^[P", "^[p"});
    assign(emacs, "transpose-words", {"^[T", "^[t"});
    assign(emacs, "up-case-word", {"^[U", "^[u"});
    assign(emacs, "copy-region-as-kill", {"^[W", "^[w"});
    assign(emacs, "bracketed-paste", {"^[[200~"});
    assign(emacs, "execute-named-cmd", {"^[x"});
    assign(emacs, "yank-pop", {"^[y"});
    assign(emacs, "execute-last-named-cmd", {"^[z"});
    assign(emacs, "vi-goto-column", {"^[|"});
    range(viins, 1, 3, "self-insert");
    range(viins, 5, 6, "self-insert");
    range(viins, 14, 16, "self-insert");
    range(viins, 19, 20, "self-insert");
    range(viins, 25, 26, "self-insert");
    range(viins, 28, 126, "self-insert");
    range(viins, 128, 255, "self-insert");
    assign(viins, "list-choices", {"^D"});
    assign(viins, "list-expand", {"^G"});
    assign(viins, "vi-backward-delete-char", {"^H", "^?"});
    assign(viins, "expand-or-complete", {"^I"});
    assign(viins, "accept-line", {"^J", "^M"});
    assign(viins, "self-insert", {"^K"});
    assign(viins, "clear-screen", {"^L"});
    assign(viins, "vi-quoted-insert", {"^Q", "^V"});
    assign(viins, "redisplay", {"^R"});
    assign(viins, "vi-kill-line", {"^U"});
    assign(viins, "vi-backward-kill-word", {"^W"});
    assign(viins, "vi-cmd-mode", {"^["});
    assign(viins, "up-line-or-history", {"^[OA", "^[[A"});
    assign(viins, "down-line-or-history", {"^[OB", "^[[B"});
    assign(viins, "vi-forward-char", {"^[OC", "^[[C"});
    assign(viins, "vi-backward-char", {"^[OD", "^[[D"});
    assign(viins, "bracketed-paste", {"^[[200~"});
    range(vicmd, 49, 57, "digit-argument");
    assign(vicmd, "list-choices", {"^D", "="});
    assign(vicmd, "list-expand", {"^G"});
    assign(vicmd, "vi-backward-char", {"^H", "^[OD", "^[[D", "h", "^?"});
    assign(vicmd, "accept-line", {"^J", "^M"});
    assign(vicmd, "clear-screen", {"^L"});
    assign(vicmd, "down-history", {"^N"});
    assign(vicmd, "up-history", {"^P"});
    assign(vicmd, "redo", {"^R"});
    assign(vicmd, "beep", {"^["});
    assign(vicmd, "up-line-or-history", {"^[OA", "^[[A", "k"});
    assign(vicmd, "down-line-or-history", {"^[OB", "^[[B", "j"});
    assign(vicmd, "vi-forward-char", {"^[OC", "^[[C", " ", "l"});
    assign(vicmd, "bracketed-paste", {"^[[200~"});
    assign(vicmd, "vi-set-buffer", {"\""});
    assign(vicmd, "pound-insert", {"#"});
    assign(vicmd, "vi-end-of-line", {"$"});
    assign(vicmd, "vi-match-bracket", {"%"});
    assign(vicmd, "vi-goto-mark-line", {"'"});
    assign(vicmd, "vi-down-line-or-history", {"+"});
    assign(vicmd, "vi-rev-repeat-find", {","});
    assign(vicmd, "vi-up-line-or-history", {"-"});
    assign(vicmd, "vi-repeat-change", {"."});
    assign(vicmd, "vi-history-search-backward", {"/"});
    assign(vicmd, "vi-digit-or-beginning-of-line", {"0"});
    assign(vicmd, "execute-named-cmd", {":"});
    assign(vicmd, "vi-repeat-find", {";"});
    assign(vicmd, "vi-unindent", {"<"});
    assign(vicmd, "vi-indent", {">"});
    assign(vicmd, "vi-history-search-forward", {"?"});
    assign(vicmd, "vi-add-eol", {"A"});
    assign(vicmd, "vi-backward-blank-word", {"B"});
    assign(vicmd, "vi-change-eol", {"C"});
    assign(vicmd, "vi-kill-eol", {"D"});
    assign(vicmd, "vi-forward-blank-word-end", {"E"});
    assign(vicmd, "vi-find-prev-char", {"F"});
    assign(vicmd, "vi-fetch-history", {"G"});
    assign(vicmd, "vi-insert-bol", {"I"});
    assign(vicmd, "vi-join", {"J"});
    assign(vicmd, "vi-rev-repeat-search", {"N"});
    assign(vicmd, "vi-open-line-above", {"O"});
    assign(vicmd, "vi-put-before", {"P"});
    assign(vicmd, "vi-replace", {"R"});
    assign(vicmd, "vi-change-whole-line", {"S"});
    assign(vicmd, "vi-find-prev-char-skip", {"T"});
    assign(vicmd, "visual-line-mode", {"V"});
    assign(vicmd, "vi-forward-blank-word", {"W"});
    assign(vicmd, "vi-backward-delete-char", {"X"});
    assign(vicmd, "vi-yank-whole-line", {"Y"});
    assign(vicmd, "vi-first-non-blank", {"\\^"});
    assign(vicmd, "vi-goto-mark", {"`"});
    assign(vicmd, "vi-add-next", {"a"});
    assign(vicmd, "vi-backward-word", {"b"});
    assign(vicmd, "vi-change", {"c"});
    assign(vicmd, "vi-delete", {"d"});
    assign(vicmd, "vi-forward-word-end", {"e"});
    assign(vicmd, "vi-find-next-char", {"f"});
    assign(vicmd, "vi-backward-blank-word-end", {"gE"});
    assign(vicmd, "vi-up-case", {"gU"});
    vicmd.bindings["gUU"] = Binding{"gUgU", true};
    assign(vicmd, "what-cursor-position", {"ga"});
    assign(vicmd, "vi-backward-word-end", {"ge"});
    assign(vicmd, "beginning-of-buffer-or-history", {"gg"});
    assign(vicmd, "vi-down-case", {"gu"});
    vicmd.bindings["guu"] = Binding{"gugu", true};
    assign(vicmd, "vi-oper-swap-case", {"g~"});
    vicmd.bindings["g~~"] = Binding{"g~g~", true};
    assign(vicmd, "vi-insert", {"i"});
    assign(vicmd, "vi-set-mark", {"m"});
    assign(vicmd, "vi-repeat-search", {"n"});
    assign(vicmd, "vi-open-line-below", {"o"});
    assign(vicmd, "vi-put-after", {"p"});
    assign(vicmd, "vi-replace-chars", {"r"});
    assign(vicmd, "vi-substitute", {"s"});
    assign(vicmd, "vi-find-next-char-skip", {"t"});
    assign(vicmd, "undo", {"u"});
    assign(vicmd, "visual-mode", {"v"});
    assign(vicmd, "vi-forward-word", {"w"});
    assign(vicmd, "vi-delete-char", {"x"});
    assign(vicmd, "vi-yank", {"y"});
    assign(vicmd, "vi-goto-column", {"|"});
    assign(vicmd, "vi-swap-case", {"~"});
}

int ZshEditor::list_maps(const std::vector<std::string>& args, size_t first, bool commands) const {
    int status = 0;
    const auto show = [&](const std::string& name, const Keymap& map) {
        if (!commands) {
            std::cout << name << '\n';
        } else if (name != ".safe") {
            std::cout << (name == map.name ? "bindkey -N " : "bindkey -A ");
            if (!map.name.empty() && map.name.front() == '-') {
                std::cout << "-- ";
            }
            if (name != map.name) {
                std::cout << cjsh_env::quote_reusable_value(map.name) << ' ';
            }
            std::cout << cjsh_env::quote_reusable_value(name) << '\n';
        }
    };
    if (first == args.size()) {
        for (const auto& [name, map] : maps) {
            show(name, *map);
        }
    } else {
        for (; first < args.size(); ++first) {
            const auto found = maps.find(args[first]);
            if (found == maps.end()) {
                status = key_error(args[first] + ": no such keymap");
                continue;
            }
            show(found->first, *found->second);
        }
    }
    return status;
}

void ZshEditor::list_keys(const Keymap& map, const std::string& name, bool commands,
                          const std::string& prefix) {
    const auto next = [&](auto it) {
        return std::find_if(it, map.bindings.end(), [](const auto& item) {
            return item.second.macro || item.second.target != "undefined-key";
        });
    };
    for (auto it = next(map.bindings.upper_bound(prefix)); it != map.bindings.end();) {
        const auto& [first, binding] = *it;
        if (first.compare(0, prefix.size(), prefix) != 0) {
            break;
        }
        it = next(std::next(it));
        auto last = first;
        while (last.size() == 1 && it != map.bindings.end() && it->first.size() == 1 &&
               static_cast<unsigned char>(it->first.front()) ==
                   static_cast<unsigned char>(last.front()) + 1 &&
               it->second.macro == binding.macro && it->second.target == binding.target) {
            last = it->first;
            it = next(std::next(it));
        }
        show_binding(name, first, last, binding.target, binding.macro, commands);
    }
}

int ZshEditor::bindkey(const std::vector<std::string>& args, Shell& owner) {
    zsh_modules(owner).load_editor();
    if (maps.empty()) {
        reset_maps();
    }
    std::string map_name = "main";
    std::string flags;
    size_t first = 1;
    while (first < args.size() && args[first].size() > 1 && args[first][0] == '-') {
        const auto& word = args[first++];
        if (word == "--") {
            break;
        }
        for (size_t i = 1; i < word.size(); ++i) {
            const auto flag = word[i];
            if (std::string_view("MveaANDrRsLldpm").find(flag) == std::string_view::npos) {
                return key_error("invalid option: -" + std::string(1, flag));
            }
            flags += flag;
            if (flag == 'M') {
                if (i + 1 < word.size()) {
                    map_name = word.substr(i + 1);
                } else if (first < args.size()) {
                    map_name = args[first++];
                } else {
                    return key_error("supply a keymap after -M");
                }
                break;
            }
            if (flag == 'a') {
                map_name = "vicmd";
            }
        }
    }
    const auto has = [&](char flag) { return flags.find(flag) != std::string::npos; };
    const auto count = args.size() - first;
    constexpr std::string_view selectors = "Mvea";
    const auto selected = std::count_if(selectors.begin(), selectors.end(), has);
    constexpr std::string_view operations = "lDdANmrs";
    if (selected > 1 || std::count_if(operations.begin(), operations.end(), has) > 1 ||
        (selected && flags.find_first_of("lDdAN") != std::string::npos)) {
        return key_error("incompatible keymap options");
    }
    if (has('l')) {
        return list_maps(args, first, has('L'));
    }
    if (has('d')) {
        if (count != 0) {
            return key_error("too many arguments for -d");
        }
        reset_maps();
    }
    if (has('D')) {
        if (!count) {
            return key_error("supply a keymap name");
        }
        int status = 0;
        for (; first < args.size(); ++first) {
            const auto& name = args[first];
            if (name == ".safe" || !maps.count(name)) {
                status = key_error(name == ".safe" ? name + ": cannot delete this keymap"
                                                   : name + ": no such keymap");
                continue;
            }
            set_keymap(name, nullptr);
        }
        return status;
    }
    if (has('N')) {
        if (!count || count > 2 || args[first] == ".safe") {
            return key_error("invalid keymap arguments");
        }
        auto map = std::make_shared<Keymap>();
        map->name = args[first];
        if (count == 2) {
            const auto source = maps.find(args.back());
            if (source == maps.end()) {
                return key_error(args.back() + ": no such keymap");
            }
            map->bindings = source->second->bindings;
        }
        set_keymap(args[first], std::move(map));
        return 0;
    }
    if (has('A') || has('e') || has('v') || has('d')) {
        if (has('A') && (count != 2 || args.back() == ".safe")) {
            return key_error("supply a keymap and an alias");
        }
        const std::string source = has('A') ? args[first] : has('v') ? "viins" : "emacs";
        const auto found = maps.find(source);
        if (found == maps.end()) {
            return key_error(source + ": no such keymap");
        }
        const std::string alias = has('A') ? args.back() : "main";
        set_keymap(alias, found->second);
        if (alias == "main" && owner.get_shell_option(ShellOption::Interactive)) {
            owner.set_shell_option(
                found->second->name == "viins" ? ShellOption::Vi : ShellOption::Emacs, true);
        }
        if (has('A') || (count <= 1 && !has('m') && !has('r') && !has('s'))) {
            return 0;
        }
    }
    const auto found = maps.find(map_name);
    if (found == maps.end()) {
        return key_error(map_name + ": no such keymap");
    }
    auto& map = *found->second;
    const bool remove = has('r');
    const bool macro = has('s');
    const bool range = has('R');
    const bool prefix = has('p');
    if (has('m')) {
        if (count || map.name == ".safe") {
            return key_error("invalid arguments for -m");
        }
        std::cerr << "bindkey: warning: 'bindkey -m' disables multibyte support\n";
        // Meta bindings use the original Emacs commands, even after the user replaces that map.
        ZshEditor defaults;
        defaults.reset_maps();
        for (const auto& [key, action] : defaults.maps.at("emacs")->bindings) {
            if (key.size() == 2 && key.front() == '\x1b') {
                auto& binding = map.bindings[std::string(1, static_cast<char>(key.back() | 128))];
                if (!binding.macro && (binding.target.empty() || binding.target == "self-insert" ||
                                       binding.target == "undefined-key")) {
                    binding = {action.target, false, true};
                }
            }
        }
        return 0;
    }
    if (!remove && !macro) {
        if (count == 0 && prefix) {
            return key_error("supply a prefix after -p");
        }
        if (count == 0 || (count == 1 && prefix)) {
            list_keys(map, map_name, has('L'), prefix ? key_bytes(args[first]) : "");
            return 0;
        }
        if (count == 1) {
            const auto bytes = key_bytes(args[first]);
            const auto it = map.bindings.find(bytes);
            if (it == map.bindings.end()) {
                show_binding(map_name, bytes, bytes, "undefined-key", false, has('L'));
            } else {
                show_binding(map_name, bytes, bytes, it->second.target, it->second.macro, has('L'));
            }
            return 0;
        }
    }
    if (!count || (!remove && count % 2 != 0) || map.name == ".safe") {
        return key_error("invalid binding arguments");
    }
    while (first < args.size()) {
        const auto bytes = key_bytes(args[first++]);
        if (remove && prefix) {
            for (auto it = map.bindings.upper_bound(bytes);
                 it != map.bindings.end() && it->first.compare(0, bytes.size(), bytes) == 0; ++it) {
                it->second = {"undefined-key", false, true};
            }
            continue;
        }
        if (bytes.empty()) {
            return key_error("empty key sequence");
        }
        Binding binding{"undefined-key", macro, true};
        if (!remove) {
            binding.target = macro ? key_bytes(args[first]) : args[first];
            ++first;
        }
        if (range) {
            if (bytes.size() != 2 && (bytes.size() != 3 || bytes[1] != '-')) {
                return key_error("invalid key range");
            }
            const int start = static_cast<unsigned char>(bytes.front());
            const int end = static_cast<unsigned char>(bytes.back());
            if (end < start) {
                return key_error("invalid key range");
            }
            for (int ch = start; ch <= end; ++ch) {
                map.bindings[std::string(1, static_cast<char>(ch))] = binding;
            }
        } else {
            map.bindings[bytes] = std::move(binding);
        }
    }
    return 0;
}
