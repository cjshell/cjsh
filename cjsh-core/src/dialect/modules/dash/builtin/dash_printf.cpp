/*
  dash_printf.cpp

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

#include "dash_builtins.h"

#include <cstddef>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include "builtin.h"
#include "error_out.h"
#include "printf_command.h"

namespace {

int invalid_directive(std::string_view directive) {
    const std::string message = directive.empty() ? "missing format character"
                                                  : std::string(directive) + ": invalid directive";
    print_error({ErrorType::INVALID_ARGUMENT, "printf", message, {}});
    return 2;
}

void numeric_error(std::string_view operand, size_t consumed, int error) {
    const char* reason = consumed == 0               ? "expected numeric value"
                         : consumed < operand.size() ? "not completely converted"
                                                     : std::strerror(error);
    print_error({ErrorType::INVALID_ARGUMENT, "printf", std::string(operand) + ": " + reason, {}});
}

constexpr PrintfRules format_rules() {
    PrintfRules rules;
    rules.extended_directives = false;
    rules.long_double = false;
    rules.multibyte_characters = false;
    rules.invalid_directive = invalid_directive;
    rules.numeric_error = numeric_error;
    return rules;
}

}  // namespace

int dash_printf(Built_ins&, const std::vector<std::string>& args) {
    size_t format_index = 1;
    if (args.size() > 1 && args[1] == "--") {
        ++format_index;
    } else if (args.size() > 1 && args[1].size() > 1 && args[1][0] == '-') {
        print_error(
            {ErrorType::INVALID_ARGUMENT, "printf", "Illegal option " + args[1].substr(0, 2), {}});
        return 2;
    }
    if (args.size() <= format_index) {
        print_error({ErrorType::INVALID_ARGUMENT, "printf", "usage: printf format [arg ...]", {}});
        return 2;
    }
    return printf_format(args, format_index, format_rules());
}
