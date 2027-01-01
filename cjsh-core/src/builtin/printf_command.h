/*
  printf_command.h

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

#ifndef CJSH_CORE_SRC_BUILTIN_PRINTF_COMMAND_H
#define CJSH_CORE_SRC_BUILTIN_PRINTF_COMMAND_H

#include <cstddef>
#include <ctime>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Dialect handlers can parse options before they call the shared formatter.
struct PrintfRules {
    bool extended_directives = true;
    bool long_double = true;
    bool multibyte_characters = true;
    // An empty directive means that the format ended before the conversion character.
    int (*invalid_directive)(std::string_view directive) = nullptr;
    void (*numeric_error)(std::string_view operand, size_t consumed, int error) = nullptr;
};

int printf_format(const std::vector<std::string>& args, size_t format_index,
                  const PrintfRules& rules);
std::optional<std::string> format_local_time(std::time_t epoch, const std::string& format);
int printf_command(const std::vector<std::string>& args);
bool try_capture_printf(const std::vector<std::string>& args, std::string& output, int& status);

#endif  // CJSH_CORE_SRC_BUILTIN_PRINTF_COMMAND_H
