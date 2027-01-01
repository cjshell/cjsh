/*
  coproc_command.cpp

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

#include "coproc_command.h"
#include "exec.h"

#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <functional>
#include <iostream>
#include <string>
#include <vector>

#include "builtin_help.h"
#include "cjsh_filesystem.h"
#include "error_out.h"
#include "interpreter.h"
#include "job_control.h"
#include "read_command.h"
#include "shell.h"
#include "shell_dialect.h"
#include "signal_handler.h"
#include "trap_command.h"

namespace {

void close_fd(int& descriptor) {
    if (descriptor >= 0) {
        (void)close(descriptor);
        descriptor = -1;
    }
}

// One end of a coprocess pipe. The script can close the descriptor and use its number again, so
// each access compares the open file with the pipe.
class PipeEnd {
   public:
    PipeEnd() = default;
    explicit PipeEnd(int descriptor) : descriptor_(descriptor) {
        if (fstat(descriptor_, &pipe_) != 0) {
            descriptor_ = -1;
        }
    }
    int get() const {
        struct stat current{};
        return descriptor_ >= 0 && fstat(descriptor_, &current) == 0 &&
                       current.st_dev == pipe_.st_dev && current.st_ino == pipe_.st_ino
                   ? descriptor_
                   : -1;
    }
    void close() {
        cjsh_filesystem::safe_close(get());
        descriptor_ = -1;
    }

   private:
    int descriptor_ = -1;
    struct stat pipe_{};
};

struct Coprocess {
    std::string name;
    pid_t pid = -1;
    pid_t owner = -1;
    // An assignment fails if the script made the variable readonly. The variable stays then.
    bool owns_array = false;
    bool owns_pid = false;
    PipeEnd reader;
    PipeEnd writer;
};

// Each coprocess whose variables the shell must still remove. The last one owns open descriptors.
std::vector<Coprocess> coprocesses;

// True until the script reads the output to its end. A child of the coprocess can still write.
bool has_unread_output(const Coprocess& coprocess) {
    struct pollfd output{coprocess.reader.get(), POLLIN, 0};
    if (output.fd < 0) {
        return false;
    }
    // Look for the last writer first. No output can arrive after it ends.
    const bool open_writer = poll(&output, 1, 0) <= 0 || (output.revents & POLLHUP) == 0;
    int available = 0;
    return open_writer || (ioctl(output.fd, FIONREAD, &available) == 0 && available > 0);
}

// The status can wait for its collector, for example in a subshell that handles no SIGCHLD.
bool has_ended(const Coprocess& coprocess) {
    siginfo_t status{};
    return coprocess.owner == getpid() && (waitid(P_PID, static_cast<id_t>(coprocess.pid), &status,
                                                  WEXITED | WNOHANG | WNOWAIT) != 0
                                               ? errno == ECHILD
                                               : status.si_pid != 0);
}

// Keep the descriptors away from the numbers that scripts use, as Bash does.
void move_to_high_descriptor(int& descriptor) {
    int moved = cjsh_filesystem::dup_cloexec(descriptor, 60);
    if (moved < 0) {
        moved = cjsh_filesystem::dup_cloexec(descriptor, 10);
    }
    if (moved >= 0) {
        close_fd(descriptor);
        descriptor = moved;
    }
}

void close_pipe_pair(int descriptors[2]) {
    close_fd(descriptors[0]);
    close_fd(descriptors[1]);
}

void set_close_on_exec(int descriptor) {
    int flags = fcntl(descriptor, F_GETFD);
    if (flags >= 0) {
        (void)fcntl(descriptor, F_SETFD, flags | FD_CLOEXEC);
    }
}

std::string display_command(const std::vector<std::string>& command) {
    std::string result = "coproc";
    for (const auto& argument : command) {
        result.push_back(' ');
        result += argument;
    }
    return result;
}

int launch_coprocess(const std::string& variable_name, const std::string& command_display,
                     Shell* shell, const std::function<int()>& run_child) {
    int input_pipe[2] = {-1, -1};
    int output_pipe[2] = {-1, -1};
    if (pipe(input_pipe) != 0 || pipe(output_pipe) != 0) {
        int saved_errno = errno;
        close_pipe_pair(input_pipe);
        close_pipe_pair(output_pipe);
        print_error({ErrorType::RUNTIME_ERROR,
                     "coproc",
                     "failed to create pipes: " + std::string(std::strerror(saved_errno)),
                     {}});
        return 1;
    }

    // buffered output must not reach the terminal twice, once from each process.
    read_command_flush_buffer();
    std::cout.flush();
    std::cerr.flush();
    (void)fflush(nullptr);
    pid_t child = fork();
    if (child < 0) {
        int saved_errno = errno;
        close_pipe_pair(input_pipe);
        close_pipe_pair(output_pipe);
        print_error({ErrorType::RUNTIME_ERROR,
                     "coproc",
                     "failed to fork: " + std::string(std::strerror(saved_errno)),
                     {}});
        return 1;
    }

    if (child == 0) {
        (void)exec_utils::set_process_group(0, 0);
        reset_child_signals();
        SignalHandler::enter_subshell();
        trap_manager_enter_subshell();
        close_fd(input_pipe[1]);
        close_fd(output_pipe[0]);
        // a closed standard stream lets a pipe end take number 0 or 1. move both ends
        // above 2 first, so installing one cannot close the other.
        const int child_input = fcntl(input_pipe[0], F_DUPFD, 3);
        const int child_output = fcntl(output_pipe[1], F_DUPFD, 3);
        close_fd(input_pipe[0]);
        close_fd(output_pipe[1]);
        if (child_input < 0 || child_output < 0 ||
            cjsh_filesystem::move_fd(child_input, STDIN_FILENO).is_error() ||
            cjsh_filesystem::move_fd(child_output, STDOUT_FILENO).is_error()) {
            print_error({ErrorType::RUNTIME_ERROR,
                         "coproc",
                         "failed to connect pipes: " + std::string(std::strerror(errno)),
                         {}});
            _exit(1);
        }
        int status = 0;
        try {
            status = run_child();
        } catch (...) {
            exec_utils::exit_child_after_exception();
        }
        read_command_flush_buffer();
        std::cout.flush();
        std::cerr.flush();
        _exit(status & 0xff);
    }

    (void)exec_utils::set_process_group(child, child);
    close_fd(input_pipe[0]);
    close_fd(output_pipe[1]);
    for (auto& previous : coprocesses) {
        previous.reader.close();
        previous.writer.close();
    }
    (void)coprocesses.erase(
        std::remove_if(coprocesses.begin(), coprocesses.end(),
                       [&](const Coprocess& previous) { return previous.name == variable_name; }),
        coprocesses.end());
    move_to_high_descriptor(output_pipe[0]);
    move_to_high_descriptor(input_pipe[1]);
    set_close_on_exec(output_pipe[0]);
    set_close_on_exec(input_pipe[1]);
    auto& variables = shell->get_interpreter()->get_variable_manager();
    const bool owns_array = variables.set_indexed_array_elements(
        variable_name, {std::to_string(output_pipe[0]), std::to_string(input_pipe[1])}, true);
    // As in Bash, the process ID goes through a visible nameref, also a local one.
    const bool owns_pid = variables.assign_global_variable(
        variables.resolve_nameref_reference(variable_name + "_PID"), std::to_string(child), false);
    coprocesses.push_back({variable_name, child, getpid(), owns_array, owns_pid,
                           PipeEnd(output_pipe[0]), PipeEnd(input_pipe[1])});
    coprocess_variables_active = true;

    auto& jobs = JobManager::instance();
    int job_id = jobs.add_job(child, {child}, command_display, true, false);
    if (auto job = jobs.get_job(job_id)) {
        job->suppress_notifications = true;
    }
    jobs.set_last_background_pid(child);
    return 0;
}

bool check_coprocess_support() {
    if (config::is_posix_mode()) {
        print_error({ErrorType::INVALID_ARGUMENT,
                     "coproc",
                     "'coproc' is not available in POSIX mode",
                     {"Run without --posix to use coprocesses"}});
        return false;
    }
    return true;
}

}  // namespace

bool coprocess_variables_active = false;

int coprocess_input_fd() {
    return coprocesses.empty() ? -1 : coprocesses.back().reader.get();
}

void remove_ended_coprocesses() {
    // In Zsh, a script reads the output with "read -p" also after the coprocess ends.
    if (config::uses_job_slots()) {
        return;
    }
    auto& variables = shell->get_interpreter()->get_variable_manager();
    for (auto it = coprocesses.begin(); it != coprocesses.end();) {
        if (!has_ended(*it) || (!config::dialect_policy().builtin.discard_coprocess_output &&
                                has_unread_output(*it))) {
            ++it;
            continue;
        }
        it->reader.close();
        it->writer.close();
        if (it->owns_array) {
            (void)variables.unset_global_binding(it->name);
        }
        if (it->owns_pid) {
            (void)variables.unset_global_binding(it->name + "_PID");
        }
        it = coprocesses.erase(it);
    }
    coprocess_variables_active = !coprocesses.empty();
}

int run_coprocess(const std::string& name, const std::string& display, Shell* shell,
                  const std::function<int()>& child) {
    return check_coprocess_support() ? launch_coprocess(name, display, shell, child) : 1;
}

int coproc_command(const std::vector<std::string>& args, Shell* shell) {
    if (!check_coprocess_support()) {
        return 1;
    }
    if (builtin_handle_help(
            args, {"Usage: coproc COMMAND [ARG ...]", "       coproc [NAME] COMPOUND_COMMAND",
                   "Run a command asynchronously with a two-way pipe.",
                   "Descriptors are NAME[0]/NAME[1] and the process ID is NAME_PID.",
                   "The default NAME is COPROC."})) {
        return 0;
    }
    if (args.size() < 2) {
        print_error({ErrorType::INVALID_ARGUMENT, "coproc", "missing coprocess command", {}});
        return 2;
    }

    std::vector<std::string> command(args.begin() + 1, args.end());
    return launch_coprocess("COPROC", display_command(command), shell,
                            [shell, command] { return shell->execute_command(command); });
}
