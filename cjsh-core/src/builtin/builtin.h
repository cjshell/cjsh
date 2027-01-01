/*
  builtin.h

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

#ifndef CJSH_CORE_SRC_BUILTIN_BUILTIN_H
#define CJSH_CORE_SRC_BUILTIN_BUILTIN_H

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include "dialect.h"

class Shell;

bool is_posix_special_builtin(const std::string& name);
bool builtin_retains_assignments(const std::vector<std::string>& args);
int posix_special_builtin_error(int status);
// True while a special builtin runs without the command prefix. Its error then ends a
// non-interactive POSIX shell.
bool special_builtin_error_is_fatal();
bool command_prefix_invokes_builtin();
// A syntax error in eval or dot can stop the current input or every input up to a
// regular builtin. The dialect selects the recovery point.
int posix_eval_syntax_error(int status);

// `command` removes special-builtin error behavior from its immediate operand.
class RegularBuiltinScope {
   public:
    explicit RegularBuiltinScope(std::string name);
    ~RegularBuiltinScope();
    RegularBuiltinScope(const RegularBuiltinScope&) = delete;
    RegularBuiltinScope& operator=(const RegularBuiltinScope&) = delete;

   private:
    std::string previous;
};

class Built_ins {
   public:
    Built_ins();
    ~Built_ins();

    void set_shell(Shell* shell);
    Shell* owner_shell() const {
        return shell;
    }
    std::string get_current_directory() const;
    std::string get_previous_directory() const;
    void set_current_directory();
    void record_directory_change(const std::string& path) {
        previous_directory = current_directory;
        current_directory = path;
        physical_directory.clear();
    }
    std::string& physical_directory_cache() {
        return physical_directory;
    }

    int builtin_command(const std::vector<std::string>& args);
    int is_builtin_command(const std::string& cmd) const;
    int builtin_or_runtime_command(const std::vector<std::string>& args);
    std::optional<int> try_builtin_or_runtime_command(const std::vector<std::string>& args);
    int is_builtin_or_runtime_command(const std::string& cmd) const;

    std::vector<std::string> get_builtin_commands() const;
    bool has_builtin_entry(const std::string& cmd) const;
    void disable_builtin(const std::string& cmd);
    void enable_builtin(const std::string& cmd);
    bool is_builtin_disabled(const std::string& cmd) const;
    std::vector<std::pair<std::string, bool>> list_builtins_with_status(
        bool special_only = false) const;

   private:
    friend struct BuiltinDispatch;
    std::optional<int> try_builtin_command(const std::vector<std::string>& args);
    using DisabledBuiltins = std::unordered_set<std::string>;
    std::array<DisabledBuiltins, static_cast<size_t>(config::ShellDialect::Count)> disabled_;
    std::string current_directory;
    std::string previous_directory;
    std::string physical_directory;
    Shell* shell;
};

#endif  // CJSH_CORE_SRC_BUILTIN_BUILTIN_H
