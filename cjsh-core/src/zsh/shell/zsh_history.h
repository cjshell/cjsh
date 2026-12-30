/*
  zsh_history.h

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

#ifndef CJSH_CORE_SRC_ZSH_SHELL_ZSH_HISTORY_H
#define CJSH_CORE_SRC_ZSH_SHELL_ZSH_HISTORY_H

#include <cstddef>
#include <cstdint>
#include <ctime>
#include <deque>
#include <optional>
#include <string>
#include <vector>

class Shell;

class ZshHistory {
   public:
    struct Event {
        long number;
        std::string text;
        std::optional<std::vector<std::string>> words;
        std::time_t started = std::time(nullptr);
        long duration = 0;
        bool imported = false;
        bool skip_write = false;
    };

    void add(std::string text, std::optional<std::vector<std::string>> words = {});
    void start_command(const std::string& text, bool skip_write);
    bool writes_editor_file() const;
    void save_at_exit();
    void finish_command();
    bool temporary() const {
        return !stack.empty();
    }
    void update_editor(const std::string& directory);
    long current_number() const;
    const std::deque<Event>& events() const;
    std::optional<std::string> find(const std::string& key) const;
    std::vector<std::string> words() const;
    void restore_scope(size_t depth);
    std::optional<int> command(const std::vector<std::string>& args, Shell& owner);

   private:
    struct Context {
        std::deque<Event> events;
        long last = 0;
        long command = 0;
        long written = 0;
        long recalled = 0;
        bool at_prompt = false;
    };
    struct Saved {
        Context context;
        std::optional<std::string> file;
        std::optional<std::string> size;
        std::optional<std::string> save;
        std::optional<size_t> depth;
    };

    bool temporary_view = false;
    mutable Context current;
    std::vector<Saved> stack;
    void trim() const;
    void read_file(const std::string& path, bool unique);
    enum class WriteMode : std::uint8_t {
        Explicit,
        Incremental,
        Final
    };
    int write_file(const std::string& path, bool append, bool incremental, WriteMode mode);
    int save(bool final);
    int pop();
    int push(const std::vector<std::string>& args, size_t first, std::optional<size_t> depth);
};

#endif  // CJSH_CORE_SRC_ZSH_SHELL_ZSH_HISTORY_H
