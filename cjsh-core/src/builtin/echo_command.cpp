/*
  echo_command.cpp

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

#include "echo_command.h"
#include "shell_env.h"

#include <unistd.h>

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "builtin_help.h"
#include "builtin_option_parser.h"
#include "cjsh_filesystem.h"
#include "error_out.h"
#include "interpreter.h"
#include "numeric_utils.h"
#include "parser_utils.h"
#include "prompt.h"
#include "shell.h"
#include "shell_dialect.h"

namespace {

bool is_octal_digit(char c) {
    return c >= '0' && c <= '7';
}

bool is_valid_echo_option(const std::string& option) {
    if (option.length() <= 1 || option[0] != '-') {
        return false;
    }

    for (size_t i = 1; i < option.length(); ++i) {
        char c = option[i];
        if (c != 'e' && c != 'n' && (c != 'E')) {
            return false;
        }
    }

    return true;
}

void apply_echo_option(const std::string& option, bool& interpret_escapes, bool& append_newline) {
    for (size_t i = 1; i < option.length(); ++i) {
        switch (option[i]) {
            case 'e':
                interpret_escapes = true;
                break;
            case 'E':
                interpret_escapes = false;
                break;
            case 'n':
                append_newline = false;
                break;
        }
    }
}

unsigned int consume_octal_digits(std::string_view text, size_t& i, unsigned int value,
                                  size_t max_digits) {
    size_t digits = 0;
    while (digits < max_digits && i + 1 < text.length() && is_octal_digit(text[i + 1])) {
        ++i;
        value = value * 8U + static_cast<unsigned int>(text[i] - '0');
        ++digits;
    }
    return value;
}

bool parse_hex_byte(std::string_view text, size_t& i, unsigned int& value) {
    if (i + 1 >= text.length() || !is_hex_digit(text[i + 1])) {
        return false;
    }

    ++i;
    int high = from_hex_digit(text[i]);
    if (high < 0) {
        return false;
    }
    value = static_cast<unsigned int>(high);

    if (i + 1 < text.length() && is_hex_digit(text[i + 1])) {
        ++i;
        int low = from_hex_digit(text[i]);
        if (low < 0) {
            return false;
        }
        value = value * 16U + static_cast<unsigned int>(low);
    }

    return true;
}

}  // namespace

bool append_echo_escapes(std::string& out, std::string_view input, bool print) {
    const bool zsh_print = print && config::is_zsh_mode();

    size_t i = 0;
    while (i < input.length()) {
        if (input[i] != '\\') {
            const size_t escape = input.find('\\', i);
            out.append(input, i, escape - i);
            if (escape == std::string::npos) {
                break;
            }
            i = escape;
        }
        if (++i == input.size()) {
            out += '\\';
            break;
        }
        const auto c = static_cast<unsigned char>(input[i]);

        switch (c) {
            case 'a':
                out += '\a';
                break;
            case 'b':
                out += '\b';
                break;
            case 'c':
                return false;
            case 'e':
                out += '\x1B';
                break;
            case 'E':
                out +=
                    config::is_posix_mode() || (!print && config::is_zsh_mode()) ? "\\E" : "\x1B";
                break;
            case 'f':
                out += '\f';
                break;
            case 'n':
                out += '\n';
                break;
            case 'r':
                out += '\r';
                break;
            case 't':
                out += '\t';
                break;
            case 'v':
                out += '\v';
                break;
            case 'x': {
                unsigned int value = 0;
                if (parse_hex_byte(input, i, value)) {
                    out += static_cast<char>(static_cast<unsigned char>(value));
                } else if (config::is_zsh_mode()) {
                    out += '\0';
                } else {
                    out += "\\x";
                }
                break;
            }
            case 'u':
            case 'U': {
                const size_t max_digits = (c == 'u') ? 4U : 8U;
                uint32_t codepoint = 0;
                size_t digits = 0;
                while (digits < max_digits && i + 1 < input.length() &&
                       is_hex_digit(input[i + 1])) {
                    ++i;
                    codepoint = codepoint * 16U + static_cast<uint32_t>(from_hex_digit(input[i]));
                    ++digits;
                }
                if (digits == 0 && !config::is_zsh_mode()) {
                    out += '\\';
                    out += static_cast<char>(c);
                } else {
                    append_utf8(out, codepoint);
                }
                break;
            }
            case '0': {
                unsigned int value = 0;
                if (!print && config::is_zsh_mode()) {
                    // Zsh accepts a sign or an x prefix in the three bytes after \0.
                    const size_t begin = i;
                    if (i + 1 < input.size() && input[i + 1] == 'x') {
                        ++i;
                        (void)parse_hex_byte(input, i, value);
                    } else {
                        while (i - begin < 3 && i + 1 < input.size() &&
                               std::isspace(static_cast<unsigned char>(input[i + 1]))) {
                            ++i;
                        }
                        bool negative = false;
                        if (i - begin < 3 && i + 1 < input.size() &&
                            (input[i + 1] == '-' || input[i + 1] == '+')) {
                            negative = input[++i] == '-';
                        }
                        value = consume_octal_digits(input, i, 0U, 3 - (i - begin));
                        if (negative) {
                            value = 0U - value;
                        }
                    }
                } else {
                    value = consume_octal_digits(input, i, 0U, zsh_print ? 2 : 3);
                }
                out += static_cast<char>(static_cast<unsigned char>(value));
                break;
            }
            case '1':
            case '2':
            case '3':
            case '4':
            case '5':
            case '6':
            case '7': {
                if (!config::is_posix_mode() && !zsh_print) {
                    // Bash and zsh accept an octal value only after a zero.
                    out += '\\';
                    out += static_cast<char>(c);
                    break;
                }
                unsigned int value =
                    consume_octal_digits(input, i, static_cast<unsigned int>(c - '0'), 2);
                out += static_cast<char>(static_cast<unsigned char>(value));
                break;
            }
            case '\\':
                out += '\\';
                break;
            default:
                if (!zsh_print) {
                    out += '\\';
                }
                out += static_cast<char>(c);
                break;
        }

        ++i;
    }

    return true;
}

std::string format_echo(const std::vector<std::string>& args) {
    // A name reference for POSIXLY_CORRECT can evaluate an array subscript.
    auto* interpreter = shell ? shell->get_interpreter() : nullptr;
    if (args.size() == 2 && (args[1].empty() || args[1].front() != '-') &&
        args[1].find('\\') == std::string::npos &&
        (!interpreter || !interpreter->get_variable_manager().has_any_nameref())) {
        return args[1] + '\n';
    }
    static const std::string kPosixlyCorrect = "POSIXLY_CORRECT";
    bool append_newline = true;
    bool interpret_escapes = config::is_zsh_mode();
    bool posixly_correct = cjsh_env::shell_variable_is_set(kPosixlyCorrect);
    if (shell && shell->get_shell_option(ShellOption::XpgEcho)) {
        interpret_escapes = true;
    }
    const bool escapes_only = interpret_escapes && (posixly_correct || config::is_posix_mode());
    bool allow_options =
        !escapes_only && (!posixly_correct || (args.size() > 1 && args[1] == "-n"));

    size_t arg_idx = 1;
    if (allow_options) {
        while (arg_idx < args.size() && is_valid_echo_option(args[arg_idx])) {
            apply_echo_option(args[arg_idx], interpret_escapes, append_newline);
            ++arg_idx;
        }
    }
    interpret_escapes = interpret_escapes || posixly_correct;

    std::string out;
    size_t size = args.size() - arg_idx + 1;
    for (size_t i = arg_idx; i < args.size(); ++i) {
        size += args[i].size();
    }
    out.reserve(size);
    for (size_t i = arg_idx; i < args.size(); ++i) {
        if (i > arg_idx) {
            out += ' ';
        }
        if (!interpret_escapes) {
            out += args[i];
        } else if (!append_echo_escapes(out, args[i])) {
            return out;
        }
    }
    if (append_newline) {
        out += '\n';
    }
    return out;
}

static int write_output(const std::string& out) {
    const size_t written = std::fwrite(out.data(), 1, out.size(), stdout);
    // A pipe reader can wait for these bytes before it sends the shell more input.
    return std::fflush(stdout) == 0 && written == out.size() ? 0 : 1;
}

int echo_command(const std::vector<std::string>& args) {
    return write_output(format_echo(args));
}

int print_command(const std::vector<std::string>& args) {
    if (builtin_handle_help(args, {"Usage: print [-lnNPr] [-u FD] [-s|-S|-z] [--] [STRING ...]",
                                   "Write the strings with spaces between them.",
                                   "Use -r for literal text. Use -n to omit the final newline.",
                                   "Use -l to separate strings with newlines.",
                                   "Use -P to expand Zsh prompt escapes.",
                                   "Use -N to separate and terminate records with a null byte.",
                                   "Use -s to add a history event. Use -S to split its words.",
                                   "Use -z to put the text in the Zsh editor."})) {
        return 0;
    }
    bool expand_prompt = false;
    char destination = 0;
    bool null_terminated = false;
    bool raw = false;
    bool newline = true;
    char separator = ' ';
    size_t first = 1;
    int fd = STDOUT_FILENO;
    std::vector<BuiltinParsedShortOption> options;
    if (!builtin_parse_short_options_ex(
            args, first, "print",
            [](char flag) {
                return std::string_view("lnNPruSsz").find(flag) != std::string_view::npos;
            },
            [](char flag) { return flag == 'u'; }, options, true, false, {},
            BuiltinOptionEnd::DashOrNumber)) {
        return 1;
    }
    for (const auto& option : options) {
        if (option.option == 'n') {
            newline = false;
        } else if (option.option == 'r') {
            raw = true;
        } else if (option.option == 'N') {
            null_terminated = true;
        } else if (option.option == 's' || option.option == 'S' || option.option == 'z' ||
                   option.option == 'u') {
            if (destination != 0 && destination != option.option) {
                print_error(
                    {ErrorType::INVALID_ARGUMENT, "print", "select one output destination", {}});
                return 1;
            }
            destination = option.option;
            if (destination == 'u' &&
                (!option.value || !numeric_utils::parse_int_strict(*option.value, fd) || fd < 0)) {
                print_error({ErrorType::INVALID_ARGUMENT, "print", "invalid file descriptor", {}});
                return 1;
            }
        } else if (option.option == 'P') {
            expand_prompt = true;
        } else if (option.option == 'l') {
            separator = '\n';
        }
    }
    if (destination == 'S' && args.size() - first > 1) {
        print_error({ErrorType::INVALID_ARGUMENT, "print", "-S takes one argument", {}});
        return 1;
    }
    std::vector<std::string> words;
    if (destination != 0 && destination != 'u') {
        newline = false;
        separator = ' ';
    } else if (null_terminated && separator == ' ') {
        separator = '\0';
    }
    const auto output = [&](const std::string& text) {
        if (destination == 'z') {
            shell->zsh.editor.push(text, text.size());
            return 0;
        }
        if (destination == 's') {
            shell->zsh.history.add(text, std::move(words));
            return 0;
        }
        if (destination == 'S') {
            shell->zsh.history.add(text);
            return 0;
        }
        if (fd == STDOUT_FILENO) {
            return write_output(text);
        }
        const auto result = cjsh_filesystem::write_all(fd, text);
        if (result.is_error()) {
            print_error({ErrorType::RUNTIME_ERROR, "print", result.error(), {}});
            return 1;
        }
        return 0;
    };
    std::string out;
    for (size_t i = first; i < args.size(); ++i) {
        if (i != first) {
            out += separator;
        }
        const auto begin = out.size();
        if (raw) {
            out += args[i];
        } else if (!append_echo_escapes(out, args[i], true)) {
            return output(out);
        }
        if (expand_prompt) {
            out.replace(begin, std::string::npos, prompt::decode_zsh_prompt(out.substr(begin)));
        }
        if (destination == 's') {
            words.push_back(out.substr(begin));
        }
    }
    if (newline) {
        out += null_terminated ? '\0' : '\n';
    }
    return output(out);
}
