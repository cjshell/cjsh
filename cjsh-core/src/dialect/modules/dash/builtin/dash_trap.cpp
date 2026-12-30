/*
  dash_trap.cpp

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

#include "dash_signals.h"

#include <cstddef>
#include <iostream>
#include <string>
#include <vector>

#include "builtin.h"
#include "builtin_option_parser.h"
#include "dash_builtins.h"
#include "error_out.h"
#include "trap_command.h"

int dash_trap(Built_ins&, const std::vector<std::string>& args) {
    size_t first = 1;
    if (!builtin_parse_short_options(args, first, "trap", [](char) { return false; })) {
        return posix_special_builtin_error(2);
    }
    if (first == args.size()) {
        for (const auto& [signal, action] : trap_manager_list_traps(TrapListing::Active)) {
            if (signal >= 0) {
                std::cout << "trap -- " << dash_quote(action) << ' ' << dash_signal_name(signal)
                          << '\n';
            }
        }
        return 0;
    }
    const auto& word = args[first];
    const bool numeric = !word.empty() && word.find_first_not_of("0123456789") == std::string::npos;
    const std::string action = numeric || first + 1 == args.size() ? "-" : args[first++];
    for (; first < args.size(); ++first) {
        const auto signal = dash_signal_number(args[first]);
        if (!signal) {
            print_error({ErrorType::INVALID_ARGUMENT, "trap", args[first] + ": bad trap", {}});
            return 1;
        }
        trap_manager_update(*signal, action);
    }
    return 0;
}
