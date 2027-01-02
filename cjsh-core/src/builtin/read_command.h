/*
  read_command.h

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

#ifndef CJSH_CORE_SRC_BUILTIN_READ_COMMAND_H
#define CJSH_CORE_SRC_BUILTIN_READ_COMMAND_H

#include <unistd.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

class Shell;

struct ReadLineOptions {
    bool raw_mode = false;
    std::string prompt;
    bool errors_are_eof = false;
    // Return the end of the last field when it spans more than one input word.
    size_t (*remainder_end)(std::string_view input, const std::vector<bool>& quoted,
                            std::string_view ifs, size_t field_end, size_t next_word) = nullptr;
    std::string delim = "\n";
    // Keep NUL bytes instead of discarding them.
    bool keep_nul = false;
    bool silent = false;
    // Read at most this number of characters. A negative value has no limit.
    int nchars = -1;
    // Ignore the delimiter until the read reaches nchars.
    bool exact_nchars = false;
    bool has_timeout = false;
    double timeout_seconds = 0.0;
    int input_fd = STDIN_FILENO;
};

enum class ReadInputStatus : std::uint8_t {
    Success,
    TimeoutNoData,
    Timeout,
    EndOfFileNoData,
    EndOfFile,
    Error,
};

// The fields of one line. Each field is a pair of start and end offsets.
class ReadFields {
   public:
    using Span = std::pair<size_t, size_t>;

    void push(size_t begin, size_t end);
    void truncate(size_t count) {
        count_ = count;
    }
    size_t size() const {
        return count_;
    }
    Span& operator[](size_t index) {
        return heap_.empty() ? stack_[index] : heap_[index];
    }

    // The end of the line without its trailing IFS whitespace.
    size_t line_end = 0;

   private:
    std::array<Span, 16> stack_{};
    std::vector<Span> heap_;
    size_t count_ = 0;
};

// These functions are the steps of `read`. A dialect can combine them with its own options.
// Print the prompt on a terminal, then read one record without its delimiter.
ReadInputStatus read_record(const ReadLineOptions& options, std::string& input);
// True when a signal must end `read` with the status of SIGINT.
bool read_ended_by_interrupt();
// Check for input without reading it.
bool read_input_ready(int fd);
// Remove the backslashes. Discard an escaped continuation character.
std::string unescape_read_record(const std::string& input, char continuation,
                                 std::vector<bool>& quoted);
// Split the first bytes of the input at IFS. An empty quoted list means that no byte is quoted.
void split_read_fields(std::string_view input, const std::vector<bool>& quoted,
                       std::string_view ifs, ReadFields& fields);
bool assign_read_variable(const std::string& name, const std::string& value, Shell* shell);
bool is_read_target(const std::string& name);
bool read_command_help(const std::vector<std::string>& args);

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
