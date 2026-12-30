/*
  read_command.h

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

#ifndef CJSH_CORE_SRC_BUILTIN_READ_COMMAND_H
#define CJSH_CORE_SRC_BUILTIN_READ_COMMAND_H

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

class Shell;

struct ReadLineOptions {
    bool raw_mode = false;
    std::string prompt;
    bool errors_are_eof = false;
    // Return the end of the last field when it spans more than one input word.
    size_t (*remainder_end)(std::string_view input, const std::vector<bool>& quoted,
                            std::string_view ifs, size_t field_end, size_t next_word) = nullptr;
};

// Read one line after the caller parses its options. Check each name at assignment.
int read_variables(const std::vector<std::string>& names, Shell* shell, ReadLineOptions options);

int read_command(const std::vector<std::string>& args, Shell* shell);
// An unbuffered reader can borrow the unread part of a script on standard input.
// Check the descriptor before consuming bytes. A readiness probe keeps the input intact.
bool pending_script_input(int fd);
int script_input_fd(int fd);
// An interpreter child can select a different input policy after the fork.
void reserve_script_input();
bool script_input_needs_binding();
bool share_script_input();
void restore_script_input();
// Seek any buffered regular-file descriptor back to the last byte read by `read`.
// Call before fork, exec, descriptor redirection, or process exit.
void read_command_flush_buffer();

#endif  // CJSH_CORE_SRC_BUILTIN_READ_COMMAND_H
