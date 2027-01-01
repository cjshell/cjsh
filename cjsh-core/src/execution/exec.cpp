/*
  exec.cpp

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
#include <limits.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <sysexits.h>
#include <termios.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "builtin.h"
#include "cjsh_filesystem.h"
#include "dialect_builtins.h"
#include "dialect_jobs.h"
#include "dialect_redirections.h"
#include "echo_command.h"
#include "error_out.h"
#include "exec_internal.h"
#include "interpreter.h"
#include "interpreter_error.h"
#include "job_control.h"
#include "parser.h"
#include "read_command.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"
#include "signal_handler.h"
#include "string_utils.h"
#include "trap_command.h"
#include "wait_status_utils.h"

// execute prepared commands and pipelines in the appropriate process context.
// this layer owns launch-time descriptors, child setup, and redirection scopes.
// exec_capture.cpp owns output capture. exec_jobs.cpp owns foreground waiting and
// execution-side job transitions after launch. parser expansion must not be
// repeated from display text.

using namespace exec_internal;

namespace {

// Copy FD with close-on-exec to the highest free descriptor below 256, as bash does.
// A command can then open any lower descriptor, such as with exec 4<file, without
// replacing the copy.
int save_fd_high(int fd) {
    int top = 256;
    struct rlimit limit{};
    if (getrlimit(RLIMIT_NOFILE, &limit) == 0 && limit.rlim_cur < static_cast<rlim_t>(top)) {
        top = static_cast<int>(limit.rlim_cur);
    }
    for (int candidate = top - 1; candidate >= 10; --candidate) {
        if (fcntl(candidate, F_GETFD) == -1 && errno == EBADF) {
            const int copy = cjsh_filesystem::dup_cloexec(fd, candidate);
            if (copy != -1) {
                return copy;
            }
            break;
        }
    }
    return cjsh_filesystem::dup_cloexec(fd, 10);
}

#if defined(__APPLE__) || defined(__linux__)
pid_t spawn_external_command(const std::vector<std::string>& args, const std::string& path) {
    return exec_internal::spawn_external_command_with_actions(args, path, -1, -1, {});
}
#endif

bool can_tail_exec_external(bool monitor_mode, const std::string& cached_exec_path,
                            const std::vector<std::pair<std::string, std::string>>& env_assignments,
                            bool has_output_pty, bool has_proc_subs) {
    // A monitored child can replace itself so its parent receives the signal, not exit 130.
    const auto* jobs = config::active_profile().jobs;
    const bool replace_child = jobs && jobs->trap_foreground_interrupt && shell &&
                               shell->get_shell_option(ShellOption::Monitor) &&
                               SignalHandler::is_forked_child();
    if (monitor_mode ||
        (!replace_child && (config::interactive_mode || config::force_interactive ||
                            SignalHandler::owns_substitution_group())) ||
        cached_exec_path.empty() || has_output_pty || has_proc_subs ||
        SignalHandler::has_pending_termination_signal() ||
        (SignalHandler::startup_interrupted() && !SignalHandler::executing_trap()) ||
        shell == nullptr || shell->has_active_exit_handlers() ||
        trap_manager_has_active_err_trap()) {
        return false;
    }
    return std::all_of(env_assignments.begin(), env_assignments.end(),
                       [](const auto& assignment) { return assignment.first != "PATH"; });
}

// Return the output of a builtin that can write to an empty pipe without a child.
std::optional<std::string> inline_pipeline_output(const std::vector<std::string>& args) {
    if (args.empty() || (args[0] != "echo" && args[0] != "printf") || !shell ||
        !shell->get_builtins() || !shell->get_builtins()->is_builtin_command(args[0]) ||
        !builtin_has_flag(args[0], kFlagFastStandalone) ||
        shell->get_shell_option(ShellOption::Xtrace) ||
        trap_manager_has_active_traps_for_current_pid()) {
        return std::nullopt;
    }
    auto* interpreter = shell->get_interpreter();
    if (interpreter && (interpreter->resolves_to_function(args[0]) ||
                        interpreter->get_variable_manager().has_any_nameref())) {
        return std::nullopt;
    }
    // A literal format writes its bytes once, without a newline.
    if (args[0] == "printf") {
        if (args.size() != 2 || args[1].size() > _POSIX_PIPE_BUF || args[1].rfind('-', 0) == 0 ||
            args[1].find_first_of("%\\") != std::string::npos) {
            return std::nullopt;
        }
        return args[1];
    }
    if (args.size() == 2 && (args[1] == "--help" || args[1] == "-h")) {
        return std::nullopt;
    }
    std::string payload = format_echo(args);
    constexpr size_t kMaxInlineEchoBytes = 4096;
    if (payload.size() > kMaxInlineEchoBytes) {
        return std::nullopt;
    }
    return payload;
}

bool try_write_inline_pipe_stage(int write_fd, std::string_view payload) {
    if (write_fd < 0) {
        return false;
    }
    // The first stage owns an empty pipe. An atomic write needs no change to its flags.
    if (payload.size() <= _POSIX_PIPE_BUF) {
        return cjsh_filesystem::write_all(write_fd, payload).is_ok();
    }
    const int original_flags = fcntl(write_fd, F_GETFL);
    if (original_flags < 0 || fcntl(write_fd, F_SETFL, original_flags | O_NONBLOCK) < 0) {
        return false;
    }
    size_t written = 0;
    bool ok = true;
    while (written < payload.size()) {
        const ssize_t count = write(write_fd, payload.data() + written, payload.size() - written);
        if (count > 0) {
            written += static_cast<size_t>(count);
            continue;
        }
        if (count < 0 && errno == EINTR) {
            continue;
        }
        ok = false;
        break;
    }
    if (!ok) {
        (void)fcntl(write_fd, F_SETFL, original_flags);
        if (written == 0) {
            return false;
        }
        // Finish writing remaining bytes if part of the payload already entered the pipe.
        return cjsh_filesystem::write_all(write_fd, payload.substr(written)).is_ok();
    }
    return true;
}

std::string join_arguments(const std::vector<std::string>& args) {
    return string_utils::join_strings(args, " ");
}

// preserve terminal-like output for silent auto-background jobs without giving
// the relay a controlling terminal. copy presentation settings when available.
std::optional<PtyPair> create_output_pty(int terminal_fd) {
    int master_fd = posix_openpt(O_RDWR | O_NOCTTY);
    if (master_fd < 0) {
        return std::nullopt;
    }
    if (grantpt(master_fd) < 0 || unlockpt(master_fd) < 0) {
        cjsh_filesystem::safe_close(master_fd);
        return std::nullopt;
    }
    char* slave_name = ptsname(master_fd);
    if (slave_name == nullptr) {
        cjsh_filesystem::safe_close(master_fd);
        return std::nullopt;
    }

    int slave_fd = open(slave_name, O_RDWR | O_NOCTTY);
    if (slave_fd < 0) {
        cjsh_filesystem::safe_close(master_fd);
        return std::nullopt;
    }

    struct termios term_state{};
    if (tcgetattr(terminal_fd, &term_state) == 0) {
        (void)tcsetattr(slave_fd, TCSANOW, &term_state);
    }

    struct winsize ws{};
    if (ioctl(terminal_fd, TIOCGWINSZ, &ws) == 0) {
        (void)ioctl(slave_fd, TIOCSWINSZ, &ws);
    }

    (void)cjsh_filesystem::set_close_on_exec(master_fd);

    return PtyPair{master_fd, slave_fd};
}

// the detached worker owns the pty master until EOF/error. keep draining even
// when forwarding is disabled so a silenced background child cannot fill the pty;
// discarded output is not buffered for a later foreground transition.
std::shared_ptr<OutputRelayState> start_output_relay(int master_fd, bool forward) {
    try {
        auto relay = std::make_shared<OutputRelayState>();
        relay->master_fd = master_fd;
        relay->forward.store(forward);
        std::thread t = with_signals_blocked([&] {
            return std::thread([relay] {
                char buffer[4096];
                while (true) {
                    ssize_t bytes_read = read(relay->master_fd, buffer, sizeof(buffer));
                    if (bytes_read == 0) {
                        break;
                    }
                    if (bytes_read < 0) {
                        if (errno == EINTR) {
                            continue;
                        }
                        break;
                    }
                    if (relay->forward.load()) {
                        (void)cjsh_filesystem::write_all(
                            STDOUT_FILENO,
                            std::string_view(buffer, static_cast<size_t>(bytes_read)));
                    }
                }
                cjsh_filesystem::safe_close(relay->master_fd);
            });
        });
        t.detach();
        return relay;
    } catch (...) {
        cjsh_filesystem::safe_close(master_fd);
        throw;
    }
}

struct CommandExecutionPlan {
    bool is_builtin{false};
    std::string cached_exec_path;
};

int execute_builtin_or_special_command(const std::vector<std::string>& cmd_args) {
    Built_ins* builtins = shell ? shell->get_builtins() : nullptr;
    if (builtins != nullptr) {
        return builtins->builtin_or_runtime_command(cmd_args);
    }

    return 1;
}

bool is_builtin_or_special_command(const std::vector<std::string>& cmd_args,
                                   std::optional<std::string_view> path = std::nullopt) {
    if (cmd_args.empty() || !shell) {
        return false;
    }

    Built_ins* builtins = shell->get_builtins();
    const auto* search = config::active_profile().search;
    return builtins != nullptr && builtins->is_builtin_or_runtime_command(cmd_args[0]) &&
           (!search || !search->prefer_external || !search->prefer_external(cmd_args[0], path));
}

CommandExecutionPlan resolve_command_exec_plan(
    const std::vector<std::string>& cmd_args, std::optional<bool> known_builtin = std::nullopt,
    bool default_path = false, std::optional<std::string_view> path_override = std::nullopt) {
    CommandExecutionPlan plan;
    plan.is_builtin =
        known_builtin ? *known_builtin : is_builtin_or_special_command(cmd_args, path_override);

    if (!cmd_args.empty() && !plan.is_builtin) {
        if (default_path) {
            plan.cached_exec_path = cjsh_filesystem::find_executable_in_default_path(cmd_args[0]);
        } else if (path_override.has_value()) {
            plan.cached_exec_path =
                cjsh_filesystem::find_executable_in_path_string(cmd_args[0], *path_override);
        } else if (config::dialect_policy().execution.functions_replace_hash && shell &&
                   shell->get_interpreter() &&
                   shell->get_interpreter()->has_function(cmd_args[0])) {
            // The command prefix bypasses a function without replacing its table entry.
            plan.cached_exec_path = cjsh_filesystem::resolve_executable_readonly(cmd_args[0]);
        } else {
            plan.cached_exec_path = cjsh_filesystem::resolve_executable_for_execution(cmd_args[0]);
        }
    }

    return plan;
}

// The redirections of the command stay in effect for the EXIT trap of the child, as in Bash.
// A copy of the replaced descriptors would keep a pipe of the parent open while the child runs.
[[noreturn]] void finish_shell_child(int status) {
    if (cjsh_env::exit_requested()) {
        status = read_exit_code_or(status);
    }
    if (shell) {
        status = shell->run_exit_trap(status);
    }
    (void)fflush(stdout);
    (void)fflush(stderr);
    read_command_flush_buffer();
    exec_utils::exit_child_with_status(status);
}

// Call this in a handler. Print the message of an error that the child did not report.
[[noreturn]] void finish_failed_child() {
    try {
        throw;
    } catch (const InterpreterError& error) {
        if (error.kind != InterpreterError::Kind::SignalExit && shell && shell->get_interpreter()) {
            finish_shell_child(shell->get_interpreter()->handle_runtime_exception(error));
        }
    } catch (...) {
    }
    exec_utils::exit_child_after_exception();
}

[[noreturn]] void exec_builtin_or_external_child(const std::vector<std::string>& cmd_args,
                                                 bool is_builtin,
                                                 const std::string& cached_exec_path) {
    if (is_builtin) {
        int exit_code = 0;
        try {
            exit_code = execute_builtin_or_special_command(cmd_args);
        } catch (...) {
            finish_failed_child();
        }
        finish_shell_child(exit_code);
    }

    const char* exec_override = cached_exec_path.empty() ? nullptr : cached_exec_path.c_str();
    exec_external_child(cmd_args, exec_override);
}

void attach_output_relay_to_job(Job& job, const std::optional<PtyPair>& output_pty,
                                std::shared_ptr<OutputRelayState>& output_relay) {
    if (!output_pty.has_value()) {
        return;
    }

    cjsh_filesystem::safe_close(output_pty->slave_fd);
    output_relay = start_output_relay(output_pty->master_fd, !job.background);
    job.output_relay = output_relay;
}

bool command_has_stdout_redirection(const Command& cmd) {
    return cmd.redirects_fd(STDOUT_FILENO);
}

bool command_has_stderr_redirection(const Command& cmd) {
    return cmd.redirects_fd(STDERR_FILENO);
}

void apply_assignments_to_shell_env(
    const std::vector<std::pair<std::string, std::string>>& assignments) {
    if (!shell || assignments.empty()) {
        return;
    }

    auto& env_vars = cjsh_env::env_vars();
    auto* interpreter = shell->get_interpreter();
    const bool uses_attributes = interpreter != nullptr && !config::is_posix_mode() &&
                                 !config::dialect_policy().variables.typeset_attributes;
    for (const auto& env : assignments) {
        const std::string value =
            uses_attributes
                ? interpreter->get_variable_manager().assigned_value(env.first, env.second)
                : env.second;
        env_vars[env.first] = value;
        cjsh_env::mirror_set_to_process_env(env.first, value);
        if (env.first == "PATH") {
            cjsh_filesystem::reset_path_hash();
        }
    }
}

std::shared_ptr<Job> make_single_process_job(pid_t pid, const std::string& command, bool background,
                                             bool auto_background_on_stop,
                                             bool auto_background_on_stop_silent,
                                             bool process_group = true) {
    auto job =
        std::make_shared<Job>(0, pid, std::vector<pid_t>{pid}, command, background, process_group);
    job->auto_background_on_stop = auto_background_on_stop;
    job->auto_background_on_stop_silent = auto_background_on_stop_silent;
    return job;
}

// a background command word runs as a one-stage job on the general fork path. that
// path applies redirections in the child and also runs functions and builtins there.
bool is_background_command_job(const Command& cmd) {
    std::vector<std::pair<std::string, std::string>> assignments;
    return cmd.background && (cmd.tree_action || cmd.prepare_in_child ||
                              cmd.collect_env_assignments(assignments) < cmd.args.size());
}

std::string job_display_text(const Command& cmd) {
    if (cmd.job_text) {
        return *cmd.job_text;
    }
    return cmd.tree_action || cmd.prepare_in_child ? cmd.original_text : join_arguments(cmd.args);
}

bool prints_job_notices() {
    return config::interactive_mode || config::force_interactive;
}

std::array<int, 2> make_launch_barrier(bool foreground_job_control, int shell_terminal) {
    std::array<int, 2> barrier{-1, -1};
    if (foreground_job_control && isatty(shell_terminal) != 0) {
        (void)pipe(barrier.data());
    }
    return barrier;
}

// POSIX: without job control, an asynchronous list ignores SIGINT and SIGQUIT.
void ignore_interrupts_in_async_list() {
    // Record the dispositions so that the commands in the list also ignore these signals.
    const bool inherit = config::dialect_policy().execution.preserve_ignored_signals;
    SignalHandler::ignore_signal(SIGINT, inherit);
    SignalHandler::ignore_signal(SIGQUIT, inherit);
}

void wait_for_launch_and_reset_signals(const std::array<int, 2>& barrier) {
    if (barrier[0] >= 0) {
        (void)close(barrier[1]);
        char ready = 0;
        while (read(barrier[0], &ready, 1) < 0 && errno == EINTR) {
        }
        (void)close(barrier[0]);
    }
    reset_child_signals();
}

void prepare_single_command_child(bool monitor_mode, const std::array<int, 2>& launch_barrier,
                                  const std::optional<PtyPair>& output_pty,
                                  std::string_view command_name) {
    const pid_t child_pid = getpid();
    if (monitor_mode && exec_utils::set_process_group(child_pid, child_pid) < 0) {
        child_exit_with_error(
            ErrorType::RUNTIME_ERROR, std::string(command_name),
            std::string("setpgid: failed to set process group ID in child: ") + strerror(errno));
    }

    wait_for_launch_and_reset_signals(launch_barrier);

    if (output_pty.has_value()) {
        if (dup2(output_pty->slave_fd, STDOUT_FILENO) == -1) {
            child_exit_with_error(
                ErrorType::RUNTIME_ERROR, std::string(command_name),
                std::string("dup2: failed to attach output relay stdout: ") + strerror(errno));
        }
        if (dup2(output_pty->slave_fd, STDERR_FILENO) == -1) {
            child_exit_with_error(
                ErrorType::RUNTIME_ERROR, std::string(command_name),
                std::string("dup2: failed to attach output relay stderr: ") + strerror(errno));
        }
        close_output_pty(output_pty);
    }
}

bool strip_temporary_env_assignments(
    Command& cmd, size_t cmd_start_idx, size_t original_arg_count,
    std::vector<std::pair<std::string, std::string>>& assignments) {
    const bool has_temporary_env = cmd_start_idx > 0 && cmd_start_idx < original_arg_count;
    if (has_temporary_env) {
        auto erase_end = cmd.args.begin() +
                         static_cast<std::vector<std::string>::difference_type>(cmd_start_idx);
        (void)cmd.args.erase(cmd.args.begin(), erase_end);
        cmd.assignment_word_count = 0;
        for (auto& location : cmd.process_substitutions) {
            if (location.destination == ProcessSubstitutionDestination::Argument &&
                location.index >= cmd_start_idx) {
                location.index -= cmd_start_idx;
            }
        }
    }
    if (cmd.login_name && !cmd.args.empty() &&
        !shell->get_interpreter()->resolves_to_function(cmd.args.front())) {
        const size_t name = cmd.args.front() == "builtin" ? 1 : 0;
        const bool wrapper =
            name < cmd.args.size() && (cmd.args[name] == "command" || cmd.args[name] == "exec");
        const size_t target = name + (wrapper ? 1 : 0);
        if (target >= cmd.args.size() || (!wrapper && is_builtin_or_special_command(cmd.args))) {
            return has_temporary_env;
        }
        const std::string login_name = "-" + cmd.args[target];
        // The login prefix ends option parsing for command and exec.
        if (wrapper && cmd.args[target].size() > 1 && cmd.args[target].front() == '-') {
            cmd.args.insert(cmd.args.begin() + static_cast<std::ptrdiff_t>(target), "--");
            for (auto& location : cmd.process_substitutions) {
                if (location.destination == ProcessSubstitutionDestination::Argument &&
                    location.index >= target) {
                    ++location.index;
                }
            }
        }
        if (std::getenv("ARGV0") == nullptr &&
            std::none_of(assignments.begin(), assignments.end(),
                         [](const auto& entry) { return entry.first == "ARGV0"; })) {
            assignments.emplace_back("ARGV0", login_name);
            return true;
        }
    }
    return has_temporary_env;
}

using cjsh_env::TemporaryEnvAssignmentScope;

}  // namespace

namespace exec_internal {

int extract_exit_code(int status) {
    return wait_status_utils::to_exit_code(status);
}

}  // namespace exec_internal

// retain a terminal descriptor separate from redirected stdin where possible.
// Shell still decides whether this process has authority to manage that terminal.
Exec::Exec() : shell_pgid(getpid()), shell_terminal(STDIN_FILENO), shell_is_interactive(false) {
    bool requested_interactive = config::interactive_mode || config::force_interactive;
    shell_is_interactive = requested_interactive;

#ifdef O_CLOEXEC
    int tty_fd = open("/dev/tty", O_RDWR | O_CLOEXEC);
#else
    int tty_fd = open("/dev/tty", O_RDWR);
#endif
    // keep the terminal above 0-9, which scripts use for their own redirections.
    if (tty_fd >= 0 && tty_fd < 10) {
        const int high = cjsh_filesystem::dup_cloexec(tty_fd, 10);
        if (high >= 0) {
            (void)close(tty_fd);
            tty_fd = high;
        }
    }
    if (tty_fd >= 0) {
        shell_terminal = tty_fd;
        owns_shell_terminal = true;
    }
}

Exec::~Exec() {
    int attempts = 0;
    const int max_cleanup_iterations = 50;
    for (; attempts < max_cleanup_iterations; ++attempts) {
        const pid_t reaped = waitpid(-1, nullptr, WNOHANG);
        if (reaped == 0 || (reaped < 0 && errno != EINTR)) {
            break;
        }
    }

    if (attempts == max_cleanup_iterations) {
        print_error({ErrorType::RUNTIME_ERROR,
                     ErrorSeverity::WARNING,
                     "exec",
                     "destructor hit maximum cleanup iterations, some zombies may remain",
                     {}});
    }

    if (owns_shell_terminal && shell_terminal >= 0) {
        (void)close(shell_terminal);
        shell_terminal = STDIN_FILENO;
        owns_shell_terminal = false;
    }
}

bool Exec::handle_empty_args(const std::vector<std::string>& args) {
    if (!args.empty()) {
        return false;
    }

    set_error(ErrorType::INVALID_ARGUMENT, "",
              "cannot execute empty command - no arguments provided");
    last_exit_code = EX_DATAERR;
    return true;
}

std::optional<int> Exec::handle_prepared_assignments(const cjsh_env::PreparedCommand& command) {
    if (handle_empty_args(command.original_args())) {
        set_last_pipeline_statuses({last_exit_code});
        return last_exit_code;
    }
    if (!command.args.empty()) {
        return std::nullopt;
    }
    apply_assignments_to_shell_env(command.assignments);
    last_exit_code = 0;
    set_last_pipeline_statuses({0});
    return 0;
}

void exec_utils::disconnect_terminal_input() {
    if (!isatty(STDIN_FILENO)) {
        return;
    }
    const auto input = cjsh_filesystem::safe_open("/dev/null", O_RDONLY);
    if (input.is_error()) {
        child_exit_with_error(ErrorType::RUNTIME_ERROR, "/dev/null", input.error());
    }
    const auto result = cjsh_filesystem::move_fd(input.value(), STDIN_FILENO);
    if (result.is_error()) {
        child_exit_with_error(ErrorType::RUNTIME_ERROR, "/dev/null", result.error());
    }
}

// flag commands that need more than direct builtin dispatch. this predicate also
// selects scoped-redirection paths for functions/builtins; true does not by itself
// guarantee that the caller will fork and discard parent-shell state.
bool Exec::requires_fork(const Command& cmd) const {
    return cmd.background || !cmd.process_substitutions.empty() || !cmd.redirection_order.empty();
}

// The index of the name that a sequence of "command" words runs.
static size_t command_name_index(const std::vector<std::string>& args) {
    size_t i = 0;
    while (i < args.size() && builtin_has_flag(args[i], kFlagCommandPrefix)) {
        ++i;
        // Only -p can precede a command that changes the shell descriptors.
        while (i < args.size() && args[i].size() > 1 && args[i].front() == '-' &&
               args[i].find_first_not_of('p', 1) == std::string::npos) {
            ++i;
        }
        if (i < args.size() && args[i] == "--") {
            ++i;
        }
    }
    return i;
}

static bool exec_keeps_redirections(const std::vector<std::string>& args) {
    const size_t i = command_name_index(args);
    if (i >= args.size() || !builtin_has_flag(args[i], kFlagExec)) {
        return false;
    }
    if (i + 1 == args.size()) {
        return true;
    }
    return i + 2 == args.size() &&
           args.back() == (config::dialect_policy().builtin.login_exec ? "-" : "--");
}

// preserve parent-shell builtin effects while temporarily changing descriptors.
// bare exec is the exception: its redirections are requested as persistent state.
int Exec::execute_builtin_with_redirections(Command cmd) {
    if (!shell || (shell->get_builtins() == nullptr)) {
        set_error(ErrorType::FATAL_ERROR, "builtin",
                  "no shell context available for builtin execution");
        last_exit_code = EX_SOFTWARE;
        return EX_SOFTWARE;
    }

    const bool persist_fd_changes = exec_keeps_redirections(cmd.args);
    std::string command_name = cmd.args.empty() ? "builtin" : cmd.args[0];

    auto action = [&]() -> int { return execute_builtin_or_special_command(cmd.args); };

    bool action_invoked = false;
    // only leaf builtins can omit untouched standard descriptors. other
    // builtins may run hooks, traps, or nested code that changes descriptors.
    const bool preserve_action_fds = !builtin_has_flag(command_name, kFlagLeaf);
    int exit_code = run_with_command_redirections(cmd, action, command_name, persist_fd_changes,
                                                  &action_invoked, preserve_action_fds);

    if (!action_invoked) {
        last_exit_code = exit_code;
        if (config::is_posix_mode() && is_posix_special_builtin(command_name)) {
            (void)cjsh_env::script_error_exit(exit_code);
        }
        return exit_code;
    }

    auto exit_result = job_utils::make_exit_error_result(command_name, exit_code,
                                                         "builtin command completed successfully",
                                                         "builtin command failed with exit code ");
    set_error(exit_result.type, command_name, exit_result.message);
    last_exit_code = exit_code;
    return exit_code;
}

void Exec::warn_parent_setpgid_failure() {
    if (errno != EACCES && errno != ESRCH) {
        set_error(ErrorType::RUNTIME_ERROR, "setpgid",
                  "failed to set process group ID in parent: " + std::string(strerror(errno)));
    }
}

void Exec::set_last_pipeline_statuses(std::vector<int> statuses) {
    if (last_pipeline_statuses != statuses) {
        last_pipeline_statuses = std::move(statuses);
        ++pipeline_status_seq;
    }
}

void Exec::set_last_single_pipeline_status(int status) {
    last_exit_code = status;
    if (last_pipeline_statuses.size() == 1 && last_pipeline_statuses[0] == status) {
        return;
    }
    last_pipeline_statuses.assign(1, status);
    ++pipeline_status_seq;
}

int Exec::execute_prepared_command_sync(cjsh_env::PreparedCommand command) {
    const auto& args = command.original_args();
    if (shell) {
        shell->mark_terminal_dirty();
    }
    const bool monitor_mode = shell && shell->is_job_control_enabled();
    if (auto status = handle_prepared_assignments(command)) {
        return *status;
    }
    const auto& env_assignments = command.assignments;
    auto& cmd_args_value = command.args;

    const auto path_override = cjsh_env::find_path_assignment_override(env_assignments);
    auto [is_builtin, cached_exec_path] = resolve_command_exec_plan(
        cmd_args_value, command.is_builtin, command.default_path, path_override);

    if (auto handler_exit_code = run_command_not_found_handler(cmd_args_value, env_assignments,
                                                               is_builtin, cached_exec_path)) {
        last_exit_code = *handler_exit_code;
        set_last_pipeline_statuses({*handler_exit_code});
        return *handler_exit_code;
    }

    if (command.tail_exec && !is_builtin &&
        can_tail_exec_external(monitor_mode, cached_exec_path, env_assignments, false, false)) {
        flush_standard_streams_before_fork();
        cjsh_env::apply_env_assignments(env_assignments);
        reset_child_signals();
        exec_external_child(cmd_args_value, cached_exec_path.c_str());
    }

    auto launch_barrier =
        make_launch_barrier(monitor_mode && gives_terminal_to_jobs(), shell_terminal);

    pid_t pid = -1;
#if defined(__APPLE__) || defined(__linux__)
    // Substitutions use the fork path to manage process groups and relay signals.
    if (!monitor_mode && !shell_is_interactive && !is_builtin && env_assignments.empty() &&
        !cached_exec_path.empty() && !SignalHandler::in_substitution()) {
        pid = spawn_external_command(cmd_args_value, cached_exec_path);
    }
#endif
    if (pid < 0) {
        pid = fork_command_child();
    }

    if (pid == -1) {
        set_error(ErrorType::RUNTIME_ERROR, cmd_args_value.empty() ? "unknown" : cmd_args_value[0],
                  "failed to fork process: " + std::string(strerror(errno)), {});
        cjsh_filesystem::safe_close(launch_barrier[0]);
        cjsh_filesystem::safe_close(launch_barrier[1]);
        last_exit_code = EX_OSERR;
        set_last_pipeline_statuses({EX_OSERR});
        return EX_OSERR;
    }

    if (pid == 0) {
        cjsh_env::apply_env_assignments(env_assignments);

        prepare_single_command_child(
            monitor_mode, launch_barrier, std::nullopt,
            cmd_args_value.empty() ? "command" : std::string_view(cmd_args_value[0]));

        // The default or overridden path does not hold the command. execvp must not search PATH.
        if ((command.default_path || path_override.has_value()) && !is_builtin &&
            cached_exec_path.empty()) {
            report_exec_failure(
                cmd_args_value, ENOENT,
                command.default_path ? cjsh_filesystem::default_utility_path() : path_override);
        }
        exec_builtin_or_external_child(cmd_args_value, is_builtin, cached_exec_path);
    }

    cjsh_filesystem::safe_close(launch_barrier[0]);
    const bool is_interactive =
        shell_is_interactive || config::interactive_mode || config::force_interactive;
    if (!monitor_mode && !is_interactive) {
        ForegroundWait foreground_wait;
        cjsh_filesystem::safe_close(launch_barrier[1]);
        last_foreground_sigint = false;
        const int foreground_job_id = -pid;
        auto fg_job = make_single_process_job(pid, args[0], false, false, false, false);
        {
            std::lock_guard<std::mutex> lock(jobs_mutex);
            jobs.emplace(foreground_job_id, fg_job);
        }
        const auto process_wait_signals = [&] {
            if (shell) {
                (void)shell->process_pending_signals(false);
            } else if (auto* signal_handler = SignalHandler::instance()) {
                (void)signal_handler->process_pending_signals(this, false);
            }
        };
        const auto interrupted_exit = [&] {
            const int code = SignalHandler::termination_signal() != 0
                                 ? 128 + SignalHandler::termination_signal()
                                 : 0;
            last_exit_code = code;
            set_last_pipeline_statuses({code});
            return code;
        };
        process_wait_signals();
        if (cjsh_env::exit_requested()) {
            return interrupted_exit();
        }
        int status = 0;
        pid_t wpid = 0;
        const auto check_reaped = [&]() -> bool {
            std::lock_guard<std::mutex> lock(jobs_mutex);
            if (!fg_job->completed()) {
                return false;
            }
            status = fg_job->last_status;
            wpid = pid;
            return true;
        };
        if (!check_reaped()) {
            wpid = SignalHandler::wait_for_foreground_child(pid, &status, 0);
            while (wpid == -1 && errno == EINTR) {
                process_wait_signals();
                if (cjsh_env::exit_requested()) {
                    return interrupted_exit();
                }
                if (check_reaped()) {
                    break;
                }
                wpid = SignalHandler::wait_for_foreground_child(pid, &status, 0);
            }
            if (wpid == -1 && errno == ECHILD) {
                (void)check_reaped();
            }
        }
        remove_job(foreground_job_id);
        if (wpid > 0) {
            if (WIFSIGNALED(status) && WTERMSIG(status) == SIGINT) {
                SignalHandler::note_startup_interrupt();
            }
            ForegroundWait::child_finished(status);
            last_foreground_sigint = WIFSIGNALED(status) && WTERMSIG(status) == SIGINT;
        }
        const int exit_code = (wpid == -1) ? EX_OSERR : extract_exit_code(status);
        if (wpid == -1) {
            set_error(ErrorType::RUNTIME_ERROR, "waitpid",
                      "failed to wait for child process: " + std::string(strerror(errno)));
        } else {
            set_error_from_wait_status(args[0], status);
        }
        last_exit_code = exit_code;
        set_last_pipeline_statuses({exit_code});
        return exit_code;
    }

    if (monitor_mode && exec_utils::set_process_group(pid, pid) < 0) {
        warn_parent_setpgid_failure();
    }

    // parent and child both establish grouping to tolerate either scheduling order.
    // retain the barrier writer with the job until foreground handoff releases it.
    auto job = make_single_process_job(pid, args[0], false, false, false, monitor_mode);
    job->launch_barrier_fd = launch_barrier[1];

    int job_id = add_job(job);

    std::string full_command =
        command.job_text ? std::move(*command.job_text) : join_arguments(args);
    int new_job_id = JobManager::instance().add_job(job, full_command);

    put_job_in_foreground(job_id);

    std::lock_guard<std::mutex> lock(jobs_mutex);
    auto it = jobs.find(job_id);
    int exit_code = last_exit_code;
    std::optional<int> completed_status;

    if (it != jobs.end() && it->second->completed()) {
        completed_status = it->second->status;
        exit_code = extract_exit_code(*completed_status);
        JobManager::instance().remove_job(new_job_id);
        (void)jobs.erase(it);
    } else if (it != jobs.end() && it->second->stopped()) {
        if (WIFSTOPPED(it->second->status)) {
            exit_code = 128 + WSTOPSIG(it->second->status);
        }
    }

    // wait_for_job has already recorded the result of a completed foreground job.
    if (!completed_status.has_value()) {
        auto exit_result = job_utils::make_exit_error_result(
            args[0], exit_code, "command completed successfully", "command failed with exit code ");
        set_error(exit_result.type, args[0], exit_result.message);
    }
    last_exit_code = exit_code;
    set_last_pipeline_statuses({exit_code});

    return exit_code;
}

// execute parsed stages while keeping per-stage statuses separate from the final
// shell result. a single foreground builtin/function can stay in the current
// process; multi-stage pipelines run members in children connected by pipes.
int Exec::execute_pipeline(const std::vector<Command>& input_commands) {
    const auto& commands = input_commands;
    ActiveLineScope single_command_line(commands.size() == 1 && commands[0].source_line > 0
                                            ? commands[0].source_line
                                            : ActiveLineScope::current_line());
    const bool pipeline_negated = (!commands.empty() && commands[0].negate_pipeline);
    if (shell) {
        shell->mark_terminal_dirty();
    }
    const bool monitor_mode = shell && shell->is_job_control_enabled();

    // pipefail selects the rightmost failing stage in launch order, not the last
    // child to exit. leading ! inverts that aggregate afterward, not PIPESTATUS.
    auto apply_pipefail = [&](int exit_code, const std::vector<int>& statuses) -> int {
        if (!shell || !shell->get_shell_option(ShellOption::Pipefail)) {
            return exit_code;
        }
        if (statuses.empty()) {
            return exit_code;
        }
        int pipefail_exit = 0;
        for (int status : statuses) {
            if (status > 0) {
                pipefail_exit = status;
            }
        }
        return pipefail_exit;
    };

    auto finalize_exit = [&](int exit_code) -> int {
        int effective = exit_code;
        // An error that stops the line keeps its status, as in Bash.
        const ShellScriptInterpreter* interpreter = shell ? shell->get_interpreter() : nullptr;
        if (pipeline_negated && (interpreter == nullptr || !interpreter->line_stopped())) {
            effective = (exit_code == 0) ? 1 : 0;
        }
        last_exit_code = effective;
        return effective;
    };

    if (commands.empty()) {
        set_error(ErrorType::INVALID_ARGUMENT, "",
                  "cannot execute empty pipeline - no commands provided", {});
        set_last_pipeline_statuses({EX_USAGE});
        return finalize_exit(EX_USAGE);
    }

    if (shell && shell->get_shell_option(ShellOption::Noexec)) {
        const bool is_background = commands.back().background;
        if (!is_background) {
            set_last_pipeline_statuses(std::vector<int>(commands.size(), 0));
        }
        return finalize_exit(0);
    }

    if (commands.size() == 1 && !commands[0].subshell_job &&
        !is_background_command_job(commands[0])) {
        Command cmd = commands[0];
        if (cmd.tree_action) {
            const auto action = [&] { return cmd.tree_action(cmd); };
            const bool persist =
                config::dialect_policy().builtin.login_exec && exec_keeps_redirections(cmd.args);
            const int status = requires_fork(cmd) ? run_with_command_redirections(
                                                        cmd, action, cmd.original_text, persist)
                                                  : action();
            set_last_single_pipeline_status(status);
            return finalize_exit(status);
        }
        std::vector<std::pair<std::string, std::string>> env_assignments;
        size_t cmd_start_idx = cmd.collect_env_assignments(env_assignments);
        const size_t original_arg_count = cmd.args.size();

        if (!cjsh_env::remove_readonly_assignments(env_assignments,
                                                   cmd_start_idx < original_arg_count)) {
            return finalize_exit(cjsh_env::readonly_assignment_exit(cmd.args, cmd_start_idx));
        }
        if (cmd_start_idx >= original_arg_count) {
            apply_assignments_to_shell_env(env_assignments);
            const int empty_status = cmd.empty_command_status;
            if (!cmd.redirection_order.empty() || !cmd.process_substitutions.empty()) {
                const int status = run_with_command_redirections(
                    cmd, [empty_status] { return empty_status; }, "assignment", false);
                set_last_pipeline_statuses({status});
                return finalize_exit(status);
            }
            set_last_pipeline_statuses({empty_status});
            return finalize_exit(empty_status);
        }

        const bool has_temporary_env = strip_temporary_env_assignments(
            cmd, cmd_start_idx, original_arg_count, env_assignments);
        ShellScriptInterpreter* interpreter = shell ? shell->get_interpreter() : nullptr;
        const bool runs_function =
            interpreter && !cmd.args.empty() && interpreter->resolves_to_function(cmd.args[0]);
        const bool assignments_persist = has_temporary_env && !cmd.background && !runs_function &&
                                         builtin_retains_assignments(cmd.args);

        if (assignments_persist) {
            if (config::dialect_policy().variables.scope_prefix_attributes) {
                TemporaryEnvAssignmentScope bindings(shell.get(), env_assignments, true);
            } else {
                apply_assignments_to_shell_env(env_assignments);
            }
        }

        const auto path_override = cjsh_env::find_path_assignment_override(env_assignments);
        const bool builtin =
            !runs_function && is_builtin_or_special_command(cmd.args, path_override);
        if (builtin && !requires_fork(cmd)) {
            int exit_code = 0;
            if (assignments_persist) {
                exit_code = execute_builtin_or_special_command(cmd.args);
            } else {
                TemporaryEnvAssignmentScope temp_scope(shell.get(), env_assignments);
                temp_scope.runs_builtin(cmd.args);
                exit_code = execute_builtin_or_special_command(cmd.args);
            }
            set_last_pipeline_statuses({exit_code});
            return finalize_exit(exit_code);
        }

        if (runs_function) {
            auto invoke_function = [&] { return interpreter->invoke_function(cmd.args); };
            int function_exit = 0;
            if (requires_fork(cmd)) {
                bool action_invoked = false;
                TemporaryEnvAssignmentScope temp_scope(shell.get(), env_assignments);
                temp_scope.calls_function();
                function_exit = run_with_command_redirections(cmd, invoke_function, cmd.args[0],
                                                              false, &action_invoked);
            } else {
                TemporaryEnvAssignmentScope temp_scope(shell.get(), env_assignments);
                temp_scope.calls_function();
                function_exit = invoke_function();
            }
            set_last_pipeline_statuses({function_exit});
            return finalize_exit(function_exit);
        }

        if (builtin) {
            int builtin_exit = 0;
            if (assignments_persist) {
                builtin_exit = execute_builtin_with_redirections(cmd);
            } else {
                TemporaryEnvAssignmentScope temp_scope(shell.get(), env_assignments);
                temp_scope.runs_builtin(cmd.args);
                builtin_exit = execute_builtin_with_redirections(cmd);
            }
            set_last_pipeline_statuses({builtin_exit});
            return finalize_exit(builtin_exit);
        }

        if (!cmd.redirection_order.empty() && cmd.process_substitutions.empty() &&
            config::dialect_policy().execution.incremental_redirections) {
            // Keep the saved descriptors until the program finishes. The inner
            // launch owns the original assignment words and no redirections.
            const auto launch = [&] {
                Command program = commands.front();
                program.redirection_order.clear();
                program.negate_pipeline = false;
                program.traced = true;
                return execute_pipeline({std::move(program)});
            };
            const int status = run_with_command_redirections(cmd, launch, cmd.args.front(), false);
            set_last_single_pipeline_status(status);
            return finalize_exit(status);
        }

        ProcessSubstitutionResources proc_resources;
        try {
            proc_resources = setup_process_substitutions(cmd);
        } catch (const std::exception& e) {
            set_error(ErrorType::RUNTIME_ERROR, cmd.args.empty() ? "command" : cmd.args[0],
                      std::string(e.what()));
            set_last_pipeline_statuses({EX_OSERR});
            return finalize_exit(EX_OSERR);
        }

        std::string cached_exec_path;
        if (!cmd.args.empty()) {
            cached_exec_path =
                path_override.has_value()
                    ? cjsh_filesystem::find_executable_in_path_string(cmd.args[0], *path_override)
                    : cjsh_filesystem::resolve_executable_for_execution(cmd.args[0]);
        }

        if (auto handler_exit_code =
                run_command_not_found_handler(cmd.args, env_assignments, false, cached_exec_path)) {
            cleanup_process_substitutions(proc_resources, true);
            set_last_pipeline_statuses({*handler_exit_code});
            return finalize_exit(*handler_exit_code);
        }

        std::optional<PtyPair> output_pty;
        std::shared_ptr<OutputRelayState> output_relay;
        const bool wants_output_relay = shell_is_interactive && cmd.auto_background_on_stop_silent;
        const bool can_capture_output = wants_output_relay &&
                                        !command_has_stdout_redirection(cmd) &&
                                        !command_has_stderr_redirection(cmd);
        if (can_capture_output) {
            output_pty = create_output_pty(shell_terminal);
        }

        if (cmd.tail_exec && !pipeline_negated && !commands.back().background &&
            !cmd.auto_background_on_stop &&
            can_tail_exec_external(monitor_mode, cached_exec_path, env_assignments,
                                   output_pty.has_value(), !cmd.process_substitutions.empty())) {
            flush_standard_streams_before_fork();
            if (has_temporary_env) {
                cjsh_env::apply_env_assignments(env_assignments);
            }
            apply_child_redirections(cmd);
            reset_child_signals();
            exec_external_child(cmd.args, cached_exec_path.c_str());
        }

        auto launch_barrier =
            make_launch_barrier(monitor_mode && gives_terminal_to_jobs(), shell_terminal);

        pid_t pid = -1;
#if defined(__APPLE__) || defined(__linux__)
        if (!(cmd.pipeline_input && uses_multiple_redirections()) && !monitor_mode &&
            !shell_is_interactive && !commands.back().background && !has_temporary_env &&
            !cmd.command_trace && cmd.process_substitutions.empty() && !output_pty.has_value() &&
            !cached_exec_path.empty() && !SignalHandler::in_substitution()) {
            pid = exec_internal::spawn_external_command_with_actions(cmd.args, cached_exec_path, -1,
                                                                     -1, cmd.redirection_order);
        }
#endif
        if (pid < 0) {
            pid = fork_command_child(commands.back().background);
        }

        if (pid == -1) {
            cleanup_process_substitutions(proc_resources, true);
            set_error(ErrorType::RUNTIME_ERROR, cmd.args.empty() ? "unknown" : cmd.args[0],
                      "failed to fork process: " + std::string(strerror(errno)));
            close_output_pty(output_pty);
            cjsh_filesystem::safe_close(launch_barrier[0]);
            cjsh_filesystem::safe_close(launch_barrier[1]);
            set_last_pipeline_statuses({EX_OSERR});
            return finalize_exit(EX_OSERR);
        }

        if (pid == 0) {
            const std::string command_name = cmd.args.empty() ? "command" : cmd.args[0];

            if (has_temporary_env) {
                cjsh_env::apply_env_assignments(env_assignments);
            }
            prepare_single_command_child(monitor_mode, launch_barrier, output_pty, command_name);

            apply_child_redirections(cmd);
            proc_resources.pass_argument_descriptors();

            if (path_override.has_value() && cached_exec_path.empty()) {
                report_exec_failure(cmd.args, ENOENT, path_override);
            }
            const char* exec_override =
                cached_exec_path.empty() ? nullptr : cached_exec_path.c_str();
            exec_external_child(cmd.args, exec_override);
        }

        cjsh_filesystem::safe_close(launch_barrier[0]);
        if (cmd.rollback_named_fds) {
            cmd.rollback_named_fds();  // the descriptors belong to the child
        }
        proc_resources.close_descriptors();

        if (!monitor_mode) {
            ForegroundWait foreground_wait;
            cjsh_filesystem::safe_close(launch_barrier[1]);
            // non-monitor foreground children still need to participate in
            // signal cleanup, without signaling the caller's process group.
            // negative keys keep this private record out of background job numbering.
            const int foreground_job_id = -pid;
            auto fg_job =
                make_single_process_job(pid, cmd.args[0], false, cmd.auto_background_on_stop,
                                        cmd.auto_background_on_stop_silent, false);
            {
                std::lock_guard<std::mutex> lock(jobs_mutex);
                jobs.emplace(foreground_job_id, fg_job);
            }
            const auto process_wait_signals = [&] {
                if (shell) {
                    (void)shell->process_pending_signals(false);
                } else if (auto* signal_handler = SignalHandler::instance()) {
                    (void)signal_handler->process_pending_signals(this, false);
                }
            };
            process_wait_signals();
            const auto interrupted_exit = [&] {
                cleanup_process_substitutions(proc_resources, false);
                const int code = SignalHandler::termination_signal() != 0
                                     ? 128 + SignalHandler::termination_signal()
                                     : 0;
                set_last_pipeline_statuses({code});
                return finalize_exit(code);
            };
            if (cjsh_env::exit_requested()) {
                return interrupted_exit();
            }
            int status = 0;
            const int wait_options = cmd.auto_background_on_stop ? WUNTRACED : 0;
            pid_t wpid = 0;
            const auto check_reaped = [&]() -> bool {
                std::lock_guard<std::mutex> lock(jobs_mutex);
                if (!fg_job->completed()) {
                    return false;
                }
                status = fg_job->last_status;
                wpid = pid;
                return true;
            };
            if (!check_reaped()) {
                wpid = SignalHandler::wait_for_foreground_child(pid, &status, wait_options);
                while (wpid == -1 && errno == EINTR) {
                    process_wait_signals();
                    if (cjsh_env::exit_requested()) {
                        return interrupted_exit();
                    }
                    if (check_reaped()) {
                        break;
                    }
                    wpid = SignalHandler::wait_for_foreground_child(pid, &status, wait_options);
                }
                if (wpid == -1 && errno == ECHILD) {
                    (void)check_reaped();
                }
            }
            remove_job(foreground_job_id);
            const bool child_stopped = wpid > 0 && WIFSTOPPED(status);
            if (wpid > 0 && !child_stopped) {
                ForegroundWait::child_finished(status);
            }

            if (child_stopped && cmd.auto_background_on_stop && WSTOPSIG(status) == SIGTSTP) {
                (void)kill(pid, SIGCONT);

                auto job =
                    make_single_process_job(pid, cmd.args[0], true, cmd.auto_background_on_stop,
                                            cmd.auto_background_on_stop_silent, false);
                int job_id = add_job(job);

                std::string full_command = job_display_text(cmd);
                (void)JobManager::instance().add_job(job, full_command);
                JobManager::instance().set_last_background_pid(pid);

                std::cerr << "[" << job_id << "] " << pid << " " << full_command << '\n';

                cleanup_process_substitutions(proc_resources, false);
                set_last_pipeline_statuses({0});
                return finalize_exit(0);
            }

            int exit_code = (wpid == -1) ? EX_OSERR : extract_exit_code(status);
            if (wpid == -1) {
                set_error(ErrorType::RUNTIME_ERROR, "waitpid",
                          "failed to wait for child process: " + std::string(strerror(errno)));
            } else {
                set_error_from_wait_status(cmd.args[0], status);
            }
            cleanup_process_substitutions(proc_resources, false);
            set_last_pipeline_statuses({exit_code});
            return finalize_exit(exit_code);
        }

        if (exec_utils::set_process_group(pid, pid) < 0) {
            warn_parent_setpgid_failure();
        }
        auto job = make_single_process_job(pid, cmd.args[0], false, cmd.auto_background_on_stop,
                                           cmd.auto_background_on_stop_silent, true);
        job->launch_barrier_fd = launch_barrier[1];
        attach_output_relay_to_job(*job, output_pty, output_relay);

        int job_id = add_job(job);
        std::string full_command = job_display_text(cmd);
        int managed_job_id = JobManager::instance().add_job(job, full_command);
        job->defer_stop_notification = cmd.auto_background_on_stop;
        put_job_in_foreground(job_id);

        const bool has_file_output =
            std::any_of(cmd.redirection_order.begin(), cmd.redirection_order.end(),
                        [](const CommandRedirection& redirection) {
                            return redirection.type == CommandRedirectionType::Output ||
                                   redirection.type == CommandRedirectionType::ForceOutput ||
                                   redirection.type == CommandRedirectionType::ForceAppend ||
                                   redirection.type == CommandRedirectionType::Append ||
                                   redirection.type == CommandRedirectionType::StderrOutput;
                        });
        if (has_file_output && cjsh_env::shell_variable_is_set("CJSH_FORCE_SYNC")) {
            sync();
        }

        int raw_exit = last_exit_code;
        cleanup_process_substitutions(proc_resources, false);
        {
            std::lock_guard<std::mutex> lock(jobs_mutex);
            auto it = jobs.find(job_id);
            if (it != jobs.end()) {
                set_last_pipeline_statuses(it->second->pipeline_statuses);
                if (it->second->completed()) {
                    JobManager::instance().remove_job(managed_job_id);
                    (void)jobs.erase(it);
                }
            } else {
                set_last_pipeline_statuses({raw_exit});
            }
        }
        return finalize_exit(raw_exit);
    }
    std::vector<pid_t> pids;
    std::vector<pid_t> stage_pids(commands.size(), -1);
    std::vector<int> stage_statuses(commands.size(), 0);
    pid_t pgid = 0;

    // Each child closes the inherited endpoints after it connects its standard descriptors.
    std::vector<std::array<int, 2>> pipes(commands.size() - 1, {-1, -1});
    std::vector<ProcessSubstitutionResources> stage_substitutions;
    auto cleanup_stage_substitutions = [&](bool terminate_children) {
        for (auto& substitutions : stage_substitutions) {
            cleanup_process_substitutions(substitutions, terminate_children);
        }
    };

    std::optional<PtyPair> output_pty;
    std::shared_ptr<OutputRelayState> output_relay;
    const bool wants_output_relay =
        shell_is_interactive && commands.back().auto_background_on_stop_silent;
    if (wants_output_relay) {
        bool can_capture_output = !command_has_stdout_redirection(commands.back());
        if (!can_capture_output) {
            for (const auto& cmd : commands) {
                if (!command_has_stderr_redirection(cmd)) {
                    can_capture_output = true;
                    break;
                }
            }
        }
        if (can_capture_output) {
            output_pty = create_output_pty(shell_terminal);
        }
    }

    auto launch_barrier = make_launch_barrier(
        monitor_mode && !commands.back().background && gives_terminal_to_jobs(), shell_terminal);
    const PipelineDescriptors pipeline_descriptors{pipes, launch_barrier, output_pty};
    const bool is_interactive =
        shell_is_interactive || config::interactive_mode || config::force_interactive;
    const bool direct_nonmonitor_pipeline =
        !monitor_mode && !is_interactive && !commands.back().background &&
        !commands.back().auto_background_on_stop && !output_pty.has_value();

    const auto fail_pipeline = [&](int status) {
        pipeline_descriptors.close_pipes();
        close_output_pty(output_pty);
        cjsh_filesystem::safe_close(launch_barrier[0]);
        cjsh_filesystem::safe_close(launch_barrier[1]);
        for (pid_t child : pids) {
            (void)kill(child, SIGTERM);
        }
        cleanup_stage_substitutions(true);
        set_last_pipeline_statuses({status});
        return finalize_exit(status);
    };

    const bool run_lastpipe_in_shell = direct_nonmonitor_pipeline && !shell_is_interactive &&
                                       commands.size() >= 2 && !commands.back().background &&
                                       !output_pty.has_value() && shell != nullptr &&
                                       shell->get_shell_option(ShellOption::Lastpipe);
    int lastpipe_stdin_fd = -1;
    std::optional<Command> lastpipe_command;

    try {
        stage_substitutions.reserve(commands.size());
        for (size_t i = 0; i < commands.size(); i++) {
            if (const size_t failed = pipeline_descriptors.prepare_stage(i)) {
                if (const auto* message = config::dialect_policy().errors.fatal_pipe_error) {
                    print_error({ErrorType::RUNTIME_ERROR, "", message, {}});
                    return fail_pipeline(cjsh_env::script_error_exit(2));
                }
                set_error(ErrorType::RUNTIME_ERROR, "",
                          "failed to create pipe " + std::to_string(failed) +
                              " for pipeline: " + std::string(strerror(errno)));
                return fail_pipeline(EX_OSERR);
            }
            Command cmd = commands[i];
            ActiveLineScope stage_line(cmd.source_line > 0 ? cmd.source_line
                                                           : ActiveLineScope::current_line());
            ProcessSubstitutionResources* substitutions = nullptr;
            if (!cmd.process_substitutions.empty()) {
                stage_substitutions.push_back(
                    setup_process_substitutions(cmd, &pipeline_descriptors));
                substitutions = &stage_substitutions.back();
                cmd.process_substitutions.clear();
            }

            if (run_lastpipe_in_shell && i + 1 == commands.size()) {
                if (substitutions != nullptr) {
                    substitutions->pass_argument_descriptors();
                }
                lastpipe_stdin_fd = std::exchange(pipes[i - 1][0], -1);
                lastpipe_command = std::move(cmd);
                break;
            }

            if (direct_nonmonitor_pipeline && !run_lastpipe_in_shell && i == 0 &&
                commands.size() >= 2 && !cmd.prepare_in_child && !cmd.tree_action &&
                cmd.redirection_order.empty() && substitutions == nullptr &&
                cmd.assignment_word_count == 0 && !SignalHandler::in_substitution()) {
                const auto payload = inline_pipeline_output(cmd.args);
                if (payload && try_write_inline_pipe_stage(pipes[0][1], *payload)) {
                    cjsh_filesystem::safe_close(std::exchange(pipes[0][1], -1));
                    stage_statuses[0] = 0;
                    continue;
                }
            }

            pid_t pid = -1;
#if defined(__APPLE__) || defined(__linux__)
            if (!monitor_mode && !shell_is_interactive && !commands.back().background &&
                !output_pty.has_value() && !cmd.login_name && !cmd.prepare_in_child &&
                !cmd.tree_action && !cmd.args.empty() && cmd.assignment_word_count == 0 &&
                substitutions == nullptr && !SignalHandler::in_substitution()) {
                ShellScriptInterpreter* interpreter = shell ? shell->get_interpreter() : nullptr;
                const bool is_function =
                    interpreter != nullptr && interpreter->resolves_to_function(cmd.args[0]);
                if (!is_function && !is_builtin_or_special_command(cmd.args)) {
                    // Bash pipeline children leave the parent's command table unchanged.
                    const auto path =
                        config::dialect_policy().variables.readonly_pipeline_lookup
                            ? cjsh_filesystem::resolve_executable_readonly(cmd.args[0])
                            : cjsh_filesystem::resolve_executable_for_execution(cmd.args[0]);
                    if (!path.empty()) {
                        const int stage_stdin = (i > 0) ? pipes[i - 1][0] : -1;
                        const int stage_stdout = (i + 1 < commands.size()) ? pipes[i][1] : -1;
                        pid = exec_internal::spawn_external_command_with_actions(
                            cmd.args, path, stage_stdin, stage_stdout, cmd.redirection_order,
                            &pipes);
                    }
                }
            }
#endif
            if (pid < 0) {
                pid = fork_command_child(commands.back().background);
            }

            if (pid == -1) {
                std::string cmd_name = cmd.args.empty() ? "unknown" : cmd.args[0];
                set_error(ErrorType::RUNTIME_ERROR, cmd_name,
                          "failed to create process (command " + std::to_string(i + 1) +
                              " in pipeline): " + std::string(strerror(errno)));
                return fail_pipeline(EX_OSERR);
            }

            if (pid == 0) {
                const std::string command_name = cmd.args.empty() ? "exec" : cmd.args[0];
                const auto child_error = [&](ErrorType type, const std::string& message) {
                    child_exit_with_error(type, command_name, message);
                };

                if (monitor_mode && i == 0) {
                    pgid = getpid();
                }

                if (monitor_mode && exec_utils::set_process_group(0, pgid) < 0) {
                    const int saved_errno = errno;
                    child_error(ErrorType::RUNTIME_ERROR, "failed to set process group in child: " +
                                                              std::string(strerror(saved_errno)));
                }

                wait_for_launch_and_reset_signals(launch_barrier);
                if (!monitor_mode && commands.back().background) {
                    ignore_interrupts_in_async_list();
                    if (config::dialect_policy().execution.detach_async_input) {
                        exec_utils::disconnect_terminal_input();
                    } else if (i == 0 && (config::is_posix_mode() ||
                                          job_utils::command_consumes_terminal_stdin(cmd))) {
                        // POSIX assigns null input before redirections, so <&0 reads it too.
                        int null_fd = open("/dev/null", O_RDONLY);
                        if (null_fd >= 0) {
                            (void)dup2(null_fd, STDIN_FILENO);
                            (void)close(null_fd);
                        }
                    }
                }
                const auto connect = [&](Command& expanded) {
                    // Pipe substitutions start after the stage has expanded its redirections.
                    // Keep the original stream for each substitution in the argument list.
                    std::optional<int> input;
                    std::optional<int> output;
                    for (auto& part : expanded.process_substitutions) {
                        const bool reader = part.spelling.front() == '<';
                        if (reader ? i == 0 : i + 1 == commands.size()) {
                            continue;
                        }
                        auto& saved = reader ? input : output;
                        if (!saved) {
                            saved = save_fd_high(reader ? STDIN_FILENO : STDOUT_FILENO);
                            if (*saved < 0 && errno != EBADF) {
                                child_error(ErrorType::RUNTIME_ERROR,
                                            "cannot save the pipeline stream");
                            }
                        }
                        part.caller_stream = saved;
                    }
                    if (i > 0 && dup2(pipes[i - 1][0], STDIN_FILENO) == -1) {
                        const int saved_errno = errno;
                        child_error(
                            ErrorType::RUNTIME_ERROR,
                            std::string("dup2 pipe input failed: ") + strerror(saved_errno));
                    }

                    if (i + 1 < commands.size() && dup2(pipes[i][1], STDOUT_FILENO) == -1) {
                        const int saved_errno = errno;
                        child_error(
                            ErrorType::RUNTIME_ERROR,
                            std::string("dup2 pipe output failed: ") + strerror(saved_errno));
                    }

                    pipeline_descriptors.close_pipes();
                    if (substitutions != nullptr) {
                        substitutions->pass_argument_descriptors();
                    }
                };
                if (!cmd.prepare_in_child) {
                    connect(cmd);
                }

                try {
                    if (cmd.prepare_in_child || cmd.tree_action) {
                        SignalHandler::enter_subshell();
                        trap_manager_enter_subshell(TrapSubshell::Pipeline);
                    }
                    if (cmd.prepare_in_child) {
                        Command expanded;
                        expanded.source_line = cmd.source_line;
                        const int status = cmd.prepare_in_child(expanded, connect);
                        if (status != 0) {
                            finish_shell_child(status);
                        }
                        cmd = std::move(expanded);
                        shell->inherit_job_process_group();
                    }

                    // A stage with process substitutions can run in a nested executor.
                    // Its original pipe ends still participate in multiple redirections.
                    cmd.pipeline_input = cmd.pipeline_input || i > 0;
                    cmd.pipeline_output = cmd.pipeline_output || i + 1 < commands.size();
                    if ((output_pty.has_value() && i == commands.size() - 1 &&
                         !command_has_stdout_redirection(cmd)) &&
                        (dup2(output_pty->slave_fd, STDOUT_FILENO) == -1)) {
                        const int saved_errno = errno;
                        child_error(ErrorType::RUNTIME_ERROR,
                                    std::string("dup2 output relay stdout failed: ") +
                                        strerror(saved_errno));
                    }

                    if ((output_pty.has_value() && !command_has_stderr_redirection(cmd)) &&
                        (dup2(output_pty->slave_fd, STDERR_FILENO) == -1)) {
                        const int saved_errno = errno;
                        child_error(ErrorType::RUNTIME_ERROR,
                                    std::string("dup2 output relay stderr failed: ") +
                                        strerror(saved_errno));
                    }

                    close_output_pty(output_pty);

                    if (!cmd.process_substitutions.empty()) {
                        // Keep a shell process to remove the FIFOs after the stage exits.
                        cmd.subshell_job = true;
                        const int result = execute_pipeline({std::move(cmd)});
                        print_error_if_needed(result);
                        finish_shell_child(result);
                    }
                    std::vector<std::pair<std::string, std::string>> env_assignments;
                    const size_t prefix = cmd.collect_env_assignments(env_assignments);
                    const bool has_temporary_env = strip_temporary_env_assignments(
                        cmd, prefix, cmd.args.size(), env_assignments);
                    if (!cmd.tree_action && !has_temporary_env && prefix == cmd.args.size()) {
                        // The words expand to nothing. The redirections still apply.
                        cmd.args.clear();
                        cmd.tree_action = [status = cmd.empty_command_status](Command&) {
                            return status;
                        };
                    }
                    if (!cjsh_env::remove_readonly_assignments(env_assignments, true)) {
                        _exit(1);
                    }
                    ShellScriptInterpreter* interpreter =
                        shell ? shell->get_interpreter() : nullptr;
                    std::optional<TemporaryEnvAssignmentScope> bindings;
                    if (has_temporary_env) {
                        // A child that runs shell code must also see the prefix in its shell
                        // variables.
                        const bool runs_function =
                            interpreter && interpreter->resolves_to_function(cmd.args.front());
                        bindings.emplace(shell.get(), env_assignments,
                                         !runs_function && builtin_retains_assignments(cmd.args));
                        if (runs_function) {
                            bindings->calls_function();
                        } else {
                            bindings->runs_builtin(cmd.args);
                        }
                    }
                    // POSIX: the redirections of trap end with the command. The EXIT trap action
                    // then writes to the descriptors of the subshell, as in yash. trap
                    // starts no command, so the copies cannot keep a pipe of a caller open.
                    if (config::is_posix_mode() && !cmd.tree_action &&
                        !cmd.redirection_order.empty()) {
                        const size_t name = command_name_index(cmd.args);
                        if (name < cmd.args.size() && builtin_has_flag(cmd.args[name], kFlagTrap) &&
                            (name > 0 ||
                             !(interpreter && interpreter->resolves_to_function(cmd.args[name])))) {
                            SignalHandler::enter_subshell();
                            trap_manager_enter_subshell(TrapSubshell::Pipeline);
                            finish_shell_child(execute_builtin_with_redirections(std::move(cmd)));
                        }
                    }
                    const auto run_stage = [&]() -> int {
                        if (cmd.tree_action) {
                            if (cmd.subshell_stage && interpreter) {
                                interpreter->run_next_subshell_in_place();
                            }
                            return cmd.tree_action(cmd);
                        }
                        if (interpreter && interpreter->resolves_to_function(cmd.args[0])) {
                            SignalHandler::enter_subshell();
                            trap_manager_enter_subshell(TrapSubshell::Pipeline);
                            return interpreter->invoke_function(cmd.args);
                        }
                        const auto path_override =
                            has_temporary_env
                                ? cjsh_env::find_path_assignment_override(env_assignments)
                                : std::nullopt;
                        const auto plan =
                            resolve_command_exec_plan(cmd.args, std::nullopt, false, path_override);
                        if (plan.is_builtin) {
                            SignalHandler::enter_subshell();
                            trap_manager_enter_subshell(TrapSubshell::Pipeline);
                        } else if (path_override.has_value() && plan.cached_exec_path.empty()) {
                            report_exec_failure(cmd.args, ENOENT, path_override);
                        }
                        exec_builtin_or_external_child(cmd.args, plan.is_builtin,
                                                       plan.cached_exec_path);
                    };
                    // Simple commands can save the pipe descriptors as each redirect succeeds.
                    if (cmd.simple_command && !cmd.redirection_order.empty() &&
                        config::dialect_policy().execution.incremental_redirections) {
                        finish_shell_child(
                            run_with_command_redirections(cmd, run_stage, command_name, false));
                    }
                    apply_child_redirections(cmd);
                    finish_shell_child(run_stage());
                } catch (...) {
                    finish_failed_child();
                }
            }

            if (pgid == 0) {
                pgid = pid;
            }

            if (monitor_mode && exec_utils::set_process_group(pid, pgid) < 0) {
                if (errno != EACCES && errno != EPERM) {
                    set_error(ErrorType::RUNTIME_ERROR, "setpgid",
                              "failed to set process group ID in pipeline parent: " +
                                  std::string(strerror(errno)));
                }
            }

            pids.push_back(pid);
            stage_pids[i] = pid;
            if (substitutions != nullptr) {
                substitutions->close_descriptors();
            }
        }

        pipeline_descriptors.close_pipes();
        pipes.clear();
        cjsh_filesystem::safe_close(std::exchange(launch_barrier[0], -1));

        if (output_pty.has_value()) {
            cjsh_filesystem::safe_close(std::exchange(output_pty->slave_fd, -1));
            output_relay = start_output_relay(std::exchange(output_pty->master_fd, -1),
                                              !commands.back().background);
        }

    } catch (const std::exception& e) {
        cjsh_filesystem::safe_close(std::exchange(lastpipe_stdin_fd, -1));
        set_error(ErrorType::RUNTIME_ERROR, "pipeline",
                  "Error executing pipeline: " + std::string(e.what()));
        print_last_error();
        return fail_pipeline(1);
    }

    if (direct_nonmonitor_pipeline) {
        cjsh_filesystem::safe_close(std::exchange(launch_barrier[1], -1));
        const std::string job_name =
            commands[0].args.empty() ? commands[0].original_text : commands[0].args.front();
        // Register the job before the last stage runs in this process. A wait in that
        // stage can reap these children, and the job then keeps their statuses.
        const int foreground_job_id = pids.empty() ? 0 : -pids.back();
        std::shared_ptr<Job> fg_job;
        if (!pids.empty()) {
            fg_job = std::make_shared<Job>(0, pgid, pids, job_name, false, false);
            std::lock_guard<std::mutex> lock(jobs_mutex);
            jobs.emplace(foreground_job_id, fg_job);
        }
        if (lastpipe_command.has_value()) {
            const int saved_stdin = save_fd_high(STDIN_FILENO);
            const auto restore_stdin = [&] {
                cjsh_filesystem::safe_close(std::exchange(lastpipe_stdin_fd, -1));
                if (saved_stdin >= 0) {
                    (void)dup2(saved_stdin, STDIN_FILENO);
                    cjsh_filesystem::safe_close(saved_stdin);
                } else {
                    (void)close(STDIN_FILENO);
                }
            };
            const auto connect = [&](Command& expanded) {
                for (auto& part : expanded.process_substitutions) {
                    if (part.spelling.front() == '<') {
                        part.caller_stream = saved_stdin;
                    }
                }
                if (lastpipe_stdin_fd >= 0) {
                    (void)dup2(lastpipe_stdin_fd, STDIN_FILENO);
                    cjsh_filesystem::safe_close(std::exchange(lastpipe_stdin_fd, -1));
                }
            };
            int last_status = 0;
            try {
                Command stage = std::move(*lastpipe_command);
                lastpipe_command.reset();
                bool ready = true;
                if (stage.prepare_in_child) {
                    Command expanded;
                    expanded.source_line = stage.source_line;
                    const int prep_status = stage.prepare_in_child(expanded, connect);
                    if (prep_status != 0) {
                        last_status = prep_status;
                        ready = false;
                    } else {
                        stage = std::move(expanded);
                    }
                } else {
                    connect(stage);
                }
                if (ready) {
                    stage.negate_pipeline = false;
                    stage.pipeline_input = true;
                    const auto last_argument = stage.tree_action || stage.args.empty()
                                                   ? std::nullopt
                                                   : std::optional<std::string>(stage.args.back());
                    last_status = execute_pipeline({std::move(stage)});
                    if (last_argument) {
                        cjsh_env::set_underscore_variable(*last_argument);
                    }
                }
            } catch (...) {
                restore_stdin();
                if (fg_job) {
                    remove_job(foreground_job_id);
                }
                throw;
            }
            restore_stdin();
            stage_statuses.back() = last_status;
        }
        last_foreground_sigint = false;
        int last_stage_wait_status = 0;
        bool has_last_stage_wait_status = false;

        if (!pids.empty()) {
            ForegroundWait foreground_wait;
            const auto process_wait_signals = [&] {
                if (shell) {
                    (void)shell->process_pending_signals(false);
                } else if (auto* signal_handler = SignalHandler::instance()) {
                    (void)signal_handler->process_pending_signals(this, false);
                }
            };
            const auto interrupted_exit = [&] {
                cleanup_stage_substitutions(false);
                const int code = SignalHandler::termination_signal() != 0
                                     ? 128 + SignalHandler::termination_signal()
                                     : 0;
                set_last_pipeline_statuses({code});
                return finalize_exit(code);
            };
            process_wait_signals();
            if (cjsh_env::exit_requested()) {
                return interrupted_exit();
            }

            size_t pid_idx = 0;
            for (size_t idx = 0; idx < stage_pids.size(); ++idx) {
                const pid_t child_pid = stage_pids[idx];
                if (child_pid <= 0) {
                    continue;
                }
                const size_t current_pid_idx = pid_idx++;
                const auto check_reaped_stage = [&]() -> bool {
                    std::lock_guard<std::mutex> lock(jobs_mutex);
                    if (fg_job->remaining_pids.count(child_pid) != 0) {
                        return false;
                    }
                    stage_statuses[idx] = fg_job->pipeline_statuses[current_pid_idx];
                    if (idx + 1 == stage_pids.size()) {
                        last_stage_wait_status = fg_job->last_status;
                        has_last_stage_wait_status = true;
                    }
                    return true;
                };
                if (check_reaped_stage()) {
                    continue;
                }
                int status = 0;
                bool reaped_by_trap = false;
                pid_t wpid = SignalHandler::wait_for_foreground_child(child_pid, &status, 0);
                while (wpid == -1 && errno == EINTR) {
                    process_wait_signals();
                    if (cjsh_env::exit_requested()) {
                        return interrupted_exit();
                    }
                    if (check_reaped_stage()) {
                        reaped_by_trap = true;
                        break;
                    }
                    wpid = SignalHandler::wait_for_foreground_child(child_pid, &status, 0);
                }
                if (reaped_by_trap) {
                    continue;
                }
                if (wpid == child_pid) {
                    {
                        std::lock_guard<std::mutex> lock(jobs_mutex);
                        (void)fg_job->remaining_pids.erase(child_pid);
                    }
                    if (WIFSIGNALED(status) && WTERMSIG(status) == SIGINT) {
                        SignalHandler::note_startup_interrupt();
                    }
                    stage_statuses[idx] = extract_exit_code(status);
                    if (idx + 1 < stage_pids.size() && WIFSIGNALED(status)) {
                        (void)JobManager::report_signal(status);
                    }
                    if (idx + 1 == stage_pids.size()) {
                        last_stage_wait_status = status;
                        has_last_stage_wait_status = true;
                    }
                } else if (errno == ECHILD && check_reaped_stage()) {
                    continue;
                } else {
                    if (errno != ECHILD) {
                        set_error(
                            ErrorType::RUNTIME_ERROR, "waitpid",
                            "failed to wait for child process: " + std::string(strerror(errno)));
                    }
                    stage_statuses[idx] = EX_OSERR;
                }
            }
            remove_job(foreground_job_id);
            if (has_last_stage_wait_status) {
                ForegroundWait::child_finished(last_stage_wait_status);
                last_foreground_sigint = WIFSIGNALED(last_stage_wait_status) &&
                                         WTERMSIG(last_stage_wait_status) == SIGINT;
                const Command& last = commands.back();
                set_error_from_wait_status(
                    last.args.empty() ? last.original_text : last.args.front(),
                    last_stage_wait_status);
            }
        }

        cleanup_stage_substitutions(false);
        set_last_pipeline_statuses(stage_statuses);
        int raw_exit = stage_statuses.back();
        raw_exit = apply_pipefail(raw_exit, stage_statuses);
        return finalize_exit(raw_exit);
    }

    if (commands.back().disowned) {
        auto& manager = JobManager::instance();
        manager.set_last_background_pid(pids.empty() ? -1 : pids.back());
        manager.disown_processes(pids);
        return finalize_exit(0);
    }

    const std::string job_name =
        commands[0].args.empty() ? commands[0].original_text : commands[0].args.front();
    auto job =
        std::make_shared<Job>(0, pgid, pids, job_name + (commands.size() > 1 ? " | ..." : ""),
                              commands.back().background, monitor_mode);
    job->pipefail = shell && shell->get_shell_option(ShellOption::Pipefail);
    job->suppress_notifications =
        g_command_not_found_handler_depth.load(std::memory_order_relaxed) > 0;
    job->auto_background_on_stop = commands.back().auto_background_on_stop;
    job->auto_background_on_stop_silent = commands.back().auto_background_on_stop_silent;
    job->output_relay = output_relay;
    job->launch_barrier_fd = launch_barrier[1];

    int job_id = add_job(job);

    std::string pipeline_command;
    for (size_t i = 0; i < commands.size(); ++i) {
        if (i > 0) {
            pipeline_command += " | ";
            job->stage_offsets.push_back(pipeline_command.size());
        }
        pipeline_command += job_display_text(commands[i]);
    }
    int new_job_id = JobManager::instance().add_job(job, pipeline_command);
    job->defer_stop_notification = commands.back().auto_background_on_stop;

    if (job->background) {
        JobManager::instance().set_last_background_pid(pids.empty() ? -1 : pids.back());
    }

    int raw_exit = last_exit_code;

    if (job->background) {
        put_job_in_background(job_id);
        if (!job->suppress_notifications && prints_job_notices()) {
            if (const auto* jobs = config::active_profile().jobs) {
                if (jobs->started) {
                    jobs->started(*job);
                }
            } else if (config::dialect_policy().execution.posix_job_notices) {
                // POSIX: the format is "[%d] %d\n". Like Bash, the process ID is the value of $!.
                std::cerr << "[" << new_job_id << "] " << (pids.empty() ? pgid : pids.back())
                          << '\n';
            } else {
                std::cerr << "[" << new_job_id << "] " << pgid << " " << job->command_name << '\n';
            }
        }
        raw_exit = 0;
    } else {
        put_job_in_foreground(job_id);
        // Only a foreground pipeline ends its process substitutions here. A background pipeline
        // keeps them, as bash does, and their FIFO directory stays until the children exit.
        for (auto& substitutions : stage_substitutions) {
            cleanup_process_substitutions(substitutions, false);
        }

        std::lock_guard<std::mutex> lock(jobs_mutex);
        auto it = jobs.find(job_id);
        if (it != jobs.end()) {
            if (it->second->completed()) {
                JobManager::instance().remove_job(new_job_id);
                raw_exit = extract_exit_code(it->second->last_status);
                set_last_pipeline_statuses(it->second->pipeline_statuses);
                raw_exit = apply_pipefail(raw_exit, it->second->pipeline_statuses);
                (void)jobs.erase(it);
            } else {
                raw_exit = last_exit_code;
            }
        } else {
            set_last_pipeline_statuses({raw_exit});
        }
    }

    return finalize_exit(raw_exit);
}
