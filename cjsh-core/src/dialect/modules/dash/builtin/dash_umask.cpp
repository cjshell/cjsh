/*
  dash_umask.cpp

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

#include <sys/stat.h>
#include <sys/types.h>

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "builtin.h"
#include "builtin_option_parser.h"
#include "error_out.h"
#include "umask_command.h"

namespace {

bool symbolic_mask(const std::string& operand, mode_t current, mode_t& result) {
    // Dash reads copies and conditional execute bits from the initial permissions.
    constexpr std::string_view sources = "ogu";
    const mode_t permissions = (~current) & 0777;
    std::string mode;
    bool in_permissions = false;
    for (const char ch : operand) {
        if (ch == 't') {
            return false;
        }
        if (ch == ',') {
            in_permissions = false;
        } else if (ch == '=' || ch == '+' || ch == '-') {
            in_permissions = true;
        }

        const auto source = sources.find(ch);
        if (in_permissions && source != std::string_view::npos) {
            const auto bits = permissions >> (3 * source);
            if (bits & S_IROTH) {
                mode += 'r';
            }
            if (bits & S_IWOTH) {
                mode += 'w';
            }
            if (bits & S_IXOTH) {
                mode += 'x';
            }
        } else if (in_permissions && ch == 'X') {
            if (permissions & (S_IXUSR | S_IXGRP | S_IXOTH)) {
                mode += 'x';
            }
        } else {
            mode += ch;
        }
    }
    // A final clause without an operator leaves all permissions intact.
    if (!in_permissions) {
        mode += '+';
    }
    return parse_symbolic_umask(mode, current, result);
}

}  // namespace

int dash_umask(Built_ins&, const std::vector<std::string>& args) {
    size_t first = 1;
    if (!builtin_parse_short_options(args, first, "umask",
                                     [](char option) { return option == 'S'; })) {
        return 2;
    }
    if (first == args.size()) {
        return umask_command(args);
    }

    const auto& operand = args[first];
    if (!operand.empty() && operand.front() >= '0' && operand.front() <= '9') {
        if (operand.find_first_not_of("01234567") != std::string::npos) {
            print_error({ErrorType::INVALID_ARGUMENT, "umask", "Illegal number: " + operand, {}});
            return 2;
        }
        // Dash checks every digit but applies only the final nine permission bits.
        return umask_command(
            {"umask", operand.substr(operand.size() > 3 ? operand.size() - 3 : 0)});
    }

    const mode_t current = umask(0);
    (void)umask(current);
    mode_t mask = 0;
    if (!symbolic_mask(operand, current, mask)) {
        print_error({ErrorType::INVALID_ARGUMENT, "umask", "Illegal mode: " + operand, {}});
        return 2;
    }
    (void)umask(mask);
    return 0;
}
