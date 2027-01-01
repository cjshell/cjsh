/*
  zsh_read.cpp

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

#include <fcntl.h>

#include <algorithm>
#include <cmath>
#include <csignal>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "builtin.h"
#include "builtin_help.h"
#include "builtin_option_parser.h"
#include "cjsh_filesystem.h"
#include "coproc_command.h"
#include "dialect/modules/zsh/zsh_dialect.h"
#include "error_out.h"
#include "expansion_engine.h"
#include "flags.h"
#include "interpreter.h"
#include "numeric_utils.h"
#include "parser_utils.h"
#include "read_command.h"
#include "readonly_command.h"
#include "shell.h"
#include "shell_env.h"

namespace {

struct ReadOptions : ReadLineOptions {
    ReadOptions() {
        keep_nul = true;
    }

    // Read a line that the editor saved.
    bool from_stack = false;
    bool explicit_fd = false;
    // Accept one key. Only "y" gives status 0.
    bool query = false;
    // "e" prints the value without an assignment. "E" prints and assigns it.
    char echo = 0;
    bool array = false;
};

int read_error(const std::string& message, ErrorType type = ErrorType::INVALID_ARGUMENT) {
    print_error({type, "read", message, {}});
    return 1;
}

std::optional<double> parse_timeout(const std::string& text) {
    if (text.empty() || text == "." || text.find_first_not_of("0123456789.") != std::string::npos ||
        std::count(text.begin(), text.end(), '.') > 1) {
        return std::nullopt;
    }
    try {
        const double seconds = std::stod(text);
        // A billion seconds is longer than any session and fits the clock.
        return std::isfinite(seconds) ? std::optional(std::min(seconds, 1e9)) : std::nullopt;
    } catch (const std::out_of_range&) {
        return std::nullopt;
    }
}

int select_descriptor(const BuiltinParsedShortOption& option, ReadOptions& options) {
    options.explicit_fd = true;
    if (option.option == 'p') {
        options.input_fd = coprocess_input_fd();
        return options.input_fd < 0 || fcntl(options.input_fd, F_GETFD) < 0
                   ? read_error("no active coprocess")
                   : 0;
    }
    const std::string text = option.value.value_or("");
    if (!numeric_utils::parse_int_strict(text, options.input_fd) || options.input_fd < 0 ||
        (!options.from_stack && (cjsh_filesystem::PrivateFd::contains(options.input_fd) ||
                                 fcntl(options.input_fd, F_GETFD) < 0))) {
        return read_error("invalid file descriptor: " + text);
    }
    return 0;
}

// Return 0, or the exit status of `read` for the first error.
int parse_options(const std::vector<std::string>& args, size_t& first, ReadOptions& options) {
    std::vector<BuiltinParsedShortOption> parsed;
    if (!builtin_parse_short_options_ex(
            args, first, "read",
            [](char option) {
                return std::string_view("rseEAnpkqdtuz").find(option) != std::string_view::npos;
            },
            [](char option) {
                return std::string_view("dtu").find(option) != std::string_view::npos;
            },
            parsed, true, false, "kt")) {
        return 1;
    }
    const auto has = [&parsed](char flag) {
        return std::any_of(parsed.begin(), parsed.end(),
                           [flag](const auto& item) { return item.option == flag; });
    };
    options.from_stack = (options.from_stack || has('z')) && !has('k') && !has('q');
    for (const auto& option : parsed) {
        switch (option.option) {
            case 'A':
                options.array = true;
                break;
            case 'r':
                options.raw_mode = true;
                break;
            case 's':
                options.silent = true;
                break;
            case 'e':
            case 'E':
                options.echo = option.option;
                break;
            case 'q':
                options.query = true;
                options.nchars = 1;
                options.exact_nchars = true;
                options.raw_mode = true;
                break;
            case 'k':
                if (!numeric_utils::parse_int_strict(option.value.value_or("1"), options.nchars)) {
                    return read_error("invalid number of characters: " + option.value.value_or(""));
                }
                if (options.nchars < 0) {
                    return read_error("negative character count: " + option.value.value_or(""));
                }
                options.exact_nchars = true;
                options.raw_mode = true;
                break;
            case 'd':
                options.delim = option.value.value_or("").substr(0, 1);
                if (options.delim.empty()) {
                    options.delim.assign(1, '\0');
                }
                break;
            case 't': {
                const auto seconds = parse_timeout(option.value.value_or("0"));
                if (!seconds) {
                    return read_error("invalid timeout: " + option.value.value_or("0"));
                }
                options.timeout_seconds = *seconds;
                options.has_timeout = true;
                break;
            }
            case 'p':
            case 'u':
                if (const int status = select_descriptor(option, options); status != 0) {
                    return status;
                }
                break;
            default:
                break;
        }
    }
    return 0;
}

// Return the number of a positional parameter, or 0 for another name.
size_t positional_target(const std::string& name) {
    int position = 0;
    if (name.empty() || name.front() < '0' || name.front() > '9' ||
        !numeric_utils::parse_int_strict(name, position) || position <= 0 ||
        static_cast<size_t>(position) >= ExpansionEngine::MAX_EXPANSION_SIZE) {
        return 0;
    }
    return static_cast<size_t>(position);
}

bool store_value(const std::string& name, const std::string& value, const ReadOptions& options,
                 Shell* shell) {
    if (options.echo) {
        std::cout << value;
        if (options.nchars < 0) {
            std::cout << '\n';
        }
        if (options.echo == 'e') {
            return true;
        }
    }
    if (const size_t position = positional_target(name)) {
        auto parameters = flags::get_positional_parameters();
        if (position > parameters.size()) {
            parameters.resize(position);
        }
        parameters[position - 1] = value;
        flags::set_positional_parameters(parameters);
        return true;
    }
    return assign_read_variable(name, value, shell);
}

bool store_array(const std::string& name, std::string_view input, ReadFields& fields,
                 const ReadOptions& options, Shell* shell) {
    auto* interpreter = shell->get_interpreter();
    auto& variables = interpreter->get_variable_manager();
    const std::string resolved = variables.resolve_nameref_reference(name);
    if (options.echo != 'e' &&
        (!readonly_manager_can_assign(resolved, "read") || !variables.writable(resolved, "read"))) {
        return false;
    }
    std::vector<std::string> values;
    values.reserve(fields.size() + 1);
    for (size_t i = 0; i < fields.size(); ++i) {
        values.emplace_back(input.substr(fields[i].first, fields[i].second - fields[i].first));
    }
    // A separator at the end starts one more field.
    if (fields.size() == 0 || fields[fields.size() - 1].second < input.size()) {
        values.emplace_back();
    }
    if (options.echo) {
        for (const auto& value : values) {
            std::cout << value << '\n';
        }
        if (options.echo == 'e') {
            return true;
        }
    }
    // The read status stays when a special parameter rejects the array.
    return variables.set_indexed_array_elements(name, values, false) || interpreter->line_stopped();
}

// A backslash in IFS separates fields, but still escapes characters in the last variable.
void remove_escapes(std::string& value) {
    size_t out = 0;
    for (size_t i = 0; i < value.size(); ++i) {
        if (value[i] == '\\' && ++i == value.size()) {
            break;
        }
        value[out++] = value[i];
    }
    value.resize(out);
}

// A saved line can end in a backslash that escapes nothing.
void remove_open_escape(std::string& line) {
    const size_t last = line.find_last_not_of('\\');
    const size_t count = line.size() - (last == std::string::npos ? 0 : last + 1);
    if (count % 2 != 0) {
        line.pop_back();
    }
}

bool assign_fields(const std::vector<std::string>& names, std::string line,
                   const ReadOptions& options, Shell* shell) {
    std::string ifs_storage;
    const std::string_view ifs = cjsh_env::get_ifs_delimiters_view(ifs_storage);
    const bool backslash_ifs = ifs.find('\\') != std::string_view::npos;
    const char continuation = options.delim.front();
    std::vector<bool> quoted;
    if (!options.raw_mode && !backslash_ifs) {
        if (options.from_stack) {
            remove_open_escape(line);
        }
        line = unescape_read_record(line, continuation, quoted);
    }
    if (!options.array && (options.nchars >= 0 || (ifs.empty() && names.size() == 1))) {
        return store_value(names.front(), line, options, shell);
    }

    // The last scalar reads the rest of the saved line, including embedded delimiters.
    const size_t stop = options.from_stack ? line.find(continuation) : std::string::npos;
    ReadFields fields;
    if (options.array) {
        const auto input = std::string_view(line).substr(0, stop);
        split_read_fields(input, quoted, ifs, fields);
        return store_array(names.front(), input, fields, options, shell) &&
               (!options.from_stack || stop != std::string::npos);
    }
    split_read_fields(line, quoted, ifs, fields);
    size_t end = fields.line_end;
    if (stop != std::string::npos && names.size() > 1 &&
        (fields.size() < names.size() - 1 || fields[names.size() - 2].second >= stop)) {
        size_t count = fields.size();
        while (count && fields[count - 1].first >= stop) {
            --count;
        }
        fields.truncate(count);
        if (count) {
            fields[count - 1].second = std::min(fields[count - 1].second, stop);
        }
        end = std::min(end, stop);
    }
    // Trim IFS whitespace even after a backslash in the final variable.
    while (end > 0 && std::string_view(" \t\n").find(line[end - 1]) != std::string_view::npos &&
           ifs.find(line[end - 1]) != std::string_view::npos) {
        --end;
    }
    std::string value;
    for (size_t i = 0; i < names.size(); ++i) {
        value.clear();
        if (i < fields.size()) {
            const auto [begin, field_end] = fields[i];
            const bool last = i + 1 == names.size();
            value.assign(line, begin, (last ? std::max(begin, end) : field_end) - begin);
            if (last && backslash_ifs && !options.raw_mode) {
                remove_escapes(value);
            }
        }
        if (!store_value(names[i], value, options, shell)) {
            return false;
        }
    }
    return true;
}

// Take the prompt from NAME?PROMPT. Choose the default name.
int prepare_names(std::vector<std::string>& names, ReadOptions& options) {
    if (!names.empty()) {
        if (const auto query = names.front().find('?'); query != std::string::npos) {
            options.prompt = names.front().substr(query + 1);
            if (query == 0) {
                names.erase(names.begin());
            } else {
                names.front().resize(query);
            }
        }
    }
    if (options.array) {
        if (names.size() > 1) {
            return read_error("expected one array name");
        }
        if (names.empty()) {
            names.emplace_back("reply");
        }
        return is_valid_identifier(names.front())
                   ? 0
                   : cjsh_env::script_error_exit(read_error("invalid array name"));
    }
    if (names.empty()) {
        names.emplace_back("REPLY");
    }
    return 0;
}

}  // namespace

int zsh_read(Built_ins& builtins, const std::vector<std::string>& args) {
    const bool getln = args.front() == "getln";
    if (getln &&
        builtin_handle_help(args,
                            {"Usage: getln [name ...]",
                             "Read a saved editor line. Preserve backslashes. See read -rz."},
                            BuiltinHelpScanMode::FirstArgument)) {
        return 0;
    }
    if (const auto before_help = builtin_options_before_help(args); !before_help.empty()) {
        size_t end = 1;
        ReadOptions ignored;
        if (const int status = parse_options(before_help, end, ignored); status != 0) {
            return status;
        }
    }
    if (read_command_help(args)) {
        return 0;
    }

    ReadOptions options;
    options.from_stack = options.raw_mode = getln;
    size_t first = 1;
    if (args.size() > 1 && !args[1].empty() && args[1].front() == '-') {
        if (const int status = parse_options(args, first, options); status != 0) {
            return status;
        }
    }
    std::vector<std::string> names(args.begin() + static_cast<std::ptrdiff_t>(first), args.end());
    if (const int status = prepare_names(names, options); status != 0) {
        return status;
    }

    std::unique_ptr<FILE, decltype(&std::fclose)> terminal(nullptr, &std::fclose);
    if (options.nchars >= 0 && !options.explicit_fd) {
        terminal.reset(std::fopen("/dev/tty", "r"));
        if (!terminal) {
            return read_error("cannot open the terminal", ErrorType::RUNTIME_ERROR);
        }
        options.input_fd = fileno(terminal.get());
    }
    if (!options.from_stack && options.has_timeout && options.timeout_seconds == 0.0) {
        if (!read_input_ready(options.input_fd)) {
            return 1;
        }
        options.has_timeout = false;
    }
    if (!options.array) {
        for (const auto& name : names) {
            if (!is_read_target(name) && positional_target(name) == 0) {
                return cjsh_env::script_error_exit(read_error("invalid identifier: " + name));
            }
        }
    }

    Shell* shell = builtins.owner_shell();
    if (options.from_stack) {
        auto line = shell->dialect_editor().pop_line();
        const bool nonempty = line && !line->empty();
        const bool assigned = assign_fields(names, std::move(line).value_or(""), options, shell);
        return nonempty && assigned ? 0 : 1;
    }

    std::string input;
    const auto status = read_record(options, input);
    if (read_ended_by_interrupt()) {
        return 128 + SIGINT;
    }
    const bool complete = status == ReadInputStatus::Success;
    if (options.query) {
        const bool yes = input == "y" || input == "Y";
        if (!store_value(names.front(), yes ? "y" : "n", options, shell)) {
            return 1;
        }
        return complete ? (yes ? 0 : 1) : 2;
    }
    const bool assigned =
        status != ReadInputStatus::Error && assign_fields(names, std::move(input), options, shell);
    return complete && assigned ? 0 : 1;
}

// Zsh keeps the line as it is, up to a NUL byte. The number at its start selects the item.
std::optional<long> config::zsh_select_answer(Shell* shell) {
    ReadOptions options;
    options.raw_mode = true;
    std::string line;
    const auto status = read_record(options, line);
    if (read_ended_by_interrupt()) {
        return std::nullopt;
    }
    line.resize(std::min(line.size(), line.find('\0')));
    // The end of the input also clears REPLY. The last line does not need a newline.
    if (!assign_read_variable("REPLY", line, shell) ||
        (status != ReadInputStatus::Success && status != ReadInputStatus::EndOfFile)) {
        return std::nullopt;
    }
    return std::strtol(line.c_str(), nullptr, 10);
}
