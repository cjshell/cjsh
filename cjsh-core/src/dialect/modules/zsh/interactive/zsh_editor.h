/*
  zsh_editor.h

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

#ifndef CJSH_CORE_SRC_DIALECT_MODULES_ZSH_INTERACTIVE_ZSH_EDITOR_H
#define CJSH_CORE_SRC_DIALECT_MODULES_ZSH_INTERACTIVE_ZSH_EDITOR_H

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "dialect_services.h"

class Shell;
struct ic_completion_env_s;

class ZshEditor final : public DialectEditor {
   public:
    struct Widget {
        std::string function;
        std::string completion;
        bool builtin = false;
        std::string describe() const;
    };

    const std::map<std::string, Widget>& widgets();
    std::vector<std::string> keymap_names() const override;
    int zle(const std::vector<std::string>& args, Shell& owner);
    int bindkey(const std::vector<std::string>& args, Shell& owner);

    int compadd(const std::vector<std::string>& args, Shell& owner);
    bool publish_completions(ic_completion_env_s* env) const override;
    bool completing() const override {
        return completion != nullptr;
    }

    void begin(Shell& owner) override;
    bool handle_key(std::uint32_t key, Shell& owner) override;
    void mode_changed(Shell& owner) override;
    bool handle_descriptor(Shell& owner) override;
    void finish(Shell& owner) override;
    std::string_view parameter_type(std::string_view name) const override;
    bool has_parameter(std::string_view name) const override;
    void unset_numeric() override;
    std::optional<std::string> value(std::string_view name) const override;
    bool assign(std::string_view name, const std::string& text, bool append) override;
    void push(std::string line, size_t cursor) override;
    std::optional<std::string> pop_line() override;

   private:
    std::map<std::string, Widget> functions;
    int list_widgets(const std::vector<std::string>& args, size_t first, bool all, bool commands);
    struct Handler {
        int fd;
        std::string name;
        bool widget;
    };
    std::vector<Handler> handlers;
    std::string key_prefix;
    int watch_descriptor(const std::vector<std::string>& args);
    struct Binding {
        std::string target;
        bool macro = false;
        bool custom = false;
    };
    size_t map_buckets = 7;
    std::vector<std::string> map_order;
    struct Keymap {
        std::string name;
        std::map<std::string, Binding> bindings;
    };
    std::map<std::string, std::shared_ptr<Keymap>> maps;
    struct Frame {
        std::string name;
        std::string function;
        std::string keys;
        std::optional<int>& numeric;
        int yank = 0;
        bool kill = false;
        bool vi_change = false;
    };
    struct SavedLine {
        std::string text;
        size_t cursor;
    };
    std::optional<SavedLine> take_line();
    std::vector<SavedLine> lines;
    struct CompletionMenu {
        std::vector<std::string> choices;
        size_t index = 0;
        bool pending = false;
    };
    CompletionMenu menu;
    struct Completion;
    Completion* completion = nullptr;
    int complete(const Widget& widget, Shell& owner);
    int native_completion();
    Frame* active = nullptr;
    std::string keymap = "main";
    std::string last_widget;
    std::string pending_widget;
    std::string last_keys;
    std::string typed_character;
    std::string left_prompt;
    std::string right_prompt;
    std::string cut_buffer;
    std::string vi_change;
    std::optional<int> vi_argument;
    bool vi_recording = false;
    std::vector<std::string> messages;
    std::optional<size_t> column;
    std::optional<int> argument;
    long long yank_start = 0;
    long long yank_end = 0;
    bool region_active = false;
    int yank_active = 0;
    bool last_kill = false;
    size_t mark = 0;
    size_t depth = 0;
    size_t macro_depth = 0;
    size_t recursive_depth = 0;
    bool refresh_prompt = false;
    bool refresh_line = false;
    bool editing = false;
    int invoke(const std::string& name, Shell& owner,
               const std::vector<std::string>& arguments = {}, bool own_name = true,
               std::optional<int>* numeric = nullptr, bool no_last = false);
    void erase(size_t first, size_t end, bool kill, bool backward);
    int insert(const std::string& text, long long count);
    int run_builtin(const std::string& name, Shell& owner);
    int dispatch(const std::vector<std::string>& args, Shell& owner);
    void refresh();
    void select_keymap(std::string name, Shell& owner);
    void reset_maps();
    int list_maps(const std::vector<std::string>& args, size_t first, bool commands) const;
    static void list_keys(const Keymap& map, const std::string& name, bool commands,
                          const std::string& prefix);
    void set_keymap(const std::string& name, std::shared_ptr<Keymap> map);
};

ZshEditor& zsh_editor(Shell& owner);

#endif  // CJSH_CORE_SRC_DIALECT_MODULES_ZSH_INTERACTIVE_ZSH_EDITOR_H
