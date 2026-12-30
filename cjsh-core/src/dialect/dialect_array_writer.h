/*
  dialect_array_writer.h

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

#ifndef CJSH_CORE_SRC_DIALECT_DIALECT_ARRAY_WRITER_H
#define CJSH_CORE_SRC_DIALECT_DIALECT_ARRAY_WRITER_H

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "variable_manager.h"

// An omitted operation uses the ordinary array rules.
struct DialectArrayWriter {
    bool (*literal)(std::string_view, const std::vector<VariableManager::ArrayElement>&,
                    bool append) = nullptr;
    bool (*element)(std::string_view, const std::vector<std::string>& previous,
                    std::optional<long long> index, const std::string& value,
                    bool append) = nullptr;
    bool (*unset)(std::string_view) = nullptr;
};

#endif  // CJSH_CORE_SRC_DIALECT_DIALECT_ARRAY_WRITER_H
