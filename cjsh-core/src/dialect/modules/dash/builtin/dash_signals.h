/*
  dash_signals.h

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

#ifndef CJSH_CORE_SRC_DIALECT_MODULES_DASH_BUILTIN_DASH_SIGNALS_H
#define CJSH_CORE_SRC_DIALECT_MODULES_DASH_BUILTIN_DASH_SIGNALS_H

#include <optional>
#include <string>
#include <string_view>
#include <vector>

class Built_ins;

std::string dash_signal_name(int number);
std::optional<int> dash_signal_number(std::string_view name);
int dash_trap(Built_ins&, const std::vector<std::string>& args);
int dash_kill(Built_ins&, const std::vector<std::string>& args);

#endif  // CJSH_CORE_SRC_DIALECT_MODULES_DASH_BUILTIN_DASH_SIGNALS_H
