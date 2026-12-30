/*
  strftime_command.cpp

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

#include "dialect/modules/zsh/shell/zsh_modules.h"

#include <charconv>
#include <chrono>
#include <cstddef>
#include <ctime>
#include <iostream>
#include <optional>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "builtin_help.h"
#include "builtin_option_parser.h"
#include "error_out.h"
#include "interpreter.h"
#include "numeric_utils.h"
#include "printf_command.h"
#include "shell.h"
#include "variable_manager.h"

namespace {

int time_error(const std::string& message) {
    print_error({ErrorType::INVALID_ARGUMENT, "strftime", message, {}});
    return 1;
}

// Some strptime implementations omit %F and %s.
const char* parse_time(const std::string& input, const std::string& format, std::tm& parsed) {
    const char* cursor = input.c_str();
    std::string fields;
    for (size_t i = 0; i < format.size(); ++i) {
        if (format[i] != '%' || i + 1 == format.size()) {
            fields += format[i];
            continue;
        }
        const char specifier = format[++i];
        if (specifier == 'F') {
            fields += "%Y-%m-%d";
        } else if (specifier == 's') {
            cursor = strptime(cursor, fields.c_str(), &parsed);
            if (!cursor) {
                return nullptr;
            }
            fields.clear();
            std::time_t seconds{};
            const auto result = std::from_chars(cursor, input.data() + input.size(), seconds);
            if (result.ec != std::errc{} || !localtime_r(&seconds, &parsed)) {
                return nullptr;
            }
            cursor = result.ptr;
        } else {
            fields += '%';
            fields += specifier;
        }
    }
    return strptime(cursor, fields.c_str(), &parsed);
}

std::string time_format(const std::string& format, long nanoseconds) {
    std::string result;
    const std::string digits = std::to_string(1'000'000'000L + nanoseconds).substr(1);
    for (size_t i = 0; i < format.size(); ++i) {
        if (format[i] != '%' || i + 1 == format.size()) {
            result += format[i];
            continue;
        }
        const auto start = i++;
        size_t width = 0;
        if (format[i] >= '1' && format[i] <= '9' && i + 1 < format.size()) {
            width = static_cast<size_t>(format[i++] - '0');
        }
        if (format[i] == 'N' || format[i] == '.') {
            if (width == 0) {
                width = format[i] == 'N' ? 9 : 3;
            }
            result.append(digits, 0, width);
        } else {
            result.append(format, start, i - start + 1);
        }
    }
    return result;
}

}  // namespace

int strftime_command(const std::vector<std::string>& args, Shell& owner) {
    if (builtin_handle_help(args,
                            {"Usage: strftime [-nr] [-s NAME] FORMAT [SECONDS]",
                             "Format a time in Zsh mode. Load zsh/datetime first.",
                             "Use -r to convert formatted text to seconds.",
                             "Use -n to omit the newline. Use -s to assign the result to NAME."})) {
        return 0;
    }
    size_t first = 1;
    std::vector<BuiltinParsedShortOption> options;
    if (!builtin_parse_short_options_ex(
            args, first, "strftime", [](char ch) { return ch == 'r' || ch == 'n' || ch == 's'; },
            [](char ch) { return ch == 's'; }, options)) {
        return 1;
    }
    bool reverse = false;
    bool newline = true;
    std::optional<std::string> destination;
    for (const auto& option : options) {
        if (option.option == 's') {
            destination = option.value;
        } else if (option.option == 'r') {
            reverse = true;
        } else {
            newline = false;
        }
    }
    if (first == args.size() || (reverse && first + 1 == args.size())) {
        return time_error("missing format or time");
    }
    const auto& format = args[first++];
    std::string result;
    if (reverse) {
        tzset();
        std::tm parsed{};
        parsed.tm_mday = 1;
        parsed.tm_isdst = -1;
        const auto* end = parse_time(args[first], format, parsed);
        if (!end) {
            return time_error("time does not match the format");
        }
        if (*end != '\0') {
            std::cerr << "strftime: warning: the format matched only part of the input\n";
        }
        result = std::to_string(std::mktime(&parsed));
    } else {
        long seconds = 0;
        long fraction = 0;
        if (first == args.size()) {
            const auto now = std::chrono::system_clock::now().time_since_epoch();
            const auto whole = std::chrono::duration_cast<std::chrono::seconds>(now);
            seconds = static_cast<long>(whole.count());
            fraction = static_cast<long>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(now - whole).count());
        } else if (first + 1 != args.size() ||
                   !numeric_utils::parse_long_strict(args[first], seconds)) {
            return time_error("expected a decimal count of seconds");
        }
        auto formatted =
            format_local_time(static_cast<std::time_t>(seconds), time_format(format, fraction));
        if (!formatted) {
            return time_error("cannot format the time");
        }
        result = std::move(*formatted);
    }
    if (destination) {
        return owner.get_interpreter()->get_variable_manager().assign_variable(*destination, result)
                   ? 0
                   : 1;
    }
    std::cout << result;
    if (newline || reverse) {
        std::cout << '\n';
    }
    return std::cout ? 0 : 1;
}
