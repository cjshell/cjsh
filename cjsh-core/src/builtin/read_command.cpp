/*
  read_command.cpp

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

#include "read_command.h"

#include "builtin_help.h"
#include "builtin_option_parser.h"

#include <fcntl.h>
#include <poll.h>
#include <sys/select.h>  // IWYU pragma: keep
#include <sys/stat.h>
#include <sys/types.h>
#include <termios.h>
#include <unistd.h>
#include <algorithm>
#include <array>
#include <cstddef>

#include <cerrno>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <exception>
#include <iostream>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "cjsh_filesystem.h"
#include "coproc_command.h"
#include "error_out.h"
#include "expansion_engine.h"
#include "interpreter.h"
#include "numeric_utils.h"
#include "parser_utils.h"
#include "readonly_command.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"
#include "signal_handler.h"
#include "string_utils.h"
#include "trap_command.h"

#ifdef __APPLE__
// The standard select rejects a descriptor above FD_SETSIZE. This variant accepts a set of any
// size. The system headers select it with _DARWIN_UNLIMITED_SELECT.
extern "C" int select_any_size(int nfds, fd_set* readable, fd_set* writable, fd_set* errors,
                               struct timeval* timeout) __asm("_select$DARWIN_EXTSN");
#endif

namespace {

constexpr const char* kReadCommandName = "read";
constexpr const char* kDefaultReplyVariable = "REPLY";

struct ReadOptions : ReadLineOptions {
    ReadOptions() = default;
    explicit ReadOptions(ReadLineOptions line)
        : ReadLineOptions(std::move(line)), validate_at_assignment(true) {
    }

    bool validate_at_assignment = false;
    bool use_readline = false;
    std::string initial_text;
    std::optional<std::string> array_name;
};

class ScopedReadTerminalMode {
   public:
    ScopedReadTerminalMode(int fd, bool silent, bool unbuffered) : fd_(fd) {
        if ((!silent && !unbuffered) || isatty(fd_) == 0 || tcgetattr(fd_, &saved_) != 0) {
            return;
        }
        struct termios updated = saved_;
        if (silent) {
            updated.c_lflag &= ~static_cast<tcflag_t>(ECHO);
        }
        if (unbuffered) {
            updated.c_lflag &= ~static_cast<tcflag_t>(ICANON);
            updated.c_cc[VMIN] = 1;
            updated.c_cc[VTIME] = 0;
        }
        if (tcsetattr(fd_, TCSANOW, &updated) == 0) {
            active_ = true;
        }
    }

    ~ScopedReadTerminalMode() {
        if (active_) {
            (void)tcsetattr(fd_, TCSANOW, &saved_);
        }
    }

    ScopedReadTerminalMode(const ScopedReadTerminalMode&) = delete;
    ScopedReadTerminalMode& operator=(const ScopedReadTerminalMode&) = delete;

   private:
    int fd_{-1};
    struct termios saved_{};
    bool active_{false};
};

const std::vector<std::string>& read_help_lines() {
    static const std::vector<std::string> kHelpLines = {
        "Usage: read [-Eers] [-a array] [-d delim] [-i text] [-n nchars] [-N nchars] [-p prompt] "
        "[-t timeout] [-u fd] [name ...]",
        "Read a line from standard input and split it into fields.",
        "With no name or array, assign the record to REPLY without splitting it.",
        "",
        "Options:",
        "  -r            do not allow backslashes to escape any characters",
        "  -s            do not echo input coming from a terminal",
        "  -e            accept for Bash scripts, the terminal supplies the line editing",
        "  -E            same as -e",
        "  -i text       accept for Bash scripts, but fail with -e or -E on a terminal",
        "  -a array      assign each field to an array element",
        "  -p prompt     output PROMPT without a trailing newline before reading",
        "  -n nchars     read up to NCHARS characters before the delimiter",
        "  -N nchars     read exactly NCHARS characters, ignoring the delimiter",
        "  -d delim      continue until the first character of DELIM is read, rather than "
        "newline",
        "  -t timeout    time out after TIMEOUT seconds (fractional allowed)",
        "                A timeout of zero checks readiness without reading input.",
        "  -u fd         read from file descriptor FD instead of standard input",
        "  -z            read a saved editor line in Zsh mode"};
    return kHelpLines;
}

void clear_input_stream_state() {
    std::cin.clear();
    clearerr(stdin);
}

// Return 0, or the exit status of `read` for the first error.
int parse_read_options(const std::vector<std::string>& args, size_t& start_index,
                       ReadOptions& options, bool before_help = false) {
    std::vector<BuiltinParsedShortOption> parsed_options;
    if (!builtin_parse_short_options_ex(
            args, start_index, kReadCommandName,
            [](char option) {
                return std::string_view("rseEianNpdtu").find(option) != std::string_view::npos;
            },
            [](char option) {
                return std::string_view("ianNpdtu").find(option) != std::string_view::npos;
            },
            parsed_options)) {
        return 2;
    }

    for (const auto& option : parsed_options) {
        if (config::is_posix_mode() && option.option != 'r' && option.option != 'd') {
            print_error({ErrorType::INVALID_ARGUMENT,
                         "read",
                         "option is disabled in POSIX mode: -" + std::string(1, option.option),
                         {}});
            return 2;
        }
        const std::string option_value = option.value.value_or("");
        switch (option.option) {
            case 'a':
                if (!before_help && !is_valid_identifier(option_value)) {
                    print_error({ErrorType::INVALID_ARGUMENT,
                                 kReadCommandName,
                                 "invalid identifier: " + option_value,
                                 {}});
                    return 1;
                }
                options.array_name = option_value;
                break;
            case 'r':
                options.raw_mode = true;
                break;
            case 's':
                options.silent = true;
                break;
            case 'e':
            case 'E':
                options.use_readline = true;
                break;
            case 'i':
                options.initial_text = option_value;
                break;
            case 'n':
            case 'N':
                if (!numeric_utils::parse_int_strict(option_value, options.nchars)) {
                    print_error({ErrorType::INVALID_ARGUMENT,
                                 kReadCommandName,
                                 "invalid number of characters: " + option_value,
                                 {}});
                    return 1;
                }
                if (options.nchars < 0) {
                    print_error({ErrorType::INVALID_ARGUMENT,
                                 kReadCommandName,
                                 "negative character count: " + option_value,
                                 {}});
                    return 1;
                }
                options.exact_nchars = option.option != 'n';
                break;
            case 'p':
                options.prompt = option_value;
                break;
            case 'd':
                options.delim =
                    option_value.empty() ? std::string(1, '\0') : option_value.substr(0, 1);
                break;
            case 't': {
                // like bash, accept one optional plus sign, then digits with one optional
                // fraction. A value without digits is zero. stod would also accept nan, inf,
                // exponents, and trailing text, and a nan or infinite deadline is undefined when
                // converted to a clock duration.
                std::string_view number = option_value;
                if (!number.empty() && number.front() == '+') {
                    number.remove_prefix(1);
                }
                const bool has_digits = !number.empty() && number != ".";
                const bool valid_syntax =
                    number.find_first_not_of("0123456789.") == std::string_view::npos &&
                    std::count(number.begin(), number.end(), '.') <= 1;
                double seconds = valid_syntax ? 0.0 : -1.0;
                try {
                    if (valid_syntax && has_digits) {
                        seconds = std::stod(std::string(number));
                        // Bash rounds to microseconds. A zero result checks readiness.
                        seconds = std::round(seconds * 1e6) / 1e6;
                    }
                } catch (const std::exception&) {
                    seconds = -1.0;
                }
                if (seconds < 0.0 || !std::isfinite(seconds)) {
                    print_error({ErrorType::INVALID_ARGUMENT,
                                 kReadCommandName,
                                 "invalid timeout: " + option_value,
                                 {}});
                    return 1;
                }
                // a billion seconds is longer than any session and fits the clock.
                options.timeout_seconds = std::min(seconds, 1e9);
                options.has_timeout = true;
                break;
            }
            case 'u':
                if (!numeric_utils::parse_int_strict(option_value, options.input_fd) ||
                    options.input_fd < 0 ||
                    cjsh_filesystem::PrivateFd::contains(options.input_fd) ||
                    fcntl(options.input_fd, F_GETFD) < 0) {
                    print_error({ErrorType::INVALID_ARGUMENT,
                                 kReadCommandName,
                                 "invalid file descriptor: " + option_value,
                                 {}});
                    return 1;
                }
                break;
            default:
                break;
        }
    }

    // Without the editor, the result would silently lose the initial text.
    if (options.use_readline && !options.initial_text.empty() && isatty(options.input_fd) != 0) {
        print_error({ErrorType::INVALID_ARGUMENT,
                     kReadCommandName,
                     "-i: initial text is not supported on a terminal",
                     {}});
        return 1;
    }

    return 0;
}

// Ctrl-C ends the read of an interactive shell, as in bash and zsh. A SIGINT trap does not.
bool interrupt_ends_read() {
    return config::interactive_mode && SignalHandler::interrupt_pending() &&
           !trap_manager_has_trap(SIGINT);
}

bool read_interrupted() {
    return SignalHandler::has_pending_termination_signal() ||
           (SignalHandler::startup_interrupted() && !SignalHandler::executing_trap()) ||
           interrupt_ends_read();
}

// Return -1 when a signal ends the wait.
int poll_input_events(const InputWait& wait, int input_fd, int timeout_ms) {
    struct pollfd pfd{input_fd, POLLIN, 0};
    int poll_result = 0;
    do {
        poll_result = wait.poll(&pfd, timeout_ms);
        if (poll_result < 0 && errno == EINTR && read_interrupted()) {
            return -1;
        }
    } while (poll_result < 0 && errno == EINTR);
    return poll_result > 0 ? pfd.revents : 0;
}

bool input_is_ready(int input_fd) {
    if (pending_script_input(input_fd)) {
        return true;
    }
    // After the first consumer, the channel owns the remaining bytes.
    input_fd = script_input_fd(input_fd);
    const int events = poll_input_events(InputWait(read_interrupted), input_fd, 0);
    if (events < 0) {
        return false;
    }
#ifdef __APPLE__
    // macOS poll reports POLLNVAL for an open device such as /dev/null. select accepts the device.
    if ((events & POLLNVAL) != 0) {
        // The set has the size that the descriptor needs. Each word holds 32 descriptors.
        std::vector<std::uint32_t> readable(static_cast<size_t>(input_fd) / 32 + 1);
        readable[static_cast<size_t>(input_fd) / 32] |= std::uint32_t{1} << (input_fd % 32);
        struct timeval timeout{};
        return select_any_size(input_fd + 1, reinterpret_cast<fd_set*>(readable.data()), nullptr,
                               nullptr, &timeout) > 0;
    }
#endif
    return (events & (POLLIN | POLLHUP)) != 0;
}

// Return 1 for input, 0 at the deadline, and -1 when a signal ends the wait.
int wait_for_input(const InputWait& wait,
                   const std::optional<std::chrono::steady_clock::time_point>& deadline,
                   int input_fd) {
    if (!deadline.has_value()) {
        return 1;
    }

    const auto now = std::chrono::steady_clock::now();
    if (now >= deadline.value()) {
        return 0;
    }

    const auto remaining_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(deadline.value() - now).count();
    if (remaining_ms < 0) {
        return 0;
    }

    const int timeout_ms =
        static_cast<int>(std::min<long long>(remaining_ms, std::numeric_limits<int>::max()));

    const int events = poll_input_events(wait, input_fd, timeout_ms);
    return events < 0 ? -1 : static_cast<int>(events != 0);
}

struct ReadFileCache {
    int fd = -1;
    size_t pos = 0;
    size_t len = 0;
    char data[8192];
};

ReadFileCache g_read_cache;

}  // namespace

ReadInputStatus read_record(const ReadLineOptions& options, std::string& input) {
    clear_input_stream_state();
    if (!options.prompt.empty() && isatty(options.input_fd) != 0) {
        std::cerr << options.prompt << std::flush;
    }
    std::optional<std::chrono::steady_clock::time_point> deadline;
    if (options.has_timeout) {
        deadline = std::chrono::steady_clock::now() +
                   std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                       std::chrono::duration<double>(options.timeout_seconds));
    }

    int input_fd = script_input_fd(options.input_fd);
    if (options.has_timeout || g_read_cache.fd != input_fd) {
        read_command_flush_buffer();
    }

    ScopedReadTerminalMode terminal_mode(input_fd, options.silent, options.nchars > 0);

    bool timed_out = false;
    bool reached_eof = false;
    int read_error = 0;
    bool buffered_file = (g_read_cache.fd == input_fd);
    if (!buffered_file && !options.has_timeout) {
        struct stat input_stat{};
        // Pipes and terminals must leave subsequent readers' bytes in the kernel.
        // Only seekable regular files can safely restore unread buffered bytes.
        if (fstat(input_fd, &input_stat) == 0 && S_ISREG(input_stat.st_mode) &&
            lseek(input_fd, 0, SEEK_CUR) >= 0) {
            g_read_cache.fd = input_fd;
            g_read_cache.pos = 0;
            g_read_cache.len = 0;
            buffered_file = true;
        }
    }

    // A file does not wait for input, so a trapped signal does not cut its record.
    const auto fill_file_cache = [&]() -> bool {
        ssize_t count = -1;
        errno = EINTR;
        while (count < 0 && errno == EINTR && !SignalHandler::input_must_stop()) {
            count = read(input_fd, g_read_cache.data, sizeof(g_read_cache.data));
        }
        reached_eof = count == 0;
        read_error = count < 0 ? errno : 0;
        g_read_cache.pos = 0;
        g_read_cache.len = count > 0 ? static_cast<size_t>(count) : 0;
        return count > 0;
    };

    if (buffered_file && options.raw_mode && options.nchars < 0 && options.delim.size() == 1) {
        const char delim_char = options.delim[0];
        while (g_read_cache.pos < g_read_cache.len || fill_file_cache()) {
            const char* chunk = g_read_cache.data + g_read_cache.pos;
            const size_t avail = g_read_cache.len - g_read_cache.pos;
            const void* hit = std::memchr(chunk, static_cast<unsigned char>(delim_char), avail);
            if (hit != nullptr) {
                const size_t line_len = static_cast<const char*>(hit) - chunk;
                input.append(chunk, line_len);
                g_read_cache.pos += line_len + 1;
                break;
            }
            input.append(chunk, avail);
            g_read_cache.pos = g_read_cache.len;
        }
        if (delim_char != '\0' && !options.keep_nul) {
            (void)input.erase(std::remove(input.begin(), input.end(), '\0'), input.end());
        }
    } else {
        std::optional<InputWait> wait;
        if (!buffered_file) {
            wait.emplace(read_interrupted);
        }
        auto read_char = [&](char& out) -> bool {
            if (!wait) {
                if (g_read_cache.pos == g_read_cache.len && !fill_file_cache()) {
                    return false;
                }
                out = g_read_cache.data[g_read_cache.pos++];
                return true;
            }
            if (input_fd != options.input_fd) {
                input_fd = script_input_fd(options.input_fd);
            }
            if (const int ready = wait_for_input(*wait, deadline, input_fd); ready <= 0) {
                timed_out = ready == 0;
                read_error = ready < 0 ? EINTR : 0;
                return false;
            }
            char byte = 0;
            ssize_t count = 0;
            do {
                count = wait->read(input_fd, &byte, 1);
            } while (count < 0 &&
                     (errno == EINTR ? !read_interrupted()
                                     : cjsh_filesystem::retry_blocking_read(input_fd)));
            reached_eof = count == 0;
            if (count <= 0) {
                if (count < 0) {
                    read_error = errno;
                }
                return false;
            }
            out = byte;
            return true;
        };

        char c = 0;
        int remaining = options.nchars;
        bool escaped = false;
        const bool count_chars = remaining > 0 && MB_CUR_MAX > 1;
        std::mbstate_t state{};
        while (remaining != 0 && read_char(c)) {
            if (!options.exact_nchars && !escaped && options.delim.find(c) != std::string::npos) {
                break;
            }
            if (c == '\0' && !options.keep_nul) {
                continue;
            }
            const bool mid_char = count_chars && std::mbsinit(&state) == 0;
            if (!escaped && !options.raw_mode && c == '\\' && !mid_char) {
                input += c;
                escaped = true;
                continue;
            }
            if (!escaped && !options.raw_mode && c == '\\' && mid_char) {
                // Keep a backslash that ends an invalid multibyte sequence literal during unescape.
                input += '\\';
            }
            input += c;
            if (remaining > 0 && (!escaped || c != '\n')) {
                if (count_chars) {
                    const size_t used = std::mbrlen(&c, 1, &state);
                    if (used == static_cast<size_t>(-2)) {
                        escaped = false;
                        continue;
                    }
                    if (used == static_cast<size_t>(-1)) {
                        state = {};
                    }
                }
                --remaining;
            }
            escaped = false;
        }
        if (reached_eof && escaped) {
            input.pop_back();
        }
    }

    if (read_error != 0) {
        read_command_flush_buffer();
        if (options.errors_are_eof) {
            return input.empty() ? ReadInputStatus::EndOfFileNoData : ReadInputStatus::EndOfFile;
        }
        if (read_error != EINTR) {
            print_error({ErrorType::RUNTIME_ERROR,
                         kReadCommandName,
                         "read error: " + std::string(std::strerror(read_error)),
                         {}});
        }
        return ReadInputStatus::Error;
    }

    if (timed_out) {
        return input.empty() ? ReadInputStatus::TimeoutNoData : ReadInputStatus::Timeout;
    }

    if (reached_eof && input.empty()) {
        return ReadInputStatus::EndOfFileNoData;
    }
    if (reached_eof) {
        return ReadInputStatus::EndOfFile;
    }

    return ReadInputStatus::Success;
}

bool read_ended_by_interrupt() {
    return (SignalHandler::startup_interrupted() && !SignalHandler::executing_trap()) ||
           interrupt_ends_read();
}

bool read_input_ready(int fd) {
    read_command_flush_buffer();
    return input_is_ready(fd);
}

void ReadFields::push(size_t begin, size_t end) {
    if (heap_.empty() && count_ < stack_.size()) {
        stack_[count_++] = {begin, end};
        return;
    }
    if (heap_.empty()) {
        heap_.reserve(32);
        heap_.insert(heap_.end(), stack_.begin(), stack_.end());
    }
    heap_.emplace_back(begin, end);
    ++count_;
}

std::string unescape_read_record(const std::string& input, char continuation,
                                 std::vector<bool>& quoted) {
    std::string unescaped;
    unescaped.reserve(input.size());
    quoted.reserve(input.size());
    for (size_t i = 0; i < input.size(); ++i) {
        if (input[i] == '\\' && i + 1 < input.size()) {
            if (input[++i] != continuation) {
                unescaped += input[i];
                quoted.push_back(true);
            }
        } else {
            unescaped += input[i];
            quoted.push_back(false);
        }
    }
    return unescaped;
}

void split_read_fields(std::string_view input, const std::vector<bool>& quoted,
                       std::string_view ifs, ReadFields& fields) {
    const size_t input_size = input.size();
    const char* const input_data = input.data();
    const bool multibyte_ifs =
        MB_CUR_MAX > 1 &&
        std::any_of(ifs.begin(), ifs.end(), [](unsigned char ch) { return ch >= 0x80; });

    if (!multibyte_ifs) {
        std::array<std::uint8_t, 256> ifs_flags{};
        for (const char ch : ifs) {
            const auto uc = static_cast<unsigned char>(ch);
            ifs_flags[uc] = (ch == ' ' || ch == '\t' || ch == '\n') ? 3U : 1U;
        }
        auto delimiter = [&](size_t pos) {
            return pos < input_size && (quoted.empty() || !quoted[pos]) &&
                   (ifs_flags[static_cast<unsigned char>(input_data[pos])] & 1U) != 0;
        };
        auto whitespace = [&](size_t pos) {
            return pos < input_size && (quoted.empty() || !quoted[pos]) &&
                   (ifs_flags[static_cast<unsigned char>(input_data[pos])] & 2U) != 0;
        };

        size_t pos = 0;
        while (whitespace(pos)) {
            ++pos;
        }
        size_t start = pos;
        while (pos < input_size) {
            if (!delimiter(pos)) {
                ++pos;
                continue;
            }
            fields.push(start, pos);
            if (whitespace(pos)) {
                while (whitespace(pos)) {
                    ++pos;
                }
                if (delimiter(pos)) {
                    ++pos;
                }
            } else {
                ++pos;
            }
            while (whitespace(pos)) {
                ++pos;
            }
            start = pos;
        }
        if (start < input_size) {
            fields.push(start, input_size);
        }
        fields.line_end = input_size;
        while (fields.line_end > 0 && whitespace(fields.line_end - 1)) {
            --fields.line_end;
        }
    } else {
        std::vector<std::string_view> ifs_chars;
        std::string_view ifs_remaining = ifs;
        std::mbstate_t ifs_state{};
        while (!ifs_remaining.empty()) {
            const size_t len = string_utils::character_length(ifs_remaining, ifs_state);
            ifs_chars.push_back(ifs_remaining.substr(0, len));
            ifs_remaining.remove_prefix(len);
        }

        struct CharSpan {
            size_t offset;
            bool is_delimiter;
            bool is_whitespace;
        };
        std::vector<CharSpan> chars;
        chars.reserve(input_size);
        std::mbstate_t input_state{};
        const std::string_view input_view(input_data, input_size);
        for (size_t offset = 0; offset < input_size;) {
            const size_t len =
                string_utils::character_length(input_view.substr(offset), input_state);
            bool char_quoted = false;
            if (!quoted.empty()) {
                for (size_t b = 0; b < len; ++b) {
                    if (quoted[offset + b]) {
                        char_quoted = true;
                        break;
                    }
                }
            }
            const std::string_view ch = input_view.substr(offset, len);
            const bool is_delim = !char_quoted && std::find(ifs_chars.begin(), ifs_chars.end(),
                                                            ch) != ifs_chars.end();
            const bool is_ws = is_delim && (ch == " " || ch == "\t" || ch == "\n");
            chars.push_back({offset, is_delim, is_ws});
            offset += len;
        }

        size_t idx = 0;
        while (idx < chars.size() && chars[idx].is_whitespace) {
            ++idx;
        }
        size_t start_offset = idx < chars.size() ? chars[idx].offset : input_size;
        while (idx < chars.size()) {
            if (!chars[idx].is_delimiter) {
                ++idx;
                continue;
            }
            fields.push(start_offset, chars[idx].offset);
            if (chars[idx].is_whitespace) {
                while (idx < chars.size() && chars[idx].is_whitespace) {
                    ++idx;
                }
                if (idx < chars.size() && chars[idx].is_delimiter) {
                    ++idx;
                }
            } else {
                ++idx;
            }
            while (idx < chars.size() && chars[idx].is_whitespace) {
                ++idx;
            }
            start_offset = idx < chars.size() ? chars[idx].offset : input_size;
        }
        if (start_offset < input_size) {
            fields.push(start_offset, input_size);
        }
        size_t trim_idx = chars.size();
        while (trim_idx > 0 && chars[trim_idx - 1].is_whitespace) {
            --trim_idx;
        }
        fields.line_end = trim_idx < chars.size() ? chars[trim_idx].offset : input_size;
    }
}

bool assign_read_variable(const std::string& var_name, const std::string& value, Shell* shell) {
    if (!readonly_manager_can_assign(var_name, kReadCommandName)) {
        return false;
    }
    if (!cjsh_env::set_shell_or_local_variable_value(shell, var_name, value)) {
        print_error({ErrorType::INVALID_ARGUMENT,
                     kReadCommandName,
                     var_name + ": cannot assign variable",
                     {}});
        return false;
    }
    return true;
}

namespace {

bool assign_single_variable(const std::string& var_name, const std::string& value,
                            const ReadOptions& options, Shell* shell) {
    if (options.validate_at_assignment && !is_valid_identifier(var_name)) {
        print_error(
            {ErrorType::INVALID_ARGUMENT, kReadCommandName, "invalid identifier: " + var_name, {}});
        return false;
    }
    return assign_read_variable(var_name, value, shell);
}

bool assign_read_fields(const std::vector<std::string>& args, size_t var_begin, size_t var_count,
                        const std::string& raw, const ReadOptions& options, Shell* shell) {
    std::string ifs_storage;
    const std::string_view ifs = cjsh_env::get_ifs_delimiters_view(ifs_storage);

    std::string unescaped;
    std::vector<bool> quoted;
    if (!options.raw_mode) {
        unescaped = unescape_read_record(raw, '\n', quoted);
    }
    const std::string& input = options.raw_mode ? raw : unescaped;

    if (var_count == 0 && !options.array_name) {
        static const std::string kReplyVar(kDefaultReplyVariable);
        return assign_single_variable(kReplyVar, input, options, shell);
    }
    if (options.exact_nchars && !options.array_name) {
        for (size_t i = 0; i < var_count; ++i) {
            const std::string& val = (i == 0) ? input : std::string{};
            if (!assign_single_variable(args[var_begin + i], val, options, shell)) {
                return false;
            }
        }
        return true;
    }
    if (ifs.empty() && var_count == 1 && !options.array_name) {
        return assign_single_variable(args[var_begin], input, options, shell);
    }

    ReadFields fields;
    split_read_fields(input, quoted, ifs, fields);
    const char* const input_data = input.data();

    if (options.array_name) {
        const std::string& name = *options.array_name;
        auto& variables = shell->get_interpreter()->get_variable_manager();
        const std::string resolved = variables.resolve_nameref_reference(name);
        if (!readonly_manager_can_assign(resolved, kReadCommandName) ||
            !variables.writable(resolved, kReadCommandName)) {
            return false;
        }
        std::vector<std::string> values;
        values.reserve(fields.size());
        for (size_t i = 0; i < fields.size(); ++i) {
            const auto [begin, field_end] = fields[i];
            values.emplace_back(input_data + begin, field_end - begin);
        }
        if (config::dialect_policy().builtin.require_indexed_read &&
            variables.is_associative_array(name)) {
            print_error({ErrorType::INVALID_ARGUMENT,
                         kReadCommandName,
                         name + ": not an indexed array",
                         {}});
            return false;
        }
        return variables.set_indexed_array_elements(name, values, false);
    }
    const size_t end = fields.line_end;
    std::string field_value;
    for (size_t i = 0; i < var_count; ++i) {
        if (i < fields.size()) {
            const auto [begin, field_stop] = fields[i];
            const bool remainder = i + 1 == var_count && i + 1 < fields.size();
            size_t slice_end = remainder ? end : field_stop;
            if (remainder && !options.raw_mode && options.remainder_end) {
                const auto adjusted =
                    options.remainder_end(std::string_view(input).substr(0, end), quoted, ifs,
                                          field_stop, fields[i + 1].first);
                slice_end = std::clamp(adjusted, begin, end);
            }
            field_value.assign(input_data + begin, slice_end - begin);
        } else {
            field_value.clear();
        }
        if (!assign_single_variable(args[var_begin + i], field_value, options, shell)) {
            return false;
        }
    }
    return true;
}

int read_and_assign(const std::vector<std::string>& names, size_t start_index, size_t var_count,
                    Shell* shell, const ReadOptions& options) {
    const int error_status = config::is_posix_mode() ? 2 : 1;
    std::string input;
    const ReadInputStatus read_status = read_record(options, input);
    if (read_ended_by_interrupt()) {
        return 128 + SIGINT;
    }
    if (read_status != ReadInputStatus::Success) {
        if (read_status == ReadInputStatus::EndOfFile ||
            read_status == ReadInputStatus::EndOfFileNoData ||
            read_status == ReadInputStatus::Timeout ||
            read_status == ReadInputStatus::TimeoutNoData) {
            const bool assigned =
                assign_read_fields(names, start_index, var_count, input, options, shell);
            // In POSIX mode, an assignment error counts more than the end of input.
            if (!assigned && config::is_posix_mode()) {
                return error_status;
            }
        }
        if (read_status == ReadInputStatus::Timeout ||
            read_status == ReadInputStatus::TimeoutNoData) {
            return 128 + SIGALRM;
        }
        return 1;
    }

    return assign_read_fields(names, start_index, var_count, input, options, shell) ? 0
                                                                                    : error_status;
}

}  // namespace

int read_variables(const std::vector<std::string>& names, Shell* shell, ReadLineOptions options) {
    return read_and_assign(names, 0, names.size(), shell, ReadOptions(std::move(options)));
}

void read_command_flush_buffer() {
    if (g_read_cache.fd < 0) {
        return;
    }
    if (g_read_cache.pos < g_read_cache.len) {
        const off_t unread = static_cast<off_t>(g_read_cache.len - g_read_cache.pos);
        (void)lseek(g_read_cache.fd, -unread, SEEK_CUR);
    }
    g_read_cache.fd = -1;
    g_read_cache.pos = 0;
    g_read_cache.len = 0;
}

bool read_command_help(const std::vector<std::string>& args) {
    return builtin_handle_help(args, read_help_lines(), BuiltinHelpScanMode::FirstArgument);
}

bool is_read_target(const std::string& name) {
    const size_t bracket = name.find('[');
    return is_valid_identifier(name) ||
           (!config::is_posix_mode() && bracket != std::string::npos && name.back() == ']' &&
            bracket > 0 && bracket + 2 < name.size() &&
            is_valid_identifier(name.substr(0, bracket)));
}

int read_command(const std::vector<std::string>& args, Shell* shell) {
    if (const auto before_help = builtin_options_before_help(args); !before_help.empty()) {
        size_t end = 1;
        ReadOptions ignored;
        // Bash checks an array name only after it reads all options.
        if (const int status = parse_read_options(before_help, end, ignored, true); status != 0) {
            return status;
        }
    }
    if (read_command_help(args)) {
        return 0;
    }

    // POSIX keeps status 1 for the end of input. An error gives a greater status.
    const int error_status = config::is_posix_mode() ? 2 : 1;

    ReadOptions options;
    size_t start_index = 1;
    if (args.size() >= 2 && args[1] == "-r" &&
        (args.size() == 2 || args[2].empty() || args[2][0] != '-')) {
        options.raw_mode = true;
        start_index = 2;
    } else if (args.size() >= 2 && !args[1].empty() && args[1][0] == '-') {
        const int option_status = parse_read_options(args, start_index, options);
        if (option_status != 0) {
            return option_status;
        }
    }
    if (options.has_timeout && options.timeout_seconds == 0.0) {
        return read_input_ready(options.input_fd) ? 0 : 1;
    }

    const size_t var_count =
        options.array_name || start_index >= args.size() ? 0 : args.size() - start_index;
    for (size_t i = 0; i < var_count; ++i) {
        const std::string& name = args[start_index + i];
        if (!is_read_target(name)) {
            print_error(
                {ErrorType::INVALID_ARGUMENT, kReadCommandName, "invalid identifier: " + name, {}});
            return error_status;
        }
    }
    return read_and_assign(args, start_index, var_count, shell, options);
}
