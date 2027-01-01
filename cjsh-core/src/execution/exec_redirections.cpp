/*
  exec_redirections.cpp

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

#include "exec.h"

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#if defined(__GLIBC__)
#include <stdio_ext.h>
#endif
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <sysexits.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <functional>
#include <iostream>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "builtin.h"
#include "cjsh_filesystem.h"
#include "dialect_redirections.h"
#include "error_out.h"
#include "exec_internal.h"
#include "interpreter.h"
#include "job_control.h"
#include "parser.h"
#include "read_command.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"
#include "signal_handler.h"

using namespace exec_internal;

namespace {

// Check for pending bytes and errors without a stream lock after each builtin.
bool stream_is_clean(FILE* stream) {
#if defined(__APPLE__)
    return stream->_p == stream->_bf._base && ferror_unlocked(stream) == 0;
#elif defined(__GLIBC__)
    return __fpending(stream) == 0 && ferror_unlocked(stream) == 0;
#else
    (void)stream;
    return false;
#endif
}

// Flush the C++ and C standard streams. When a write failed, as to a closed stdout,
// drop the unwritten bytes and clear the error state, so later output still works.
// Return the errno of the failure, or 0.
int flush_output_streams() {
    // cjsh keeps the standard C++ streams synchronized with stdio.
    if (stream_is_clean(stdout) && stream_is_clean(stderr) && std::cout.good() &&
        std::cerr.good() && std::clog.good()) {
        return 0;
    }
    int error = 0;
    (void)std::cout.flush();
    (void)std::cerr.flush();
    (void)std::clog.flush();
    for (FILE* stream : {stdout, stderr}) {
        errno = 0;
        if (fflush(stream) != 0 || ferror(stream) != 0) {
            if (error == 0) {
                error = errno != 0 ? errno : EIO;
            }
#if defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__)
            (void)fpurge(stream);
#elif defined(__GLIBC__)
            __fpurge(stream);
#endif
            clearerr(stream);
        }
    }
    for (std::ostream* stream : {&std::cout, &std::cerr, &std::clog}) {
        if (stream->fail()) {
            if (error == 0) {
                error = EIO;
            }
            stream->clear();
        }
    }
    return error;
}

// Report a failed write of a command's output and return the command's final status.
int report_write_error(const std::string& command_name, int write_error, int status) {
    if (write_error == 0) {
        return status;
    }
    print_error({ErrorType::RUNTIME_ERROR,
                 command_name,
                 std::string("write error: ") + std::strerror(write_error),
                 {}});
    return status == 0 ? EXIT_FAILURE : status;
}

// isolate named FIFOs in a private directory rather than predictable shared paths.
// callers remove the directory only after substitution children have been handled.
std::string create_process_substitution_directory() {
    const char* configured_temp_dir = std::getenv("TMPDIR");
    std::string temp_dir = configured_temp_dir != nullptr && configured_temp_dir[0] != '\0'
                               ? configured_temp_dir
                               : "/tmp";
    while (temp_dir.size() > 1 && temp_dir.back() == '/') {
        temp_dir.pop_back();
    }

    std::string directory_template = temp_dir + "/cjsh_procsub_XXXXXX";
    std::vector<char> directory_buffer(directory_template.begin(), directory_template.end());
    directory_buffer.push_back('\0');

    char* created_directory = mkdtemp(directory_buffer.data());
    if (created_directory == nullptr) {
        throw std::runtime_error("cjsh: failed to create private process substitution directory: " +
                                 std::string(strerror(errno)));
    }

    if (chmod(created_directory, S_IRWXU) == -1) {
        int saved_errno = errno;
        (void)rmdir(created_directory);
        throw std::runtime_error("cjsh: failed to secure process substitution directory: " +
                                 std::string(strerror(saved_errno)));
    }

    return created_directory;
}

// Connect a substitution by a pipe, and give the command its /dev/fd path. macOS can lose the
// end-of-file of a FIFO, and the reader then waits forever. A >( ) argument keeps a FIFO: a
// background process of the command would hold the pipe open. The cleanup handles its end-of-file.
bool substitution_uses_pipe(const ProcessSubstitution& substitution) {
    return (substitution.spelling.front() == '<' ||
            substitution.destination == ProcessSubstitutionDestination::Redirection) &&
           access("/dev/fd", X_OK) == 0;
}

// Keep the descriptor away from the numbers that scripts use.
int move_to_high_descriptor(int fd) {
    int moved = cjsh_filesystem::dup_cloexec(fd, 63);
    if (moved < 0) {
        moved = cjsh_filesystem::dup_cloexec(fd, 10);
    }
    const int saved_errno = errno;
    cjsh_filesystem::safe_close(fd);
    errno = saved_errno;
    return moved;
}

// Keep the worker waitable while checking its group. Its PID reserves the group ID.
bool signal_substitution_member(pid_t pid, int signum) {
    siginfo_t status{};
    int result;
    do {
        result = waitid(P_PID, static_cast<id_t>(pid), &status, WEXITED | WNOHANG | WNOWAIT);
    } while (result < 0 && errno == EINTR);
    if (result < 0) {
        return false;
    }
    const bool group_exists = kill(-pid, signum) == 0 || errno != ESRCH;
    if (signum != 0 && status.si_pid == 0 &&
        (signum == SIGKILL || !group_exists || getpgid(pid) != pid)) {
        (void)kill(pid, signum);
    }
    return group_exists || status.si_pid == 0;
}

void stop_substitution_child(pid_t pid) {
    if (pid <= 0) {
        return;
    }

    auto has_exited = [&] {
        int status = 0;
        while (true) {
            const pid_t waited = waitpid(pid, &status, WNOHANG);
            if (waited == pid || (waited < 0 && errno == ECHILD)) {
                return true;
            }
            if (waited < 0 && errno == EINTR) {
                continue;
            }
            return false;
        }
    };

    if (has_exited()) {
        return;
    }

    (void)kill(pid, SIGTERM);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(100);
    while (std::chrono::steady_clock::now() < deadline) {
        if (has_exited()) {
            return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    if (!has_exited()) {
        (void)kill(pid, SIGKILL);
    }
}

bool open_unused_output_substitution_fifo(const std::string& path, int readiness_fd) {
    const auto unopened_deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(250);
    bool helper_finished_opening = false;
    while (true) {
        const int fd = open(path.c_str(), O_WRONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd >= 0) {
            (void)close(fd);
            return true;
        }

        const int open_error = errno;
        if ((open_error != ENXIO && open_error != EINTR) ||
            SignalHandler::pending_exit_signal() != 0) {
            return false;
        }

        if (helper_finished_opening) {
            if (open_error == ENXIO) {
                return true;
            }
            continue;
        }

        // The readiness pipe reports a helper that opened the FIFO or exited, however late.
        // Only without that pipe is a time limit necessary.
        if (readiness_fd < 0 && std::chrono::steady_clock::now() >= unopened_deadline) {
            return false;
        }

        if (readiness_fd >= 0) {
            struct pollfd readiness_poll{};
            readiness_poll.fd = readiness_fd;
            readiness_poll.events = POLLHUP;
            const int poll_result = poll(&readiness_poll, 1, 5);
            if (poll_result < 0 && errno != EINTR) {
                return false;
            }
            if (poll_result > 0 && (readiness_poll.revents & (POLLHUP | POLLERR)) != 0) {
                // A pipe hangup confirms the helper opened the FIFO or exited.
                helper_finished_opening = true;
            }
        } else {
            (void)poll(nullptr, 0, 5);
        }
    }
}

// Let a <( ) command continue after its reader ends, as in Bash. If the command still writes,
// SIGPIPE ends it, because the read end is closed. The shell collects its status later.
void release_input_substitution(RunningSubstitution& child) {
    if (!child.fifo_path.empty()) {
        // The reader may never have opened the FIFO. Open it until the command has done so too.
        const cjsh_filesystem::ScopedFd reader(
            open(child.fifo_path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC));
        if (reader.get() < 0) {
            stop_substitution_child(child.pid);
        }
        struct pollfd opened{child.readiness_read_fd, POLLHUP, 0};
        while (reader.get() >= 0 && SignalHandler::pending_exit_signal() == 0 &&
               poll(&opened, 1, 5) <= 0) {
            // The script can replace any descriptor, so also check the command itself.
            siginfo_t ended{};
            if (waitid(P_PID, static_cast<id_t>(child.pid), &ended, WEXITED | WNOHANG | WNOWAIT) !=
                    0 ||
                ended.si_pid != 0) {
                break;
            }
        }
    }
    const pid_t pid = std::exchange(child.pid, -1);
    pid_t waited;
    do {
        waited = waitpid(pid, nullptr, WNOHANG);
    } while (waited < 0 && errno == EINTR);
    if (waited == pid) {
        SignalHandler::note_child_ended();
    } else if (waited == 0) {
        JobManager::instance().disown_processes({pid});
    }
}

// Descriptors that stay open after "exec" keep their substitutions running, as in bash.
void detach_redirected_substitutions(ProcessSubstitutionResources& resources) {
    auto& children = resources.children;
    for (const auto& child : children) {
        if (!child.is_argument) {
            cjsh_filesystem::safe_close(child.descriptor);
            cjsh_filesystem::safe_close(child.readiness_read_fd);
            if (!child.fifo_path.empty()) {
                (void)unlink(child.fifo_path.c_str());
            }
        }
    }
    children.erase(std::remove_if(children.begin(), children.end(),
                                  [](const auto& child) { return !child.is_argument; }),
                   children.end());
}

// Keep copies clear of duplication sources as well as destinations.
int first_backup_fd(const Command& cmd) {
    int highest = 9;
    for (const auto& redirection : cmd.redirection_order) {
        highest = std::max({highest, redirection.destination_fd(), redirection.target_fd});
    }
    return highest == std::numeric_limits<int>::max() ? -1 : highest + 1;
}

void trace_redirected_command(const Command& cmd) {
    // Prefix assignments and declarations build their trace inside the action.
    if (cmd.command_trace && !cmd.redirection_order.empty() && !cmd.tree_action && !cmd.traced &&
        !cmd.args.empty()) {
        shell->trace_command(cmd);
    }
}

// apply operations left to right, including repeated targets and descriptor closes.
// descriptor duplication observes the source as it exists at that point, so summary
// fields cannot replace this sequence. callers decide how to report or unwind errors.
template <typename ErrorHandler>
bool apply_ordered_redirections(const Command& cmd, DialectRedirections* multios,
                                ErrorHandler&& on_error,
                                const cjsh_filesystem::SaveDescriptor& save = {}) {
    auto fail = [&](ErrorType type, const std::string& message, bool abort_input = false) {
        on_error(type, message, abort_input);
        return false;
    };

    auto save_target = [&](int fd) {
        if (save) {
            const auto result = save(fd, false);
            if (result.is_error()) {
                return fail(ErrorType::RUNTIME_ERROR, result.error());
            }
        }
        return true;
    };

    auto redirect_file = [&](const std::string& path, int fd, int flags, bool force_overwrite) {
        if ((flags & O_WRONLY) != 0 && (flags & O_TRUNC) != 0 &&
            cjsh_filesystem::should_noclobber_prevent_overwrite(path, force_overwrite)) {
            if (const auto format = config::active_profile().diagnostics.redirection) {
                return fail(ErrorType::PERMISSION_DENIED, format(path, true, EEXIST));
            }
            return fail(ErrorType::PERMISSION_DENIED,
                        path + ": cannot overwrite existing file (noclobber is set)");
        }

        // A pipeline child can exit as its peer opens a FIFO. A retry could wait forever.
        SignalMask fifo_mask(SIGCHLD);
        auto redirect_result = cjsh_filesystem::redirect_fd(path, fd, flags, force_overwrite, save);
        if (redirect_result.is_error()) {
            return fail(ErrorType::UNKNOWN_ERROR, redirect_result.error());
        }
        return true;
    };

    for (const auto& redirection : cmd.redirection_order) {
        if (auto conflict = multios ? multios->before(redirection) : std::nullopt) {
            return fail(ErrorType::UNKNOWN_ERROR,
                        "file mode mismatch on fd " + std::to_string(*conflict), true);
        }
        switch (redirection.type) {
            case CommandRedirectionType::ReadWrite:
                if (!redirect_file(redirection.value, redirection.fd, O_RDWR | O_CREAT, true)) {
                    return false;
                }
                break;
            case CommandRedirectionType::Input:
                if (!redirect_file(redirection.value, STDIN_FILENO, O_RDONLY, false)) {
                    return false;
                }
                break;
            case CommandRedirectionType::Output:
                if (!redirect_file(redirection.value, STDOUT_FILENO, O_WRONLY | O_CREAT | O_TRUNC,
                                   false)) {
                    return false;
                }
                break;
            case CommandRedirectionType::ForceAppend:
            case CommandRedirectionType::Append:
                if (!redirect_file(redirection.value,
                                   redirection.fd >= 0 ? redirection.fd : STDOUT_FILENO,
                                   append_flags(redirection.type), true)) {
                    return false;
                }
                break;
            case CommandRedirectionType::ForceOutput:
                if (!redirect_file(redirection.value,
                                   redirection.fd >= 0 ? redirection.fd : STDOUT_FILENO,
                                   O_WRONLY | O_CREAT | O_TRUNC, true)) {
                    return false;
                }
                break;
            case CommandRedirectionType::StderrOutput:
                if (!redirect_file(redirection.value, STDERR_FILENO, O_WRONLY | O_CREAT | O_TRUNC,
                                   false)) {
                    return false;
                }
                break;
            case CommandRedirectionType::Duplicate: {
                const auto validation = config::dialect_policy().execution.validate_descriptors;
                if (redirection.target_fd == redirection.fd &&
                    validation != config::DescriptorValidation::All) {
                    break;
                }
                if (!save_target(redirection.fd)) {
                    return false;
                }
                auto dup_result = cjsh_filesystem::safe_dup2(redirection.target_fd, redirection.fd);
                if (dup_result.is_error()) {
                    if (validation == config::DescriptorValidation::Distinct ||
                        (validation == config::DescriptorValidation::All &&
                         fcntl(redirection.target_fd, F_GETFD) == -1 && errno == EBADF)) {
                        return fail(
                            ErrorType::UNKNOWN_ERROR,
                            std::to_string(redirection.target_fd) + ": bad file descriptor");
                    }
                    return fail(ErrorType::RUNTIME_ERROR,
                                "dup2 failed for " + std::to_string(redirection.fd) + ">&" +
                                    std::to_string(redirection.target_fd) + ": " +
                                    dup_result.error());
                }
                break;
            }
            case CommandRedirectionType::Close:
                if (!save_target(redirection.fd)) {
                    return false;
                }
                cjsh_filesystem::safe_close(redirection.fd);
                break;
            case CommandRedirectionType::BothOutput: {
                if (!redirect_file(redirection.value, STDOUT_FILENO, O_WRONLY | O_CREAT | O_TRUNC,
                                   false)) {
                    return false;
                }
                if (!save_target(STDERR_FILENO)) {
                    return false;
                }
                auto dup_result = cjsh_filesystem::safe_dup2(STDOUT_FILENO, STDERR_FILENO);
                if (dup_result.is_error()) {
                    return fail(ErrorType::RUNTIME_ERROR,
                                "dup2 failed for stderr in &> redirection: " + dup_result.error());
                }
                break;
            }
            case CommandRedirectionType::HereDoc:
            case CommandRedirectionType::HereString: {
                const bool is_document = redirection.type == CommandRedirectionType::HereDoc;
                const int target_fd = redirection.fd >= 0 ? redirection.fd : STDIN_FILENO;
                // Earlier redirections apply to substitutions in the body. A failed open skips it.
                std::string expanded;
                if (redirection.expand_document) {
                    try {
                        expanded = redirection.expand_document();
                    } catch (const std::runtime_error& error) {
                        return fail(ErrorType::RUNTIME_ERROR, error.what());
                    }
                }
                if (!save_target(target_fd)) {
                    return false;
                }
                const auto& body = redirection.expand_document ? expanded : redirection.value;
                auto result = is_document
                                  ? cjsh_filesystem::setup_here_document_stdin(body, target_fd)
                                  : cjsh_filesystem::setup_here_string_stdin(body, target_fd);
                if (result.is_error()) {
                    const char* input = is_document ? "here document" : "here string";
                    return fail(ErrorType::RUNTIME_ERROR,
                                "Cannot redirect " + std::string(input) + ": " + result.error());
                }
                break;
            }
            case CommandRedirectionType::FdInput:
                if (!redirect_file(redirection.value, redirection.fd, O_RDONLY, false)) {
                    return false;
                }
                break;
            case CommandRedirectionType::FdOutput:
                if (!redirect_file(redirection.value, redirection.fd, O_WRONLY | O_CREAT | O_TRUNC,
                                   false)) {
                    return false;
                }
                break;
        }
    }

    if (multios) {
        multios->connect();
    }
    return true;
}

}  // namespace

namespace exec_internal {

int flush_command_output(const std::string& command_name, int status) {
    // Most builtins write nothing.
    if (stream_is_clean(stdout) && !std::cout.fail()) {
        return status;
    }
    // stderr has no buffer, so only stdout can hold output.
    errno = 0;
    if (fflush(stdout) == 0 && ferror(stdout) == 0 && !std::cout.fail()) {
        return status;
    }
    const int flush_error = errno;
    const int stream_error = flush_output_streams();
    return report_write_error(command_name, flush_error != 0 ? flush_error : stream_error, status);
}

// captured children inherit stdio buffers as well as descriptors. drain parent
// output before fork so a child's later flush cannot duplicate already pending text.
void flush_standard_streams_before_fork() {
    read_command_flush_buffer();
    (void)std::cout.flush();
    (void)std::cerr.flush();
    (void)std::clog.flush();
    (void)std::fflush(nullptr);
}

// replace process-substitution syntax with /dev/fd or private FIFO paths and launch producers
// or consumers in forked shell contexts. update argv and redirection records alike;
// callers must retain these resources until the command no longer needs the paths.
ProcessSubstitutionResources setup_process_substitutions(
    Command& cmd, const PipelineDescriptors* pipeline_descriptors) {
    ProcessSubstitutionResources resources;

    if (!shell || cmd.process_substitutions.empty()) {
        return resources;
    }

    try {
        std::vector<std::string> paths;
        resources.children.reserve(cmd.process_substitutions.size());
        for (size_t i = 0; i < cmd.process_substitutions.size(); ++i) {
            const auto& substitution = cmd.process_substitutions[i];
            const std::string& proc_sub = substitution.spelling;
            RunningSubstitution running;
            running.is_input = proc_sub.front() == '<';
            running.is_argument =
                substitution.destination == ProcessSubstitutionDestination::Argument;

            int child_descriptor = -1;
            int readiness_pipe[2]{-1, -1};
            if (substitution_uses_pipe(substitution)) {
                int ends[2]{-1, -1};
                auto pipe_result = cjsh_filesystem::create_pipe_cloexec(ends);
                if (pipe_result.is_error()) {
                    throw std::runtime_error(
                        "cjsh: failed to create pipe for process substitution '" + proc_sub +
                        "': " + pipe_result.error());
                }
                child_descriptor = ends[running.is_input ? 1 : 0];
                running.descriptor = move_to_high_descriptor(ends[running.is_input ? 0 : 1]);
                if (running.descriptor < 0) {
                    const int move_error = errno;
                    cjsh_filesystem::safe_close(child_descriptor);
                    throw std::runtime_error(
                        "cjsh: failed to create pipe for process substitution '" + proc_sub +
                        "': " + std::string(strerror(move_error)));
                }
                paths.push_back("/dev/fd/" + std::to_string(running.descriptor));
            } else {
                if (resources.directory_path.empty()) {
                    resources.directory_path = create_process_substitution_directory();
                }
                running.fifo_path = resources.directory_path + "/fifo_" + std::to_string(i);
                if (mkfifo(running.fifo_path.c_str(), 0600) == -1) {
                    throw std::runtime_error(
                        "cjsh: failed to create FIFO for process substitution '" + proc_sub +
                        "': " + std::string(strerror(errno)));
                }
                auto pipe_result = cjsh_filesystem::create_pipe_cloexec(readiness_pipe);
                if (pipe_result.is_error()) {
                    (void)unlink(running.fifo_path.c_str());
                    throw std::runtime_error(
                        "cjsh: failed to create process-substitution readiness pipe: " +
                        pipe_result.error());
                }
                readiness_pipe[0] = move_to_high_descriptor(readiness_pipe[0]);
                if (readiness_pipe[0] < 0) {
                    const int move_error = errno;
                    cjsh_filesystem::safe_close(readiness_pipe[1]);
                    (void)unlink(running.fifo_path.c_str());
                    throw std::runtime_error(
                        "cjsh: failed to create process-substitution readiness pipe: " +
                        std::string(strerror(move_error)));
                }
                paths.push_back(running.fifo_path);
            }

            pid_t pid = fork_command_child();
            if (pid == -1) {
                const int fork_error = errno;
                cjsh_filesystem::safe_close(readiness_pipe[0]);
                cjsh_filesystem::safe_close(readiness_pipe[1]);
                cjsh_filesystem::safe_close(child_descriptor);
                cjsh_filesystem::safe_close(running.descriptor);
                if (!running.fifo_path.empty()) {
                    (void)unlink(running.fifo_path.c_str());
                }
                throw std::runtime_error("cjsh: failed to fork for process substitution '" +
                                         proc_sub + "': " + std::string(strerror(fork_error)));
            }

            if (pid == 0) {
                if (pipeline_descriptors != nullptr) {
                    pipeline_descriptors->close_pipes();
                    cjsh_filesystem::safe_close(pipeline_descriptors->launch_barrier[0]);
                    cjsh_filesystem::safe_close(pipeline_descriptors->launch_barrier[1]);
                    close_output_pty(pipeline_descriptors->output_pty);
                }
                resources.close_descriptors();
                for (const auto& sibling : resources.children) {
                    cjsh_filesystem::safe_close(sibling.readiness_read_fd);
                }
                cjsh_filesystem::safe_close(running.descriptor);
                cjsh_filesystem::safe_close(readiness_pipe[0]);
                reset_child_signals();
                auto exit_with_error = [&](ErrorType type, const std::string& message) {
                    child_exit_with_error(type, proc_sub, message);
                };

                if (child_descriptor < 0) {
                    auto fifo_result = cjsh_filesystem::safe_open(
                        running.fifo_path, running.is_input ? O_WRONLY : O_RDONLY);
                    if (fifo_result.is_error()) {
                        exit_with_error(ErrorType::FILE_NOT_FOUND,
                                        "open: failed to open FIFO: " + fifo_result.error());
                    }
                    child_descriptor = fifo_result.value();
                }
                auto dup_result = cjsh_filesystem::move_fd(
                    child_descriptor, running.is_input ? STDOUT_FILENO : STDIN_FILENO);
                if (dup_result.is_error()) {
                    exit_with_error(
                        ErrorType::RUNTIME_ERROR,
                        "dup2: failed to connect process substitution: " + dup_result.error());
                }

                if (substitution.caller_stream) {
                    const int target = running.is_input ? STDIN_FILENO : STDOUT_FILENO;
                    const int saved = *substitution.caller_stream;
                    if (saved < 0) {
                        cjsh_filesystem::safe_close(target);
                    } else if (dup2(saved, target) < 0) {
                        exit_with_error(ErrorType::RUNTIME_ERROR,
                                        "cannot restore the caller's stream");
                    }
                }
                if (running.is_input && config::active_profile().redirections &&
                    (substitution.destination == ProcessSubstitutionDestination::Redirection ||
                     !shell->is_job_control_enabled())) {
                    exec_utils::disconnect_terminal_input();
                }
                if (readiness_pipe[1] >= 0) {
                    cjsh_filesystem::safe_close(readiness_pipe[1]);
                }

                int result = 0;
                try {
                    shell->suspend_job_control();
                    SignalHandler::prepare_substitution_child();
                    result = shell->run_exit_trap(read_exit_code_or(substitution.execute()));
                } catch (...) {
                    exec_utils::exit_child_after_exception();
                }
                read_command_flush_buffer();
                exec_utils::exit_child_with_status(result);
            }

            cjsh_filesystem::safe_close(readiness_pipe[1]);
            cjsh_filesystem::safe_close(child_descriptor);
            running.pid = pid;
            running.readiness_read_fd = readiness_pipe[0];
            resources.children.push_back(std::move(running));
        }
        // Replace each field from right to left to preserve its original byte offsets.
        std::vector<size_t> order;
        order.reserve(cmd.process_substitutions.size());
        for (size_t i = 0; i < cmd.process_substitutions.size(); ++i) {
            order.push_back(i);
        }
        std::sort(order.begin(), order.end(), [&](size_t left, size_t right) {
            return cmd.process_substitutions[left].byte_offset >
                   cmd.process_substitutions[right].byte_offset;
        });
        for (const size_t i : order) {
            const auto& slot = cmd.process_substitutions[i];
            auto& field = slot.destination == ProcessSubstitutionDestination::Argument
                              ? cmd.args.at(slot.index)
                              : cmd.redirection_order.at(slot.index).value;
            if (slot.byte_offset > field.size() ||
                field.compare(slot.byte_offset, slot.spelling.size(), slot.spelling) != 0) {
                throw std::runtime_error("cjsh: invalid process substitution destination");
            }
            field.replace(slot.byte_offset, slot.spelling.size(), paths[i]);
        }
        // The trace shows the path that the command gets, as in Bash.
        if (!cmd.args.empty() && !cmd.tree_action && !cmd.traced &&
            (!cmd.command_trace || cmd.redirection_order.empty())) {
            shell->trace_command(cmd);
        }
    } catch (...) {
        // roll back helpers already launched before propagating a partial setup
        // failure; otherwise a child may remain waiting for a FIFO peer forever.
        cleanup_process_substitutions(resources, true);
        throw;
    }

    return resources;
}

void signal_substitutions(const std::vector<pid_t>& pids, int signum) {
    for (pid_t pid : pids) {
        (void)signal_substitution_member(pid, signum);
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(100);
    while (std::any_of(pids.begin(), pids.end(),
                       [](pid_t pid) { return signal_substitution_member(pid, 0); })) {
        if (std::chrono::steady_clock::now() >= deadline) {
            for (pid_t pid : pids) {
                (void)signal_substitution_member(pid, SIGKILL);
            }
            return;
        }
        (void)poll(nullptr, 0, 2);
    }
}

void cleanup_process_substitutions(ProcessSubstitutionResources& resources,
                                   bool terminate_children) {
    if (resources.children.empty() && resources.directory_path.empty()) {
        return;
    }
    // The reader of a >( ) pipe sees the end of its input when the last writer closes it.
    resources.close_descriptors();
    std::vector<pid_t> child_pids;
    child_pids.reserve(resources.children.size());
    for (const auto& child : resources.children) {
        child_pids.push_back(child.pid);
    }
    bool cancelled = false;
    const auto cancel_if_pending = [&] {
        if (!cancelled) {
            const int pending = SignalHandler::pending_exit_signal();
            const int signum = pending ? pending : SignalHandler::termination_signal();
            if (signum == SIGHUP || signum == SIGTERM) {
                signal_substitutions(child_pids, signum);
                cancelled = true;
            }
        }
        return cancelled;
    };

    for (auto& child : resources.children) {
        if (cancel_if_pending()) {
            break;
        }
        if (!terminate_children && child.is_input) {
            release_input_substitution(child);
            continue;
        }
        // A peer may never have opened the FIFO. Supply EOF to the reader.
        if (!terminate_children &&
            (child.fifo_path.empty() ||
             open_unused_output_substitution_fifo(child.fifo_path, child.readiness_read_fd))) {
            continue;
        }
        stop_substitution_child(child.pid);
    }

    SignalMask mask({SIGCHLD, SIGHUP, SIGTERM});
    for (const auto& child : resources.children) {
        int status = 0;
        while (child.pid > 0) {
            (void)cancel_if_pending();
            const pid_t waited = waitpid(child.pid, &status, WNOHANG);
            if (waited == child.pid) {
                SignalHandler::note_child_ended();
            }
            if (waited == child.pid || (waited < 0 && errno != EINTR)) {
                break;
            }
            // macOS can lose the end-of-file of a FIFO, and the consumer then blocks in
            // read forever. Each open and close of the write end supplies it again.
            if (!child.is_input && !child.fifo_path.empty()) {
                const int fd = open(child.fifo_path.c_str(), O_WRONLY | O_NONBLOCK | O_CLOEXEC);
                if (fd >= 0) {
                    (void)close(fd);
                }
            }
            const timespec interval{0, 10'000'000};
            (void)pselect(0, nullptr, nullptr, nullptr, &interval, mask.previous_mask());
        }
    }

    for (const auto& child : resources.children) {
        if (!child.fifo_path.empty()) {
            (void)unlink(child.fifo_path.c_str());
        }
        cjsh_filesystem::safe_close(child.readiness_read_fd);
    }
    resources.children.clear();
    if (!resources.directory_path.empty()) {
        (void)rmdir(resources.directory_path.c_str());
        resources.directory_path.clear();
    }
}

int append_flags(CommandRedirectionType type) {
    const bool require_file = config::dialect_policy().execution.require_append_target &&
                              type == CommandRedirectionType::Append && shell &&
                              shell->get_shell_option(ShellOption::Noclobber) &&
                              !shell->get_shell_option(ShellOption::AppendCreate);
    return O_WRONLY | O_APPEND | (require_file ? 0 : O_CREAT);
}

void apply_child_redirections(const Command& command) {
    // Another stage can move a private descriptor after this stage prepares its redirects.
    if (!command.redirection_order.empty() && !cjsh_filesystem::PrivateFd::preserve(command)) {
        child_exit_with_error(ErrorType::RUNTIME_ERROR, "",
                              "cannot preserve a private file descriptor", 1);
    }
    // The child keeps the caller's trace descriptor until it exits or executes a program.
    if (command.simple_command && config::dialect_policy().execution.trace_redirections && shell &&
        shell->get_shell_option(ShellOption::Xtrace) && !shell->dialect_state.trace.output &&
        command.redirects_fd(STDERR_FILENO)) {
        const int minimum = first_backup_fd(command);
        const int copy = minimum < 0 ? -1 : cjsh_filesystem::dup_cloexec(STDERR_FILENO, minimum);
        if (minimum < 0 || (copy < 0 && errno != EBADF)) {
            child_exit_with_error(ErrorType::RUNTIME_ERROR, "", "cannot save the trace descriptor",
                                  EXIT_FAILURE);
        }
        static thread_local cjsh_filesystem::PrivateFd child_trace;
        child_trace.reset(cjsh_filesystem::ScopedFd(copy));
        shell->dialect_state.trace.output = &child_trace;
    }
    auto multios = prepare_redirections(command);
    const auto fail = [&](ErrorType type, const std::string& message, bool = false) {
        if (multios) {
            multios->wait(true);
        }
        child_exit_with_error(type, "", message,
                              config::dialect_policy().errors.redirection_status);
    };
    try {
        (void)apply_ordered_redirections(command, multios.get(), fail);
        if (multios) {
            multios->supervise_child();
        }
    } catch (const std::runtime_error& error) {
        fail(ErrorType::RUNTIME_ERROR, error.what());
    }
    trace_redirected_command(command);
}

}  // namespace exec_internal

namespace cjsh_filesystem {

// A redirection must see the original user descriptors. This includes both
// operands of a duplication and every launch path, including posix_spawn.
bool PrivateFd::preserve(const Command& command) {
    for (auto* item = active; item; item = item->next) {
        const int fd = item->get();
        if (fd < 0 || std::none_of(
                          command.redirection_order.begin(), command.redirection_order.end(),
                          [fd](const CommandRedirection& op) {
                              return op.destination_fd() == fd || op.target_fd == fd;
                          })) {
            continue;
        }
        const int minimum = first_backup_fd(command);
        ScopedFd copy(minimum < 0 ? -1 : dup_cloexec(fd, minimum));
        if (copy.get() < 0) {
            return false;
        }
        item->reset(std::move(copy));
    }
    return true;
}

}  // namespace cjsh_filesystem

int Exec::pin_command_redirections(Command& cmd, const std::function<int()>& action,
                                   std::vector<int>& kept, bool& invoked) {
    std::vector<int> changed;
    for (const auto& redirection : cmd.redirection_order) {
        changed.push_back(redirection.destination_fd());
        if (redirection.type == CommandRedirectionType::BothOutput) {
            changed.push_back(STDERR_FILENO);
        }
    }
    std::sort(changed.begin(), changed.end());
    changed.erase(std::unique(changed.begin(), changed.end()), changed.end());
    const int first_copy = first_backup_fd(cmd);
    if (first_copy < 0) {
        set_error(ErrorType::RUNTIME_ERROR, "", "file descriptor is too large", {});
        return EX_OSERR;
    }
    std::vector<CommandRedirection> pinned;
    const auto pin_and_run = [&]() -> int {
        for (const int fd : changed) {
            if (fd < 0) {
                continue;
            }
            const int copy = cjsh_filesystem::dup_cloexec(fd, first_copy);
            if (copy >= 0) {
                kept.push_back(copy);
                pinned.push_back({CommandRedirectionType::Duplicate, fd, copy, {}, false, {}});
            } else if (errno == EBADF) {
                pinned.push_back({CommandRedirectionType::Close, fd, -1, {}, false, {}});
            } else {
                throw std::runtime_error(std::string("cannot keep file descriptor: ") +
                                         std::strerror(errno));
            }
        }
        return action();
    };
    const size_t first = cmd.assignment_word_count;
    const std::string command_name = first < cmd.args.size() ? cmd.args[first] : std::string();
    const int status =
        run_with_command_redirections(cmd, pin_and_run, command_name, false, &invoked);
    if (!invoked) {
        last_exit_code = status;
        if (config::is_posix_mode() && is_posix_special_builtin(command_name)) {
            (void)cjsh_env::script_error_exit(status);
        }
        return status;
    }
    cmd.redirection_order = std::move(pinned);
    return status;
}

// run an action with parent-process redirections, restoring descriptors on normal
// return or caught failure unless persistence was requested. action_invoked reports
// that the action returned, distinguishing setup failure from its numeric status.
int Exec::run_with_command_redirections(Command& cmd, const std::function<int()>& action,
                                        const std::string& command_name, bool persist_fd_changes,
                                        bool* action_invoked, bool preserve_action_fds) {
    if (action_invoked) {
        *action_invoked = false;
    }

    if (!cmd.redirection_order.empty() && !cjsh_filesystem::PrivateFd::preserve(cmd)) {
        set_error(ErrorType::RUNTIME_ERROR, command_name,
                  "cannot preserve a private file descriptor", {});
        return EX_OSERR;
    }
    std::vector<int> redirected_fds;
    redirected_fds.reserve(cmd.redirection_order.size() + (preserve_action_fds ? 3U : 1U));
    const bool incremental = config::dialect_policy().execution.incremental_redirections;
    if (preserve_action_fds && !incremental) {
        redirected_fds = {STDIN_FILENO, STDOUT_FILENO, STDERR_FILENO};
    }
    auto record_fd = [&](int fd) {
        if (fd >= 0 &&
            std::find(redirected_fds.begin(), redirected_fds.end(), fd) == redirected_fds.end()) {
            redirected_fds.push_back(fd);
        }
    };
    // Bash leaves the descriptor of {name}>file open unless varredir_close is set.
    const bool close_named =
        (shell != nullptr && shell->get_shell_option(ShellOption::VarredirClose));
    for (const auto& redirection : cmd.redirection_order) {
        const int fd = redirection.destination_fd();
        const bool keep = !close_named && std::find(cmd.named_fds.begin(), cmd.named_fds.end(),
                                                    fd) != cmd.named_fds.end();
        if (!keep) {
            record_fd(fd);
        }
        if (redirection.type == CommandRedirectionType::BothOutput) {
            record_fd(STDERR_FILENO);
        }
    }
    std::sort(redirected_fds.begin(), redirected_fds.end());
    const int min_fd = first_backup_fd(cmd);
    if (min_fd < 0) {
        set_error(ErrorType::RUNTIME_ERROR, command_name, "file descriptor is too large", {});
        return EX_OSERR;
    }

    // a loop or function can launch foreground jobs while its redirections are active.
    // keep the owned terminal handle usable even when the command redirects or closes it,
    // including persistent `exec` redirections.
    if (owns_shell_terminal &&
        std::binary_search(redirected_fds.begin(), redirected_fds.end(), shell_terminal)) {
        const int terminal_copy = cjsh_filesystem::dup_cloexec(shell_terminal, min_fd);
        if (terminal_copy == -1) {
            set_error(ErrorType::RUNTIME_ERROR, command_name,
                      "failed to preserve the controlling terminal", {});
            return EX_OSERR;
        }
        cjsh_filesystem::safe_close(shell_terminal);
        shell_terminal = terminal_copy;
    }

    struct SavedDescriptor {
        int fd = -1;
        cjsh_filesystem::PrivateFd backup{
            config::dialect_policy().execution.private_redirection_backups};
        int flags = 0;
    };
    std::vector<SavedDescriptor> saved_descriptors(redirected_fds.size());
    size_t saved_count = 0;
    const auto save_descriptor = [&](int fd, bool was_closed) {
        using Result = cjsh_filesystem::Result<void>;
        if (incremental &&
            (!std::binary_search(redirected_fds.begin(), redirected_fds.end(), fd) ||
             std::any_of(saved_descriptors.begin(), saved_descriptors.end(),
                         [fd](const SavedDescriptor& saved) { return saved.fd == fd; }))) {
            return Result::ok();
        }
        const int flags = was_closed ? -1 : fcntl(fd, F_GETFD);
        // originally closed descriptors must become closed again, not copies of
        // stdin or some arbitrary backup. retain flags for descriptors that were open.
        if (was_closed || (flags == -1 && errno == EBADF)) {
            saved_descriptors[saved_count++].fd = fd;
            return Result::ok();
        }
        const int backup = flags == -1 ? -1 : cjsh_filesystem::dup_cloexec(fd, min_fd);
        if (backup == -1) {
            const int number = errno;
            if (incremental) {
                cjsh_filesystem::safe_close(fd);
            }
            return Result::error(std::to_string(fd) + ": " + std::strerror(number));
        }
        auto& saved = saved_descriptors[saved_count++];
        saved.fd = fd;
        saved.backup.reset(cjsh_filesystem::ScopedFd(backup));
        saved.flags = flags;
        return Result::ok();
    };
    cjsh_filesystem::SaveDescriptor save;
    if (incremental) {
        save = save_descriptor;
    } else {
        for (int fd : redirected_fds) {
            if (save_descriptor(fd, false).is_error()) {
                set_error(ErrorType::RUNTIME_ERROR, command_name,
                          "failed to save original file descriptors", {});
                return EXIT_FAILURE;
            }
        }
    }

    ProcessSubstitutionResources proc_resources;
    auto multios = prepare_redirections(cmd);
    // The descriptors close before the wait, so a >( ) reader sees the end of its input.
    auto restore_descriptors = [&](bool terminate_process_subs) {
        read_command_flush_buffer();
        if (terminate_process_subs) {
            for (const int fd : cmd.named_fds) {
                cjsh_filesystem::safe_close(fd);
            }
        }
        if (!persist_fd_changes) {
            for (const auto& saved : saved_descriptors) {
                if (saved.fd < 0) {
                    continue;
                }
                if (saved.backup.get() == -1) {
                    cjsh_filesystem::safe_close(saved.fd);
                } else {
                    (void)cjsh_filesystem::safe_dup2(saved.backup.get(), saved.fd);
                    // dup2 clears FD_CLOEXEC, so only a set flag needs restoring.
                    if (saved.flags != 0) {
                        (void)fcntl(saved.fd, F_SETFD, saved.flags);
                    }
                }
            }
        }
        for (auto& saved : saved_descriptors) {
            saved.backup.reset();
        }
        if (multios && (!persist_fd_changes || terminate_process_subs)) {
            multios->wait(terminate_process_subs);
        }
        if (persist_fd_changes && !terminate_process_subs) {
            detach_redirected_substitutions(proc_resources);
        }
        cleanup_process_substitutions(proc_resources, terminate_process_subs);
    };

    try {
        // earlier output belongs to the current descriptors, not to the redirections.
        read_command_flush_buffer();
        (void)flush_output_streams();
        proc_resources = setup_process_substitutions(cmd);

        ErrorInfo redirection_error;
        bool abort_input = false;
        if (!apply_ordered_redirections(
                cmd, multios.get(),
                [&](ErrorType type, const std::string& message, bool fatal) {
                    abort_input = fatal;
                    redirection_error = {type, "", message, {}};
                },
                save)) {
            // Report the error while the earlier redirections of the command apply, as Bash does.
            // A negated pipeline gives status 0, and no later step prints the
            // error of a status 0.
            set_error(redirection_error);
            print_last_error();
            restore_descriptors(true);
            if (cmd.rollback_named_fds) {
                cmd.rollback_named_fds();
            }
            if (abort_input && shell && shell->get_interpreter()) {
                return shell->get_interpreter()->stop_failed_expansion();
            }
            return config::dialect_policy().errors.redirection_status;
        }
        proc_resources.close_descriptors(true);
        proc_resources.pass_argument_descriptors();

        std::optional<DialectState::TraceScope> trace;
        if (cmd.simple_command && config::dialect_policy().execution.trace_redirections && shell &&
            !shell->dialect_state.trace.output) {
            for (const auto& saved : saved_descriptors) {
                if (saved.fd == STDERR_FILENO) {
                    trace.emplace(shell->dialect_state.trace, DialectState::Trace{&saved.backup});
                    break;
                }
            }
        }
        int exit_code = 0;
        try {
            trace_redirected_command(cmd);
            exit_code = action();
        } catch (const std::runtime_error& error) {
            auto* interpreter = shell ? shell->get_interpreter() : nullptr;
            if (interpreter == nullptr) {
                throw;
            }
            // Report the error here, so the redirections of the command apply to it.
            exit_code = interpreter->handle_runtime_exception(error);
        }
        if (action_invoked) {
            *action_invoked = true;
        }

        // flush the action's output before returning descriptors to their caller;
        // buffered bytes must not leak to the restored destination afterward.
        read_command_flush_buffer();
        exit_code = report_write_error(command_name, flush_output_streams(), exit_code);

        restore_descriptors(false);
        return exit_code;
    } catch (const std::exception& e) {
        restore_descriptors(true);
        if (cmd.rollback_named_fds) {
            cmd.rollback_named_fds();
        }
        set_error(ErrorType::RUNTIME_ERROR, command_name, std::string(e.what()));
        return EX_OSERR;
    }
}
