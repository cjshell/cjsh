/*
  shell_input.cpp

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

#include "shell_env.h"

#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <cstddef>

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "cjsh_filesystem.h"
#include "error_out.h"
#include "grammar_rules.h"
#include "interpreter.h"
#include "interpreter_utils.h"
#include "parser.h"
#include "prompt.h"
#include "read_command.h"
#include "shell.h"
#include "shell_dialect.h"
#include "signal_handler.h"
#include "syntax_parser.h"

namespace cjsh_filesystem {

Result<std::string> ScriptInput::prepare(const std::string& path, bool require_regular_file) {
    const int minimum = config::dialect_policy().startup.script_descriptor_minimum;
    if (!minimum || require_regular_file) {
        return read_file_content(path, require_regular_file);
    }
    descriptor.reset(ScopedFd(::open(path.c_str(), O_RDONLY | O_CLOEXEC)));
    if (descriptor.get() >= 0 && descriptor.get() < minimum) {
        ScopedFd copy(dup_cloexec(descriptor.get(), minimum));
        if (copy.get() < 0) {
            error = errno;
            failed_descriptor = descriptor.get();
            return Result<std::string>::error(std::strerror(error));
        }
        descriptor.reset(std::move(copy));
    }
    struct stat info{};
    if (descriptor.get() < 0 || fstat(descriptor.get(), &info) != 0 || S_ISDIR(info.st_mode)) {
        error = S_ISDIR(info.st_mode) ? EISDIR : errno;
        return Result<std::string>::error(std::strerror(error));
    }
    return Result<std::string>::ok({});
}

}  // namespace cjsh_filesystem

void remove_null_bytes(std::string& text) {
    (void)text.erase(std::remove(text.begin(), text.end(), '\0'), text.end());
}

namespace {
// Like Bash, take a file with a NUL byte in its first line as a program. After a #! line, the
// second line decides.
bool starts_like_binary(std::string_view text) {
    size_t end = text.find('\n');
    if (text.substr(0, 2) == "#!" && end != std::string_view::npos) {
        end = text.find('\n', end + 1);
    }
    return text.substr(0, end).find('\0') != std::string_view::npos;
}

int finish_input(int status) {
    const auto& startup = config::dialect_policy().startup;
    if (shell && !cjsh_env::exit_requested() && startup.fixed_eof_retries &&
        shell->get_shell_option(ShellOption::Ignoreeof)) {
        for (unsigned i = 0; i < startup.fixed_eof_retries; ++i) {
            std::cerr << '\n' << startup.eof_warning << '\n';
        }
    }
    return read_exit_code_or(status);
}

// Stop when the script reader requests its input or when the consumer closes the socket.
void forward_input(int channel, int source, std::string_view prefix) {
    reset_child_signals();
    cjsh_filesystem::close_unrelated(channel, {source});
    if (cjsh_filesystem::write_all(channel, prefix).is_error()) {
        return;
    }
    pollfd streams[] = {{channel, POLLIN, 0}, {source, POLLIN, 0}};
    char data[BUFSIZ];
    for (;;) {
        const int ready = poll(streams, 2, -1);
        if (ready < 0 && errno == EINTR) {
            continue;
        }
        if (ready <= 0 || streams[0].revents) {
            return;
        }
        const auto count = read(source, data, sizeof(data));
        if (count < 0 && errno == EINTR) {
            continue;
        }
        if (count <= 0 ||
            cjsh_filesystem::write_all(channel, {data, static_cast<size_t>(count)}).is_error()) {
            return;
        }
    }
}

bool same_input(const struct stat& identity, int fd) {
    struct stat current{};
    return fstat(fd, &current) == 0 && identity.st_dev == current.st_dev &&
           identity.st_ino == current.st_ino;
}

// Keep unread bytes in a queue that all readers inherit. A builtin consumes only
// the bytes it needs. An external program can also need the rest of the input.
struct ScriptRemainder {
    explicit ScriptRemainder(std::string_view& bytes)
        : pending(bytes), previous(std::exchange(active, this)) {
        valid = fstat(STDIN_FILENO, &identity) == 0;
        if (valid && S_ISREG(identity.st_mode)) {
            offset = lseek(STDIN_FILENO, 0, SEEK_CUR);
        }
    }
    ~ScriptRemainder() {
        active = previous;
    }
    ScriptRemainder(const ScriptRemainder&) = delete;
    ScriptRemainder& operator=(const ScriptRemainder&) = delete;

    bool has_pending_input() const {
        // A parent can refill the shared channel after it starts a background reader.
        // A foreground child must read the original descriptor if the channel is empty.
        return !pending.empty() || (reader.get() >= 0 && owner != getpid() &&
                                    (probe(reader.get()) > 0 || relay_announced()));
    }

    bool matches(int fd) const {
        if (!valid || !has_pending_input() || !same_input(identity, fd)) {
            return false;
        }
        // A read past the buffered text can advance the shared offset. A separate
        // open at the start of the same file does not have the buffered prefix.
        if (offset >= 0 && lseek(fd, 0, SEEK_CUR) < offset) {
            return false;
        }
        return (fcntl(fd, F_GETFL) & O_ACCMODE) != O_WRONLY;
    }

    bool fill() {
        if (queued || pending.empty()) {
            return true;
        }
        const auto count = send(writer.get(), pending.data(), pending.size(), MSG_DONTWAIT);
        if (count < 0) {
            reader.reset();
            writer.reset();
            notice_reader.reset();
            notice_writer.reset();
            return false;
        }
        queued = static_cast<size_t>(count);
        return true;
    }

    bool reserve(int minimum) {
        if (reader.get() >= 0) {
            return fill();
        }
        if (owner != getpid()) {
            errno = EMFILE;
            return false;
        }
        int sockets[2];
        if (socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) < 0) {
            return false;
        }
        // Keep closed standard descriptors closed. Leave space for a pipeline.
        const auto protect = [minimum](int fd) {
            cjsh_filesystem::ScopedFd socket(fd);
            if (fd >= minimum && cjsh_filesystem::set_close_on_exec(fd).is_ok()) {
                return socket;
            }
            return cjsh_filesystem::ScopedFd(cjsh_filesystem::dup_cloexec(fd, minimum));
        };
        auto in = protect(sockets[0]);
        auto out = protect(sockets[1]);
        int notices[2];
        if (in.get() < 0 || out.get() < 0 || pipe(notices) < 0) {
            return false;
        }
        auto notice_in = protect(notices[0]);
        auto notice_out = protect(notices[1]);
        if (notice_in.get() < 0 || notice_out.get() < 0 || write(in.get(), "1", 1) != 1) {
            return false;
        }
        reader.reset(std::move(in));
        writer.reset(std::move(out));
        notice_reader.reset(std::move(notice_in));
        notice_writer.reset(std::move(notice_out));
        return fill();
    }

    static ssize_t receive(int fd, char* data, size_t size, int flags) {
        ssize_t count;
        do {
            count = recv(fd, data, size, flags | MSG_DONTWAIT);
        } while (count < 0 && errno == EINTR);
        return count;
    }

    static ssize_t probe(int fd, int flags = MSG_PEEK) {
        char byte = 0;
        return receive(fd, &byte, 1, flags);
    }

    // A background job can share the queue across command boundaries. Remove each
    // script line before the command can release a reader in another process.
    void consume(size_t bytes) {
        if (queued) {
            char discard[BUFSIZ];
            const auto count = receive(reader.get(), discard, std::min(bytes, sizeof(discard)), 0);
            queued = count > 0 ? queued - static_cast<size_t>(count) : 0;
        }
        pending.remove_prefix(bytes);
    }

    int borrow(int fd, bool external = false) {
        if (!reserve(STDERR_FILENO + 1)) {
            return -1;
        }
        // The parent queued these bytes after the fork.
        if (!external && owner != getpid() && pending.empty()) {
            return reader.get();
        }
        // The owner shuts down the reverse channel when it resumes the script.
        // A late background reader must not replay a line that already ran.
        char marker = 0;
        const auto token = receive(writer.get(), &marker, 1, MSG_PEEK);
        if (token == 0) {
            return fd;
        }
        if (token > 0 && !external && queued == pending.size()) {
            return probe(reader.get()) > 0 ? reader.get() : fd;
        }
        // Only the first external consumer can start a writer.
        if (token > 0 && marker == '1' && probe(writer.get(), 0) == 1) {
            pollfd source{fd, POLLIN, 0};
            int unread = 0;
            const bool final = offset >= 0
                                   ? lseek(fd, 0, SEEK_CUR) == identity.st_size
                                   : poll(&source, 1, 0) > 0 && (source.revents & POLLHUP) &&
                                         ioctl(fd, FIONREAD, &unread) == 0 && unread == 0;
            if (final && queued == pending.size()) {
                (void)shutdown(writer.get(), SHUT_WR);
            } else {
                relay = fork();
                if (relay == 0) {
                    forward_input(writer.get(), fd, pending.substr(queued));
                    (void)shutdown(writer.get(), SHUT_WR);
                    _exit(0);
                }
                if (relay < 0) {
                    (void)shutdown(writer.get(), SHUT_WR);
                    return -1;
                }
                // Tell the parent that the relay can own bytes beyond its input buffer.
                if (notice_writer.get() < 0 || write(notice_writer.get(), "R", 1) != 1) {
                    (void)shutdown(writer.get(), SHUT_WR);
                    return -1;
                }
            }
        }
        return reader.get();
    }

    bool bind_external_input() {
        std::vector<int> aliases;
        cjsh_filesystem::for_each_open_fd([&](int fd) {
            if ((fcntl(fd, F_GETFD) & FD_CLOEXEC) == 0 && matches(fd)) {
                aliases.push_back(fd);
            }
        });
        if (aliases.empty()) {
            return true;
        }
        const int channel = borrow(aliases.front(), true);
        if (channel == aliases.front()) {
            return true;
        }
        if (channel < 0) {
            return false;
        }
        saved.reset(cjsh_filesystem::ScopedFd(cjsh_filesystem::dup_cloexec(aliases.front(), 3)));
        if (saved.get() < 0) {
            return false;
        }
        bound = std::move(aliases);
        const bool success = std::all_of(bound.begin(), bound.end(), [channel](int fd) {
            return cjsh_filesystem::safe_dup2(channel, fd).is_ok();
        });
        if (!success) {
            restore();
        }
        return success;
    }

    void restore() {
        for (const int fd : bound) {
            (void)cjsh_filesystem::safe_dup2(saved.get(), fd);
        }
        bound.clear();
        saved.reset();
    }

    bool relay_announced() const {
        pollfd notice{notice_reader.get(), POLLIN, 0};
        return notice.fd >= 0 && poll(&notice, 1, 0) > 0 && (notice.revents & POLLIN);
    }

    // Return the relay's unread suffix to a buffered shell read. Keep the parser's
    // prefix in pending so the next command still sees its own source bytes.
    int relay_input(int fd) {
        if (!matches(fd)) {
            return fd;
        }
        if (relay_read) {
            return reader.get();
        }
        char control = 0;
        if (queued != pending.size() || queued > BUFSIZ || !relay_announced()) {
            return -1;
        }
        char prefix[BUFSIZ];
        if (receive(reader.get(), prefix, queued, MSG_PEEK) != static_cast<ssize_t>(queued) ||
            std::string_view(prefix, queued) != pending) {
            return -1;
        }
        if (receive(reader.get(), prefix, queued, 0) != static_cast<ssize_t>(queued) ||
            read(notice_reader.get(), &control, 1) != 1 || control != 'R') {
            return -1;
        }
        queued = 0;
        relay_read = true;
        return reader.get();
    }

    void resume() {
        restore();
        if (reader.get() < 0 || owner != getpid()) {
            return;
        }
        int unread = 0;
        char marker = 0;
        const int token = receive(writer.get(), &marker, 1, MSG_PEEK);
        // Keep unread bytes for a delayed reader. An external command consumes the
        // control token even when it reads none of the queued script bytes.
        if (queued == pending.size() && queued <= BUFSIZ &&
            ioctl(reader.get(), FIONREAD, &unread) == 0 && unread >= 0 &&
            static_cast<size_t>(unread) <= queued && !relay_read &&
            (marker == '1' || (token < 0 && !relay_announced() && relay < 0 &&
                               static_cast<size_t>(unread) == queued)) &&
            (marker == '1' || send(reader.get(), "1", 1, MSG_DONTWAIT) == 1)) {
            queued = static_cast<size_t>(unread);
            pending.remove_prefix(pending.size() - queued);
            return;
        }
        const bool local = receive(writer.get(), &marker, 1, 0) == 1 && marker == '1';
        (void)shutdown(reader.get(), SHUT_WR);
        if (local) {
            (void)shutdown(writer.get(), SHUT_WR);
        }
        writer.reset();
        notice_reader.reset();
        notice_writer.reset();
        std::string rest;
        if (!cjsh_filesystem::read_to_end(reader.get(), rest)) {
            (void)shutdown(reader.get(), SHUT_RD);
        }
        if (local) {
            rest.append(pending.substr(queued));
        }
        if (relay_read) {
            rest.insert(0, pending);
            relay_read = false;
        }
        reader.reset();
        queued = 0;
        remaining = std::move(rest);
        pending = remaining;
        if (relay > 0) {
            while (waitpid(relay, nullptr, 0) < 0 && errno == EINTR) {
            }
            relay = -1;
        }
        if (offset >= 0) {
            read_command_flush_buffer();
            offset = lseek(STDIN_FILENO, 0, SEEK_CUR);
        }
    }

    std::string_view& pending;
    ScriptRemainder* previous;
    struct stat identity{};
    off_t offset = -1;
    bool valid = false;
    bool relay_read = false;
    size_t queued = 0;
    std::string remaining;
    cjsh_filesystem::PrivateFd reader;
    cjsh_filesystem::PrivateFd writer;
    cjsh_filesystem::PrivateFd notice_reader;
    cjsh_filesystem::PrivateFd notice_writer;
    cjsh_filesystem::PrivateFd saved;
    std::vector<int> bound;
    pid_t relay = -1;
    pid_t owner = getpid();
    static thread_local ScriptRemainder* active;
};

thread_local ScriptRemainder* ScriptRemainder::active = nullptr;

int read_commands(std::string_view pending, const cjsh_filesystem::PrivateFd* file, bool prompts,
                  int initial_status, bool sourced = false) {
    int status = initial_status;
    auto& control = shell->get_interpreter()->control_flow_state();
    const bool returning = !sourced && control.defer_return();
    const auto finish = [&](int result) {
        if (returning) {
            control.finish_command(result);
            (void)control.consume_return();
        }
        return result;
    };
    char buffer[BUFSIZ];
    std::optional<ScriptRemainder> remainder;
    std::string script_content;
    syntax::CompletenessCheck completeness;
    size_t line_offset = 0;
    size_t chunk_lines = 0;
    const auto execute = [&] {
        if (sourced && !shell->get_shell_option(ShellOption::Noexec)) {
            return shell->get_interpreter()->execute_source(script_content, line_offset, false,
                                                            false, true, true);
        }
        return shell->execute_commands(script_content, line_offset);
    };
    const InputWait input(SignalHandler::has_pending_termination_signal);
    for (;;) {
        (void)shell->process_pending_signals();
        if (cjsh_env::exit_requested()) {
            return finish(status);
        }
        const bool syntax_only = shell->get_shell_option(ShellOption::Noexec);
        if (prompts && (script_content.empty() || script_content.back() == '\n')) {
            std::cerr << (script_content.empty() ? prompt::render_primary_prompt()
                                                 : prompt::render_secondary_prompt());
        }
        if (pending.empty()) {
            read_command_flush_buffer();
            // A buffered reader owns these bytes even when a builtin reads from standard input.
            const bool buffered =
                file || syntax_only || config::dialect_policy().startup.buffer_script_input;
            const int fd = file ? file->get() : STDIN_FILENO;
            if (!buffered) {
                remainder.reset();
            }
            const ssize_t count =
                fd < 0 ? 0 : input.read(fd, buffer, buffered ? sizeof(buffer) : 1);
            if (count < 0) {
                if (errno == EBADF && config::dialect_policy().startup.closed_input_is_eof) {
                    break;
                }
                if (errno == EINTR || cjsh_filesystem::retry_blocking_read(fd)) {
                    continue;
                }
                print_error_errno({ErrorType::RUNTIME_ERROR, "read", "standard input", {}});
                return finish(1);
            }
            if (count == 0) {
                if (prompts && config::dialect_policy().startup.newline_on_eof) {
                    std::cerr << '\n';
                }
                break;
            }
            pending = std::string_view(buffer, static_cast<size_t>(count));
            if (!file && buffered) {
                // Keep the channel across refills. The script can lower its descriptor
                // limit after the first line or leave a background reader waiting.
                if (!remainder || !same_input(remainder->identity, fd)) {
                    remainder.emplace(pending);
                } else if (remainder->offset >= 0) {
                    remainder->offset = lseek(fd, 0, SEEK_CUR);
                }
            }
        }
        const bool whole = syntax_only && !config::dialect_policy().startup.buffer_script_input;
        const auto newline = whole ? pending.npos : pending.find('\n');
        const auto bytes = newline == pending.npos ? pending.size() : newline + 1;
        // Filter only the new script bytes. Leave bytes for a later read builtin intact.
        const auto start = static_cast<std::ptrdiff_t>(script_content.size());
        script_content.append(pending.substr(0, bytes));
        if (remainder) {
            remainder->consume(bytes);
        } else {
            pending.remove_prefix(bytes);
        }
        const auto end = std::remove(script_content.begin() + start, script_content.end(), '\0');
        script_content.erase(end, script_content.end());
        if (newline == std::string_view::npos) {
            continue;
        }
        ++chunk_lines;
        // comment-only and blank input should not replace the last command's
        // status with the success result of executing an empty block.
        // An alias can leave a command open, or close it. The expanded text decides
        // where the command ends.
        if (shell->get_parser()->has_aliases() &&
            (config::is_posix_mode() || shell->get_shell_option(ShellOption::ExpandAliases))) {
            completeness.reset();
            if (!completeness.complete(shell->get_parser()->expand_aliases(script_content),
                                       syntax::current_grammar_rules())) {
                continue;
            }
        } else if (!completeness.complete(script_content, syntax::current_grammar_rules())) {
            continue;
        }
        const bool empty = completeness.empty();
        completeness.reset();
        if (empty) {
            if (returning) {
                return finish(status);
            }
            // set -v also writes a line that has no command.
            if (shell->get_shell_option(ShellOption::Verbose)) {
                std::cerr << script_content;
            }
            line_offset += chunk_lines;
            chunk_lines = 0;
            script_content.clear();
            continue;
        }
        if (remainder) {
            // A command can lower the descriptor limit before it changes the input policy.
            reserve_script_input();
        }
        chunk_lines = config::active_profile().diagnostics.lines(script_content, chunk_lines);
        status = execute();
        if (remainder) {
            remainder->resume();
        }
        // A source or startup file returns to its caller after a shell error.
        if ((returning && control.pending()) ||
            (file && !prompts && (control.pending() || shell->get_interpreter()->line_stopped()))) {
            return finish(status);
        }
        if (prompts && recover_interactive_input(status)) {
            pending = {};
            remainder.reset();
        }
        line_offset += chunk_lines;
        chunk_lines = 0;
        if (shell_script_interpreter::detail::is_terminating_signal_exit_code(status)) {
            if (!config::interactive_mode) {
                return read_exit_code_or(status);
            }
            shell_script_interpreter::detail::clear_shell_interrupt();
        }
        script_content.clear();
    }
    // submit a final unterminated line at EOF too. the interpreter owns any
    // syntax error for an incomplete construct left in the final buffer.
    if (!script_content.empty()) {
        status = execute();
    }
    return finish(status);
}
}  // namespace

bool pending_script_input(int fd) {
    auto* input = ScriptRemainder::active;
    return input && !config::dialect_policy().startup.buffer_script_input && input->matches(fd) &&
           input->reader.get() < 0;
}

int script_input_fd(int fd) {
    auto* input = ScriptRemainder::active;
    if (input && config::dialect_policy().startup.buffer_script_input) {
        if (const int shared = input->relay_input(fd); shared >= 0) {
            return shared;
        }
        input->resume();
    } else if (input && input->matches(fd)) {
        return input->borrow(fd);
    }
    return fd;
}

void reserve_script_input() {
    static const bool can_switch = std::any_of(
        config::dialects.begin(), config::dialects.end(),
        [](const auto& profile) { return !profile.policy.startup.buffer_script_input; });
    auto* input = ScriptRemainder::active;
    // Prefer descriptors above 0 through 9 and their backups. At a lower limit,
    // keep one previous pipe reader and one new pipe available.
    if (can_switch && input && !input->reserve(20)) {
        (void)input->reserve(STDERR_FILENO + 4);
    }
}

bool script_input_needs_binding() {
    const auto* input = ScriptRemainder::active;
    return input && !config::dialect_policy().startup.buffer_script_input &&
           input->has_pending_input();
}

bool share_script_input() {
    return !script_input_needs_binding() || ScriptRemainder::active->bind_external_input();
}

void restore_script_input() {
    if (auto* input = ScriptRemainder::active) {
        input->restore();
    }
}

int cjsh_filesystem::ScriptInput::execute(bool sourced, bool prompts, int initial_status,
                                          std::string_view pending) const {
    return read_commands(pending, &descriptor, prompts, initial_status, sourced);
}

// A caught interrupt abandons the rest of the input buffer. A command can also return
// 130 without a signal. Preserve the rest of the buffer in that case.
bool recover_interactive_input(int status) {
    if (!config::interactive_mode || !config::dialect_policy().startup.recover_interactive_input) {
        return false;
    }
    if (shell_script_interpreter::detail::is_terminating_signal_exit_code(status)) {
        shell_script_interpreter::detail::clear_shell_interrupt();
        std::cerr << '\n';
        return true;
    }
    if (shell->get_interpreter()->line_stopped()) {
        shell->get_interpreter()->clear_line_error();
        return true;
    }
    return false;
}

// execute a named script or standard input without entering the prompt loop.
// interactive -i invocations can still use this path. stdin streaming differs
// from whole-file execution because commands may consume their own input bytes.
int handle_non_interactive_mode(const std::string& script_file, int initial_status) {
    std::string script_content;
    cjsh_filesystem::ScriptInput script;

    if (!script_file.empty()) {
        auto read_result = script.prepare(script_file);
        if (!read_result.is_ok() && shell && SignalHandler::input_must_stop()) {
            (void)shell->process_pending_signals();
            return read_exit_code_or(128 + SIGINT);
        }
        if (!read_result.is_ok()) {
            // distinguish a missing script from one that cannot be read or is a
            // directory, using the conventional 127 and 126 invocation statuses.
            ErrorType error_type = ErrorType::FILE_NOT_FOUND;
            int exit_code = 127;

            std::error_code status_ec;
            auto status = std::filesystem::status(script_file, status_ec);
            const bool is_directory = !status_ec && std::filesystem::is_directory(status);
            const bool permission_denied =
                read_result.error().find("Permission denied") != std::string::npos;

            if (const auto diagnose = config::active_profile().diagnostics.script_open) {
                const int number = script.error        ? script.error
                                   : is_directory      ? EISDIR
                                   : permission_denied ? EACCES
                                   : status_ec         ? status_ec.value()
                                                       : ENOENT;
                return diagnose(script_file, number, script.failed_descriptor, false);
            }
            if (permission_denied) {
                error_type = ErrorType::PERMISSION_DENIED;
                exit_code = 126;
            } else if (is_directory ||
                       read_result.error().find("Is a directory") != std::string::npos) {
                error_type = ErrorType::RUNTIME_ERROR;
                exit_code = 126;
            }

            print_error({error_type,
                         script_file,
                         read_result.error(),
                         {"Check file path and permissions"}});
            return exit_code;
        }

        script_content = read_result.value();
        if (!config::is_posix_mode() && starts_like_binary(script_content)) {
            print_error({ErrorType::UNKNOWN_ERROR, script_file, "cannot execute binary file", {}});
            return 126;
        }
        remove_null_bytes(script_content);
    }
    const bool prompts =
        config::interactive_mode && config::dialect_policy().startup.prompt_redirected_input;
    if (script_file.empty() && shell) {
        return finish_input(read_commands({}, nullptr, prompts, initial_status));
    }

    // An explicit exit in a script file takes precedence over the last command status.
    if (!script_content.empty() || prompts || script.streaming()) {
        int code = 1;
        if (shell) {
            auto* interpreter = shell->get_interpreter();
            std::string previous_error_source;
            if (interpreter != nullptr && !script_file.empty()) {
                previous_error_source = interpreter->get_error_source();
                interpreter->set_error_source(script_file);
                interpreter->push_call_frame("main", script_file, 0);
            }
            if (script.streaming() || prompts) {
                code = script.execute(false, prompts, initial_status, script_content);
            } else {
                code = shell->execute_commands(script_content);
            }
            if (interpreter != nullptr && !script_file.empty()) {
                if (!cjsh_env::exit_keeps_function_context() || !interpreter->in_function_scope()) {
                    interpreter->pop_call_frame();
                }
                interpreter->set_error_source(previous_error_source);
            }
        }
        return finish_input(code);
    }

    return finish_input(0);
}
