/*
  dash_read.cpp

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

#include "dash_builtins.h"

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "builtin.h"
#include "builtin_option_parser.h"
#include "error_out.h"
#include "interpreter_error.h"
#include "read_command.h"

namespace {

// An escaped byte does not cancel a pending trim after the final separator.
size_t remainder_end(std::string_view input, const std::vector<bool>& quoted, std::string_view ifs,
                     size_t field_end, size_t next_word) {
    size_t end = field_end;
    for (size_t i = next_word; i < input.size(); ++i) {
        if (quoted[i]) {
            continue;
        }
        const char ch = input[i];
        const bool space =
            (ch == ' ' || ch == '\t' || ch == '\n') && ifs.find(ch) != std::string_view::npos;
        end = space ? std::min(end, i) : input.size();
    }
    return end;
}

}  // namespace

int dash_read(Built_ins& state, const std::vector<std::string>& args) {
    size_t first = 1;
    std::vector<BuiltinParsedShortOption> options;
    if (!builtin_parse_short_options_ex(
            args, first, "read", [](char flag) { return flag == 'r' || flag == 'p'; },
            [](char flag) { return flag == 'p'; }, options)) {
        return 2;
    }
    if (first >= args.size()) {
        print_error({ErrorType::INVALID_ARGUMENT, "read", "arg count", {}});
        return 2;
    }
    ReadLineOptions line;
    line.errors_are_eof = true;
    line.remainder_end = remainder_end;
    for (const auto& option : options) {
        if (option.option == 'p') {
            line.prompt = *option.value;
        } else {
            line.raw_mode = true;
        }
    }
    std::vector<std::string> names;
    names.reserve(args.size() - first);
    for (size_t i = first; i < args.size(); ++i) {
        names.push_back(args[i].substr(0, args[i].find('=')));
    }
    try {
        return read_variables(names, state.owner_shell(), std::move(line));
    } catch (const InterpreterError& error) {
        print_error({ErrorType::INVALID_ARGUMENT, "read", error.what(), {}});
        return 2;
    }
}
