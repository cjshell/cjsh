/*
  test_expression_utils.h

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

#ifndef CJSH_CORE_SRC_BUILTIN_TEST_EXPRESSION_UTILS_H
#define CJSH_CORE_SRC_BUILTIN_TEST_EXPRESSION_UTILS_H

#include <optional>
#include <string>
#include <string_view>

class ShellScriptInterpreter;

namespace test_expression_utils {

bool evaluate_arithmetic_comparison(ShellScriptInterpreter& interpreter, std::string_view left,
                                    std::string_view op, std::string_view right);

bool is_unary_operator(const std::string& op);
bool evaluate_unary_operator(const std::string& op, const std::string& arg);
std::optional<bool> evaluate_file_comparison(const std::string& left, const std::string& op,
                                             const std::string& right,
                                             bool require_both_files = false);

template <typename Number>
bool evaluate_numeric_comparison(Number left_val, std::string_view op, Number right_val) {
    if (op == "-eq") {
        return left_val == right_val;
    }
    if (op == "-ne") {
        return left_val != right_val;
    }
    if (op == "-lt") {
        return left_val < right_val;
    }
    if (op == "-le") {
        return left_val <= right_val;
    }
    if (op == "-gt") {
        return left_val > right_val;
    }
    return op == "-ge" && left_val >= right_val;
}

}  // namespace test_expression_utils

#endif  // CJSH_CORE_SRC_BUILTIN_TEST_EXPRESSION_UTILS_H
