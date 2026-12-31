/*
  exec_spawn.cpp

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

#include "exec.h"

#include <fcntl.h>
#include <paths.h>
#include <signal.h>
#include <spawn.h>
#if defined(__APPLE__)
#include <sys/spawn.h>  // POSIX_SPAWN_* flags on macOS
#endif
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "cjsh_filesystem.h"
#include "dialect_redirections.h"
#include "error_out.h"
#include "exec_internal.h"
#include "interpreter.h"
#include "job_control.h"
#include "parser.h"
#include "read_command.h"
#include "script_dispatch.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"
#include "signal_handler.h"
#include "suggestion_utils.h"

#if !defined(__GLIBC__) || !defined(_GNU_SOURCE)
extern "C" char** environ;
#endif

using cjsh_env::TemporaryEnvAssignmentScope;
using exec_internal::g_command_not_found_handler_depth;

namespace {

bool open_pipeline_pipe(std::array<int, 2>& ends) {
    if (pipe(ends.data()) == -1) {
        return false;
    }
    // Closing the original pipe ends must leave the stage's standard descriptors intact.
    // Mark pipe ends close-on-exec so posix_spawn stages inherit only dup2 targets.
    for (int& fd : ends) {
        if (fd <= STDERR_FILENO) {
            const int moved = cjsh_filesystem::dup_cloexec(fd, STDERR_FILENO + 1);
            if (moved == -1) {
                return false;
            }
            cjsh_filesystem::safe_close(std::exchange(fd, moved));
        } else if (cjsh_filesystem::set_close_on_exec(fd).is_error()) {
            return false;
        }
    }
    return true;
}

bool special_handlers_enabled() {
    return !config::minimal_mode && !config::secure_mode && !config::is_posix_mode();
}

std::vector<std::string> build_command_not_found_suggestions(const std::string& command_name) {
    return suggestion_utils::generate_command_suggestions_if_enabled(command_name);
}

bool handler_defers_to_default_command_not_found_output(
    const std::optional<int>& handler_exit_code) {
    return handler_exit_code.has_value() &&
           handler_exit_code.value() == ShellScriptInterpreter::exit_command_not_found;
}

// native command-not-found hooks may themselves launch missing commands. guard
// recursive invocation and retain depth for suppressing helper-job notifications.
std::optional<int> maybe_invoke_command_not_found_handler(const std::vector<std::string>& args) {
    if (!special_handlers_enabled() || args.empty() || !shell) {
        return std::nullopt;
    }

    ShellScriptInterpreter* interpreter = shell->get_interpreter();
    if (interpreter == nullptr || !interpreter->has_function("command_not_found_handler")) {
        return std::nullopt;
    }

    static thread_local bool handler_active = false;
    if (handler_active) {
        return std::nullopt;
    }

    std::vector<std::string> handler_args;
    handler_args.reserve(args.size() + 1);
    (void)handler_args.emplace_back("command_not_found_handler");
    (void)handler_args.insert(handler_args.end(), args.begin(), args.end());

    handler_active = true;
    (void)g_command_not_found_handler_depth.fetch_add(1, std::memory_order_relaxed);
    int handler_exit_code = ShellScriptInterpreter::exit_command_not_found;
    try {
        handler_exit_code = interpreter->invoke_function(handler_args);
    } catch (...) {
        (void)g_command_not_found_handler_depth.fetch_sub(1, std::memory_order_relaxed);
        handler_active = false;
        return std::nullopt;
    }

    (void)g_command_not_found_handler_depth.fetch_sub(1, std::memory_order_relaxed);
    handler_active = false;
    return handler_exit_code;
}

bool should_try_command_not_found_handler(const std::vector<std::string>& args, bool is_builtin,
                                          const std::string& cached_exec_path) {
    if (!special_handlers_enabled() || args.empty() || is_builtin || !cached_exec_path.empty()) {
        return false;
    }

    return args[0].find('/') == std::string::npos;
}

// True when a directory of PATH holds NAME as a file that is not a directory. Without PATH,
// execvp searches the default path.
bool path_holds_file(const std::string& name) {
    const char* path = getenv("PATH");
    std::string_view rest = path != nullptr ? path : _PATH_DEFPATH;
    for (;;) {
        const size_t colon = rest.find(':');
        const std::string_view directory = rest.substr(0, colon);
        const std::string candidate =
            directory.empty() ? name : std::string(directory).append("/").append(name);
        struct stat info{};
        if (stat(candidate.c_str(), &info) == 0 && !S_ISDIR(info.st_mode)) {
            return true;
        }
        if (colon == std::string_view::npos) {
            return false;
        }
        rest.remove_prefix(colon + 1);
    }
}

bool descriptor_available(int fd) {
    const int flags = fcntl(fd, F_GETFD);
    return flags >= 0 && !cjsh_filesystem::PrivateFd::contains(fd);
}

}  // namespace

namespace exec_internal {

size_t PipelineDescriptors::prepare_stage(size_t stage) const {
    const bool incremental = config::dialect_policy().execution.incremental_pipes;
    if (!incremental && stage > 0) {
        return 0;
    }
    if (stage > 0) {
        // Only the reader for this stage still belongs to the parent.
        cjsh_filesystem::safe_close(std::exchange(pipes[stage - 1][1], -1));
        if (stage > 1) {
            cjsh_filesystem::safe_close(std::exchange(pipes[stage - 2][0], -1));
        }
    }
    const size_t end = incremental ? std::min(stage + 1, pipes.size()) : pipes.size();
    for (size_t i = stage; i < end; ++i) {
        if (!open_pipeline_pipe(pipes[i])) {
            return i + 1;
        }
    }
    return 0;
}

pid_t fork_command_child(bool background) {
    // a signal can arrive before fork finishes restoring the child's runtime.
    // keep it pending until reset_child_signals installs the command's defaults;
    // inherited handlers (including raise on macOS) are not safe in that window.
    sigset_t blocked_signals{};
    sigset_t previous_mask{};
    sigfillset(&blocked_signals);
    if (sigprocmask(SIG_BLOCK, &blocked_signals, &previous_mask) < 0) {
        return -1;
    }

    const pid_t pid = SignalHandler::fork_substitution_member(background);
    const int fork_errno = errno;
    if (pid != 0) {
        (void)sigprocmask(SIG_SETMASK, &previous_mask, nullptr);
    }
    errno = fork_errno;
    return pid;
}

[[noreturn]] void child_exit_with_error(ErrorType type, const std::string& command,
                                        const std::string& message, int status) {
    ErrorInfo info{type, ErrorSeverity::ERROR, command, message, {}};
    print_error(info);
    _exit(status);
}

// classify exec failure in the child using errno captured before diagnostics.
// explicit missing paths are file errors; bare names may use the native handler.
// all paths terminate here instead of returning into parent-side launch logic.
[[noreturn]] void report_exec_failure(const std::vector<std::string>& args, int saved_errno,
                                      std::optional<std::string_view> search_path) {
    const std::string command_name = args.empty() ? std::string{} : args[0];
    if (const auto report = config::active_profile().diagnostics.command_failure) {
        _exit(report(command_name, saved_errno, false, search_path));
    }

    // A directory of PATH with the name of the command is not a command. The search gives
    // "not found" for it, as in Bash and yash.
    if ((saved_errno == EACCES || saved_errno == EISDIR) &&
        command_name.find('/') == std::string::npos && !path_holds_file(command_name)) {
        saved_errno = ENOENT;
    }

    if (saved_errno == ENOENT) {
        const bool has_explicit_path = command_name.find('/') != std::string::npos;
        if (has_explicit_path) {
            if (config::dialect_policy().execution.explicit_path_errors) {
                child_exit_with_error(ErrorType::UNKNOWN_ERROR, "",
                                      "no such file or directory: " + command_name,
                                      ShellScriptInterpreter::exit_command_not_found);
            }
            const char* err_detail = strerror(saved_errno);
            std::string message_detail = err_detail ? err_detail : "no such file or directory";
            print_error({ErrorType::FILE_NOT_FOUND,
                         ErrorSeverity::ERROR,
                         command_name,
                         message_detail,
                         {"try checking the file path or creating the file."}});
            _exit(ShellScriptInterpreter::exit_command_not_found);
        }

        std::vector<std::string> suggestions;
        suggestions = build_command_not_found_suggestions(command_name);

        auto handler_exit_code = maybe_invoke_command_not_found_handler(args);
        if (handler_exit_code.has_value() &&
            !handler_defers_to_default_command_not_found_output(handler_exit_code)) {
            _exit(handler_exit_code.value());
        }

        print_error(
            {ErrorType::COMMAND_NOT_FOUND, ErrorSeverity::ERROR, command_name, "", suggestions});
        _exit(ShellScriptInterpreter::exit_command_not_found);
    }

    const bool permission_error = (saved_errno == EACCES || saved_errno == EISDIR);
    const bool exec_format_error = (saved_errno == ENOEXEC);
    const int exit_code = exec_utils::exec_failure_exit_code(saved_errno);

    std::string detail = permission_error    ? "permission denied"
                         : exec_format_error ? "exec format error"
                                             : "execution failed";

    std::string message_detail;
    if (exec_format_error) {
        message_detail = "exec format error";
    } else if (!permission_error) {
        message_detail = detail;
        if (saved_errno != 0) {
            message_detail += ": ";
            message_detail += strerror(saved_errno);
        }
    }

    ErrorType error_type = permission_error    ? ErrorType::PERMISSION_DENIED
                           : exec_format_error ? ErrorType::UNKNOWN_ERROR
                                               : ErrorType::RUNTIME_ERROR;

    std::vector<std::string> suggestions;
    if (config::error_suggestions_enabled && !message_detail.empty()) {
        suggestions.push_back("Detail: " + message_detail);
    }

    print_error({error_type, ErrorSeverity::ERROR, command_name, message_detail, suggestions});
    _exit(exit_code);
}

#if defined(__APPLE__) || defined(__linux__)
pid_t spawn_external_command_with_actions(
    const std::vector<std::string>& args, const std::string& path, int stdin_fd, int stdout_fd,
    const std::vector<CommandRedirection>& redirections,
    const std::vector<std::array<int, 2>>* forbidden_dup_pipes, bool separate_process_group) {
    if (config::dialect_policy().execution.argv0 && std::getenv("ARGV0") != nullptr) {
        return -1;
    }
    if (!redirections.empty() && config::dialect_policy().execution.incremental_redirections) {
        // File actions cannot save descriptors after each successful open.
        return -1;
    }
    if (uses_multiple_redirections() && !redirections.empty() &&
        (redirections.size() > 1 || stdin_fd >= 0 || stdout_fd >= 0)) {
        return -1;
    }
    const bool noclobber = shell && shell->get_shell_option(ShellOption::Noclobber);
    std::vector<std::pair<int, bool>> fd_state;
    const auto set_fd_state = [&](int fd, bool open_state) {
        for (auto& entry : fd_state) {
            if (entry.first == fd) {
                entry.second = open_state;
                return;
            }
        }
        fd_state.emplace_back(fd, open_state);
    };
    const auto find_fd_state = [&](int fd) -> std::optional<bool> {
        for (const auto& entry : fd_state) {
            if (entry.first == fd) {
                return entry.second;
            }
        }
        return std::nullopt;
    };
    const auto is_forbidden_pipe_fd = [&](int fd) -> bool {
        if (forbidden_dup_pipes == nullptr || find_fd_state(fd).has_value()) {
            return false;
        }
        return std::any_of(
            forbidden_dup_pipes->begin(), forbidden_dup_pipes->end(),
            [fd](const auto& pipe_ends) { return fd == pipe_ends[0] || fd == pipe_ends[1]; });
    };
    const auto is_fd_open_now = [&](int fd) -> bool {
        if (const auto tracked = find_fd_state(fd)) {
            return *tracked;
        }
        return descriptor_available(fd);
    };

    if (stdin_fd >= 0) {
        set_fd_state(STDIN_FILENO, true);
    }
    if (stdout_fd >= 0) {
        set_fd_state(STDOUT_FILENO, true);
    }

    struct PlannedAction {
        enum class Kind : std::uint8_t {
            Open,
            Dup2,
            Close
        };
        Kind kind = Kind::Open;
        int fd = -1;
        int target_fd = -1;
        int open_flags = 0;
        const char* path = nullptr;
    };
    std::vector<PlannedAction> planned;
    if (!redirections.empty()) {
        planned.reserve(redirections.size() + 1);
    }
    for (const auto& redirection : redirections) {
        switch (redirection.type) {
            case CommandRedirectionType::Input:
                if (redirection.value.empty()) {
                    return -1;
                }
                planned.push_back({PlannedAction::Kind::Open, STDIN_FILENO, -1, O_RDONLY,
                                   redirection.value.c_str()});
                set_fd_state(STDIN_FILENO, true);
                break;
            case CommandRedirectionType::FdInput:
                if (redirection.fd < 0 || redirection.value.empty()) {
                    return -1;
                }
                planned.push_back({PlannedAction::Kind::Open, redirection.fd, -1, O_RDONLY,
                                   redirection.value.c_str()});
                set_fd_state(redirection.fd, true);
                break;
            case CommandRedirectionType::Output:
                if (noclobber || redirection.value.empty()) {
                    return -1;
                }
                planned.push_back({PlannedAction::Kind::Open, STDOUT_FILENO, -1,
                                   O_WRONLY | O_CREAT | O_TRUNC, redirection.value.c_str()});
                set_fd_state(STDOUT_FILENO, true);
                break;
            case CommandRedirectionType::StderrOutput:
                if (noclobber || redirection.value.empty()) {
                    return -1;
                }
                planned.push_back({PlannedAction::Kind::Open, STDERR_FILENO, -1,
                                   O_WRONLY | O_CREAT | O_TRUNC, redirection.value.c_str()});
                set_fd_state(STDERR_FILENO, true);
                break;
            case CommandRedirectionType::FdOutput:
                if (noclobber || redirection.fd < 0 || redirection.value.empty()) {
                    return -1;
                }
                planned.push_back({PlannedAction::Kind::Open, redirection.fd, -1,
                                   O_WRONLY | O_CREAT | O_TRUNC, redirection.value.c_str()});
                set_fd_state(redirection.fd, true);
                break;
            case CommandRedirectionType::ForceOutput: {
                if (redirection.value.empty()) {
                    return -1;
                }
                const int target_fd = redirection.fd >= 0 ? redirection.fd : STDOUT_FILENO;
                planned.push_back({PlannedAction::Kind::Open, target_fd, -1,
                                   O_WRONLY | O_CREAT | O_TRUNC, redirection.value.c_str()});
                set_fd_state(target_fd, true);
                break;
            }
            case CommandRedirectionType::ForceAppend:
            case CommandRedirectionType::Append: {
                if (redirection.value.empty()) {
                    return -1;
                }
                const int target_fd = redirection.fd >= 0 ? redirection.fd : STDOUT_FILENO;
                planned.push_back({PlannedAction::Kind::Open, target_fd, -1,
                                   append_flags(redirection.type), redirection.value.c_str()});
                set_fd_state(target_fd, true);
                break;
            }
            case CommandRedirectionType::ReadWrite:
                if (redirection.fd < 0 || redirection.value.empty()) {
                    return -1;
                }
                planned.push_back({PlannedAction::Kind::Open, redirection.fd, -1, O_RDWR | O_CREAT,
                                   redirection.value.c_str()});
                set_fd_state(redirection.fd, true);
                break;
            case CommandRedirectionType::BothOutput:
                if (noclobber || redirection.value.empty()) {
                    return -1;
                }
                planned.push_back({PlannedAction::Kind::Open, STDOUT_FILENO, -1,
                                   O_WRONLY | O_CREAT | O_TRUNC, redirection.value.c_str()});
                planned.push_back(
                    {PlannedAction::Kind::Dup2, STDERR_FILENO, STDOUT_FILENO, 0, nullptr});
                set_fd_state(STDOUT_FILENO, true);
                set_fd_state(STDERR_FILENO, true);
                break;
            case CommandRedirectionType::Duplicate:
                if (redirection.fd < 0 || redirection.target_fd < 0 ||
                    redirection.fd == redirection.target_fd ||
                    is_forbidden_pipe_fd(redirection.target_fd) ||
                    !is_fd_open_now(redirection.target_fd)) {
                    return -1;
                }
                planned.push_back(
                    {PlannedAction::Kind::Dup2, redirection.fd, redirection.target_fd, 0, nullptr});
                set_fd_state(redirection.fd, true);
                break;
            case CommandRedirectionType::Close:
                if (redirection.fd < 0) {
                    return -1;
                }
                if (is_fd_open_now(redirection.fd) && !is_forbidden_pipe_fd(redirection.fd)) {
                    planned.push_back({PlannedAction::Kind::Close, redirection.fd, -1, 0, nullptr});
                }
                set_fd_state(redirection.fd, false);
                break;
            case CommandRedirectionType::HereDoc:
            case CommandRedirectionType::HereString:
                return -1;
        }
    }

    JobManager::instance().prepare_job_slot();
    read_command_flush_buffer();
    // The child must apply user redirects before it selects aliases of the input.
    if (script_input_needs_binding()) {
        return -1;
    }
    auto argv = cjsh_env::build_exec_argv(args);
    posix_spawnattr_t attributes;
    if (posix_spawnattr_init(&attributes) != 0) {
        return -1;
    }
    posix_spawn_file_actions_t file_actions;
    const bool use_file_actions = (stdin_fd >= 0 || stdout_fd >= 0 || !planned.empty());
    if (use_file_actions && posix_spawn_file_actions_init(&file_actions) != 0) {
        (void)posix_spawnattr_destroy(&attributes);
        return -1;
    }

    bool actions_ok = true;
    if (use_file_actions) {
        if (stdin_fd >= 0 &&
            posix_spawn_file_actions_adddup2(&file_actions, stdin_fd, STDIN_FILENO) != 0) {
            actions_ok = false;
        }
        if (actions_ok && stdout_fd >= 0 &&
            posix_spawn_file_actions_adddup2(&file_actions, stdout_fd, STDOUT_FILENO) != 0) {
            actions_ok = false;
        }
        for (const auto& action : planned) {
            if (!actions_ok) {
                break;
            }
            if (action.kind == PlannedAction::Kind::Open) {
                // Opening a FIFO during spawn can block the parent before it starts the peer.
                struct stat info{};
                if (stat(action.path, &info) == 0 && S_ISFIFO(info.st_mode)) {
                    actions_ok = false;
                    break;
                }
                actions_ok = posix_spawn_file_actions_addopen(&file_actions, action.fd, action.path,
                                                              action.open_flags, 0666) == 0;
            } else if (action.kind == PlannedAction::Kind::Dup2) {
                actions_ok = posix_spawn_file_actions_adddup2(&file_actions, action.target_fd,
                                                              action.fd) == 0;
            } else {
                actions_ok = posix_spawn_file_actions_addclose(&file_actions, action.fd) == 0;
            }
        }
    }

    sigset_t mask;
    (void)sigemptyset(&mask);
    const auto defaults = SignalHandler::child_default_signals();
    short spawn_flags = POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF;
    if (separate_process_group) {
        spawn_flags |= POSIX_SPAWN_SETPGROUP;
        if (posix_spawnattr_setpgroup(&attributes, 0) != 0) {
            actions_ok = false;
        }
    }
    pid_t pid = -1;
    // macOS and glibc 2.24 or later report exec errors to the caller, and musl does too.
    // On an error, the fork path handles script fallback and diagnostics.
    if (!actions_ok || posix_spawnattr_setsigmask(&attributes, &mask) != 0 ||
        posix_spawnattr_setsigdefault(&attributes, &defaults) != 0 ||
        posix_spawnattr_setflags(&attributes, spawn_flags) != 0 ||
        posix_spawn(&pid, path.c_str(), use_file_actions ? &file_actions : nullptr, &attributes,
                    argv.data(), environ) != 0) {
        pid = -1;
    }
    if (use_file_actions) {
        (void)posix_spawn_file_actions_destroy(&file_actions);
    }
    (void)posix_spawnattr_destroy(&attributes);
    return pid;
}
#endif

[[noreturn]] void exec_external_child(const std::vector<std::string>& args,
                                      const char* cached_path) {
    if (!share_script_input()) {
        child_exit_with_error(ErrorType::RUNTIME_ERROR, "", "cannot share standard input", 1);
    }
    script_dispatch::exec_command_file(args, cached_path);
    int saved_errno = errno;
    // As in bash, a script whose interpreter does not exist is found but cannot start.
    if (saved_errno == ENOENT && !config::is_posix_mode() && cached_path != nullptr &&
        access(cached_path, F_OK) == 0) {
        print_error({ErrorType::RUNTIME_ERROR,
                     args[0],
                     std::string("bad interpreter: ") + strerror(saved_errno),
                     {}});
        _exit(126);
    }
    report_exec_failure(args, saved_errno);
}

}  // namespace exec_internal

// run a parent-context missing-command handler under the command's assignment
// prefix. status 127 requests default diagnostics; other results belong to the hook.
std::optional<int> Exec::run_command_not_found_handler(
    const std::vector<std::string>& args,
    const std::vector<std::pair<std::string, std::string>>& assignments, bool is_builtin,
    const std::string& cached_exec_path) {
    if (!should_try_command_not_found_handler(args, is_builtin, cached_exec_path)) {
        return std::nullopt;
    }

    TemporaryEnvAssignmentScope temp_scope(shell.get(), assignments);
    const auto handler_exit_code = maybe_invoke_command_not_found_handler(args);
    if (!handler_exit_code.has_value()) {
        return std::nullopt;
    }

    const std::string command_name = args.empty() ? std::string{} : args[0];
    std::vector<std::string> suggestions = build_command_not_found_suggestions(command_name);
    const bool use_default_output =
        handler_defers_to_default_command_not_found_output(handler_exit_code);
    if (use_default_output) {
        print_error(
            {ErrorType::COMMAND_NOT_FOUND, ErrorSeverity::ERROR, command_name, "", suggestions});
    }
    set_error(ErrorType::COMMAND_NOT_FOUND, command_name, "", suggestions);
    return use_default_output ? ShellScriptInterpreter::exit_command_not_found
                              : handler_exit_code.value();
}
