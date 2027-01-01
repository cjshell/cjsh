/*
  job_control_commands.cpp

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

#include "job_control_commands.h"

#include <fcntl.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>  // IWYU pragma: keep
#include <termios.h>
#include <unistd.h>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <csignal>
#include <cstddef>
#include <iomanip>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include "builtin_help.h"
#include "builtin_option_parser.h"
#include "error_out.h"
#include "exec.h"
#include "exec_internal.h"
#include "job_control.h"
#include "numeric_utils.h"
#include "prompt.h"
#include "readonly_command.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"
#include "signal_handler.h"
#include "string_utils.h"
#include "wait_status_utils.h"

namespace {

size_t first_job_operand(const std::vector<std::string>& args) {
    return config::uses_job_slots() && args.size() > 1 && args[1] == "--" ? 2 : 1;
}

bool require_monitor_mode(const char* command) {
    if (shell && shell->is_job_control_enabled()) {
        return true;
    }
    if (config::uses_job_slots()) {
        print_error({ErrorType::UNKNOWN_ERROR, command, "no job control in this shell.", {}});
    } else {
        print_error({ErrorType::RUNTIME_ERROR, command, "no job control", {"Use 'set -m' first"}});
    }
    return false;
}

// A subshell has the job list of its parent, but it cannot wait for a job of its parent.
bool require_own_job(const char* command, const JobControlJob& job) {
    if (job.owner == getpid()) {
        return true;
    }
    print_error({ErrorType::RUNTIME_ERROR, command, "no job control in this subshell", {}});
    return false;
}

bool signal_job_processes(const std::shared_ptr<JobControlJob>& job, int signal,
                          bool require_group = false) {
    if (!job || (require_group && !job->process_group)) {
        errno = ESRCH;
        return false;
    }
    if (job->process_group && job->pgid > 0) {
        return killpg(job->pgid, signal) == 0;
    }

    bool sent = false;
    int last_error = ESRCH;
    for (pid_t pid : job->remaining_pids) {
        if (pid > 0 && kill(pid, signal) == 0) {
            sent = true;
        } else {
            last_error = errno;
        }
    }
    if (!sent) {
        errno = last_error;
    }
    return sent;
}

int open_controlling_terminal(bool& should_close) {
    should_close = false;
#ifdef O_CLOEXEC
    int fd = open("/dev/tty", O_RDWR | O_CLOEXEC);
#else
    int fd = open("/dev/tty", O_RDWR);
#endif
    if (fd >= 0) {
        should_close = true;
        return fd;
    }
    return isatty(STDIN_FILENO) != 0 ? STDIN_FILENO : -1;
}

}  // namespace

bool job_control_helpers::resume_in_background(JobManager& job_manager,
                                               const std::shared_ptr<JobControlJob>& job,
                                               const char* command) {
    if (job->output_relay) {
        job->output_relay->forward.store(false);
    }
    if (config::uses_job_slots()) {
        job_manager.resume_job_slot(*job);
    }
    if (!signal_job_processes(job, SIGCONT)) {
        print_error_errno({ErrorType::RUNTIME_ERROR, command, "SIGCONT", {}});
        return false;
    }

    job->mark_running();
    job->background.store(true, std::memory_order_relaxed);
    job->notified = false;
    if (config::uses_job_slots()) {
        job_manager.set_last_background_pid(job->last_pid);
    }
    return true;
}

int suspend_command(const std::vector<std::string>& args) {
    if (builtin_handle_help(
            args, {"Usage: suspend [-f]", "Suspend this interactive shell until continued.",
                   "-f allows suspension of a login shell."})) {
        return 0;
    }
    const bool force = args.size() == 2 && args[1] == "-f";
    if (args.size() > 1 && !force) {
        print_error({ErrorType::INVALID_ARGUMENT, "suspend", "Usage: suspend [-f]", {}});
        return args[1].size() > 1 && args[1][0] == '-' ? 2 : 1;
    }
    if (config::login_mode && !force) {
        print_error(
            {ErrorType::RUNTIME_ERROR, "suspend", "cannot suspend a login shell; use -f", {}});
        return 1;
    }
    if (!config::interactive_mode || !shell || !shell->suspend()) {
        print_error({ErrorType::RUNTIME_ERROR,
                     "suspend",
                     "requires an interactive shell with a controlling terminal",
                     {}});
        return 1;
    }
    return 0;
}

int bg_command(const std::vector<std::string>& args) {
    if (builtin_handle_help(
            args, {"Usage: bg [JOB_SPEC|PID ...]", "Resume stopped jobs in the background."})) {
        return 0;
    }

    auto& job_manager = JobManager::instance();
    job_manager.update_job_statuses();

    if (!shell || !shell->is_job_control_enabled()) {
        if (!config::uses_job_slots() && job_manager.get_all_jobs().empty()) {
            (void)job_control_helpers::resolve_control_job_target({"bg"}, job_manager);
            return 1;
        }
        (void)require_monitor_mode("bg");
        return 1;
    }

    bool had_error = false;
    size_t i = first_job_operand(args);
    do {
        std::vector<std::string> lookup{"bg"};
        if (i < args.size()) {
            lookup.push_back(args[i]);
        }
        auto resolved_job = job_control_helpers::resolve_control_job_target(lookup, job_manager);
        if (!resolved_job) {
            if (config::uses_job_slots()) {
                return i < args.size() ? 127 : 1;
            }
            had_error = true;
            continue;
        }

        auto job = resolved_job->job;
        const int job_id = resolved_job->job_id;
        if (!require_own_job("bg", *job)) {
            had_error = true;
            continue;
        }
        // POSIX gives the format of this line.
        const auto print_posix_job = [&] {
            std::cout << "[" << job_id << "] " << job->display_command() << '\n';
        };
        if (job->state.load(std::memory_order_relaxed) != JobState::STOPPED) {
            // POSIX: bg has no effect on a running job and succeeds.
            if (config::is_posix_mode() &&
                job->state.load(std::memory_order_relaxed) == JobState::RUNNING) {
                job_manager.set_current_job(job_id);
                job_manager.set_last_background_pid(job->pgid);
                print_posix_job();
                continue;
            }
            if (config::uses_job_slots()) {
                print_error({ErrorType::UNKNOWN_ERROR, "bg", "job already in background", {}});
                return 1;
            }
            print_error({ErrorType::INVALID_ARGUMENT,
                         "bg",
                         std::to_string(job_id) + ": job already running",
                         {"Use 'jobs' to list job states"}});
            had_error |= job->state.load(std::memory_order_relaxed) != JobState::RUNNING;
            continue;
        }

        if (!job_control_helpers::resume_in_background(job_manager, job, "bg")) {
            had_error = true;
            continue;
        }
        if (config::uses_job_slots()) {
            continue;
        }
        job_manager.set_current_job(job_id);
        job_manager.set_last_background_pid(job->pgid);
        if (config::is_posix_mode()) {
            print_posix_job();
        } else {
            std::cout << "[" << job_id << "]+ " << job->display_command() << " &" << '\n';
        }
    } while (++i < args.size());

    return had_error ? 1 : 0;
}

static int foreground_job(JobManager& job_manager, const job_control_helpers::ResolvedJob& target) {
    auto job = target.job;
    int job_id = target.job_id;
    if (!require_own_job("fg", *job)) {
        return 1;
    }

    auto consume_completed_job = [&]() -> std::optional<int> {
        const JobState state = job->state.load(std::memory_order_relaxed);
        if (state != JobState::DONE && state != JobState::TERMINATED) {
            return std::nullopt;
        }

        job_manager.notify_job_finished(job);
        const int exit_status = job->exit_status;
        job_manager.remove_finished_job(job_id);
        return exit_status;
    };

    if (consume_completed_job().has_value()) {
        print_error({ErrorType::INVALID_ARGUMENT,
                     "fg",
                     std::to_string(job_id) + ": job has already completed",
                     {"Use 'jobs' to list available jobs"}});
        return 1;
    }

    bool close_terminal = false;
    const int terminal_fd =
        shell && shell->manages_terminal() ? open_controlling_terminal(close_terminal) : -1;
    bool terminal_control_acquired = false;
    struct termios shell_modes{};
    const bool shell_modes_saved = terminal_fd >= 0 && tcgetattr(terminal_fd, &shell_modes) == 0;
    auto restore_terminal_control = [&](bool restore_modes = true) {
        if (terminal_control_acquired) {
            const SignalMask block_ttou(SIGTTOU);
            (void)tcsetpgrp(terminal_fd, getpgrp());
            if (restore_modes && shell_modes_saved) {
                (void)tcsetattr(terminal_fd, TCSADRAIN, &shell_modes);
            }
            terminal_control_acquired = false;
        }
        if (close_terminal) {
            (void)close(terminal_fd);
            close_terminal = false;
        }
    };

    if (terminal_fd >= 0 && job->process_group) {
        const SignalMask block_ttou(SIGTTOU);
        if (tcsetpgrp(terminal_fd, job->pgid) < 0) {
            const int tcsetpgrp_error = errno;
            job_manager.update_job_statuses();
            if (auto exit_status = consume_completed_job()) {
                restore_terminal_control();
                return *exit_status;
            }
            errno = tcsetpgrp_error;
            print_error_errno({ErrorType::RUNTIME_ERROR, "fg", "tcsetpgrp", {}});
            restore_terminal_control();
            return 1;
        }
        terminal_control_acquired = true;
        if (job->tmodes_saved) {
            (void)tcsetattr(terminal_fd, TCSADRAIN, &job->tmodes);
        }
    }

    if (job->output_relay) {
        job->output_relay->forward.store(true);
    }

    // Write the line before the job continues, so the output of the job follows it.
    std::optional<JobSlotScope> foreground;
    if (config::uses_job_slots()) {
        job_manager.resume_job_slot(*job);
        // Keep the builtin's slot while the foreground job changes the job marks.
        foreground.emplace(false);
    } else {
        std::cout << job->display_command() << '\n' << std::flush;
    }

    if (job->state.load(std::memory_order_relaxed) == JobState::STOPPED &&
        !signal_job_processes(job, SIGCONT)) {
        const int killpg_error = errno;
        restore_terminal_control();
        job_manager.update_job_statuses();
        if (auto exit_status = consume_completed_job()) {
            return *exit_status;
        }
        errno = killpg_error;
        print_error_errno({ErrorType::RUNTIME_ERROR, "fg", "SIGCONT", {}});
        return 1;
    }

    job->mark_running();
    job->background.store(false, std::memory_order_relaxed);
    job->notified = false;
    if (!config::uses_job_slots()) {
        job_manager.set_current_job(job_id);
    }

    auto exit_status = job_control_helpers::wait_for_job(job, job_manager, true);

    if (terminal_control_acquired &&
        job->state.load(std::memory_order_relaxed) == JobState::STOPPED &&
        tcgetattr(terminal_fd, &job->tmodes) == 0) {
        job->tmodes_saved = true;
    }

    const JobState final_state = job->state.load(std::memory_order_relaxed);
    restore_terminal_control(final_state != JobState::DONE);
    if (final_state == JobState::STOPPED) {
        job_manager.notify_job_stopped(job);
        return exit_status.value_or(128 + (job->stop_signal > 0 ? job->stop_signal : SIGTSTP));
    }
    if (final_state == JobState::DONE || final_state == JobState::TERMINATED) {
        job_manager.notify_job_finished(job);
        if (shell && shell->executor) {
            shell->executor->note_foreground_job_end(*job);
        }
        // POSIX: fg removes the process from the list that wait knows.
        for (const pid_t pid : job->pids) {
            (void)job_manager.consume_completed_pid_status(pid);
        }
        job_manager.remove_finished_job(job_id);
        return exit_status.value_or(job->exit_status);
    }

    return exit_status.value_or(1);
}

int fg_command(const std::vector<std::string>& args) {
    const bool zsh = config::uses_job_slots();
    if (builtin_handle_help(args, {"Usage: fg [JOB_SPEC|PID]", "Bring a job to the foreground."})) {
        return 0;
    }
    if (!zsh && args.size() > 2) {
        print_error({ErrorType::INVALID_ARGUMENT,
                     "fg",
                     "too many arguments",
                     {"Usage: fg [JOB_SPEC|PID]"}});
        return 1;
    }
    if (zsh && !require_monitor_mode("fg")) {
        return 1;
    }
    auto& manager = JobManager::instance();
    int status = 0;
    size_t i = first_job_operand(args);
    do {
        std::vector<std::string> lookup{"fg"};
        if (i < args.size()) {
            lookup.push_back(args[i]);
        }
        manager.update_job_statuses();
        auto target = job_control_helpers::resolve_control_job_target(lookup, manager);
        if (!target) {
            return zsh && i < args.size() ? 127 : 1;
        }
        if (!zsh && !require_monitor_mode("fg")) {
            return 1;
        }
        status = foreground_job(manager, *target);
    } while (++i < args.size());
    return status;
}

int jobs_command(const std::vector<std::string>& args) {
    const bool zsh = config::uses_job_slots();
    if (zsh &&
        builtin_handle_help(
            args, {"Usage: jobs [-dlprs] [JOB_SPEC ...]", "       jobs -Z TITLE", "List jobs.",
                   "  -d  Show each job's working directory", "  -l  Show each process ID",
                   "  -p  Show each process group ID", "  -r  Show running jobs only",
                   "  -s  Show stopped jobs only", "  -Z  Set the process title"})) {
        return 0;
    }
    // -x rejects an earlier option that selects an output format.
    bool has_format = false;
    const auto before_help = builtin_options_before_help(args);
    for (size_t i = 1; i < before_help.size(); ++i) {
        for (const char option : before_help[i].substr(1)) {
            if (option == 'x' && has_format) {
                print_error({ErrorType::INVALID_ARGUMENT,
                             "jobs",
                             "no other options allowed with `-x'",
                             {}});
                return 1;
            }
            has_format = has_format || option == 'l' || option == 'n' || option == 'p';
        }
    }
    if (!zsh && builtin_handle_help(
                    args, {"Usage: jobs [-lprs] [JOB_SPEC|PID ...]", "List jobs.",
                           "  -l  Show process-group leaders and status",
                           "  -p  Print process-group leaders only", "  -r  Show running jobs only",
                           "  -s  Show stopped jobs only"})) {
        return 0;
    }

    auto& job_manager = JobManager::instance();
    job_manager.update_job_statuses();
    if (config::uses_job_slots()) {
        job_manager.refresh_job_slots();
    }

    bool long_format = false;
    bool pid_only = false;
    bool directory = false;
    bool change_title = false;
    bool running_only = false;
    bool stopped_only = false;

    size_t start_index = 1;
    const auto set_option = [&](char option) {
        switch (option) {
            case 'Z':
                change_title = zsh;
                return zsh;
            case 'd':
                directory = zsh;
                return zsh;
            case 'l':
                long_format = true;
                return true;
            case 'p':
                pid_only = true;
                return true;
            case 'r':
                running_only = true;
                return true;
            case 's':
                stopped_only = true;
                return true;
            default:
                return false;
        }
    };
    if (zsh) {
        while (start_index < args.size() && args[start_index].rfind('-', 0) == 0) {
            const auto& word = args[start_index++];
            if (word == "-" || word == "--") {
                break;
            }
            for (size_t i = word[1] == '-' ? 2 : 1; i < word.size(); ++i) {
                if (!set_option(word[i])) {
                    print_error({ErrorType::UNKNOWN_ERROR,
                                 "jobs",
                                 std::string("bad option: -") + word[i],
                                 {}});
                    return 1;
                }
            }
        }
    } else if (!builtin_parse_short_options(args, start_index, "jobs", set_option)) {
        return 2;
    }
    if (change_title) {
        if (start_index + 1 != args.size()) {
            print_error({ErrorType::UNKNOWN_ERROR, "jobs", "-Z requires one argument", {}});
            return 1;
        }
        shell->dialect_state.set_job_title(args[start_index]);
        return 0;
    }
    if (zsh) {
        shell->dialect_state.jobs_checked_at = cjsh_env::command_sequence();
    }
    auto jobs = job_manager.get_all_jobs(zsh);
    bool had_error = false;
    if (start_index < args.size()) {
        jobs.clear();
        std::unordered_set<int> selected_ids;
        for (size_t i = start_index; i < args.size(); ++i) {
            auto selected =
                job_control_helpers::resolve_control_job_target({"jobs", args[i]}, job_manager);
            if (!selected) {
                had_error = true;
                if (zsh) {
                    break;
                }
                continue;
            }
            if (zsh || selected_ids.insert(selected->job_id).second) {
                jobs.push_back(selected->job);
            }
        }
    }

    std::vector<int> listed_finished;

    for (const auto& job : jobs) {
        const JobState state = job->state.load(std::memory_order_relaxed);
        if ((!zsh || start_index == args.size()) && (running_only || stopped_only) &&
            (!running_only || state != JobState::RUNNING) &&
            (!stopped_only || state != JobState::STOPPED)) {
            continue;
        }

        if (pid_only && !zsh) {
            std::cout << (job->process_group ? job->pgid : job->last_pid) << '\n';
            continue;
        }

        std::cout << job_manager.job_line(*job, long_format, pid_only);
        if (directory) {
            std::cout << "(pwd : " << job->directory << ")\n";
        }

        if (state == JobState::DONE || state == JobState::TERMINATED) {
            job->notified = true;
            if (zsh) {
                // The following line must use the new current and previous jobs.
                job_manager.remove_finished_job(job->job_id);
            } else {
                listed_finished.push_back(job->job_id);
            }
        }
    }

    for (const int job_id : listed_finished) {
        job_manager.remove_finished_job(job_id);
    }

    return had_error ? (zsh ? 127 : 1) : 0;
}

int wait_command(const std::vector<std::string>& args, WaitRules rules) {
    if (builtin_handle_help(args,
                            {"Usage: wait [-fn] [-p VARNAME] [ID ...]",
                             "Wait for specified jobs or processes. Without IDs, wait for all.",
                             "  -f          Wait for termination instead of a stop",
                             "  -n          Wait for the next selected job or process",
                             "  -p VARNAME  Store the waited job or process ID"})) {
        return 0;
    }

    auto& job_manager = JobManager::instance();
    job_manager.update_job_statuses();
    if (config::uses_job_slots()) {
        job_manager.refresh_job_slots();
    }

    bool wait_next = false;
    bool force_completion = false;
    std::string result_variable;

    const bool zsh = config::uses_job_slots();
    size_t operand_index = first_job_operand(args);
    std::vector<BuiltinParsedShortOption> options;
    if (!zsh && !builtin_parse_short_options_ex(
                    args, operand_index, "wait",
                    [&](char option) {
                        return rules.extended_options &&
                               (option == 'n' || option == 'f' || option == 'p');
                    },
                    [](char option) { return option == 'p'; }, options)) {
        return 2;
    }
    for (const auto& option : options) {
        wait_next = wait_next || option.option == 'n';
        force_completion = force_completion || option.option == 'f';
        if (option.option == 'p') {
            result_variable = option.value.value_or("");
        }
    }

    if (!result_variable.empty()) {
        const bool valid_name =
            (std::isalpha(static_cast<unsigned char>(result_variable[0])) != 0 ||
             result_variable[0] == '_') &&
            std::all_of(result_variable.begin() + 1, result_variable.end(),
                        [](unsigned char ch) { return std::isalnum(ch) != 0 || ch == '_'; });
        if (!valid_name) {
            print_error({ErrorType::INVALID_ARGUMENT,
                         "wait",
                         "'" + result_variable + "' is not a valid variable name",
                         {}});
            return 2;
        }
        if (!readonly_manager_can_assign(result_variable, "wait")) {
            return 1;
        }
        (void)cjsh_env::unset_shell_variable_value(result_variable);
        cjsh_env::TemporaryEnvAssignmentScope::record_result(result_variable, std::nullopt);
    }

    struct WaitTarget {
        std::shared_ptr<JobControlJob> job;
        pid_t pid{-1};
        std::string operand;
        // The status of an operand that names no job or process.
        int error_status{0};
    };
    std::vector<WaitTarget> targets;
    // Bash returns 1 for an operand that is not a process ID or a job.
    const int invalid_status = config::dialect_policy().builtin.job_error_status_one ? 1
                               : zsh                                                 ? 127
                                                                                     : 2;
    // POSIX reads an unknown process as one that ended with status 127, without a message.
    const auto unknown_child = [zsh](const std::string& operand) {
        if (zsh) {
            print_error({ErrorType::UNKNOWN_ERROR,
                         "wait",
                         "pid " + operand + " is not a child of this shell",
                         {}});
        } else if (!config::is_posix_mode()) {
            print_error(
                {ErrorType::RUNTIME_ERROR, "wait", operand + ": not a child of this shell", {}});
        }
    };

    const auto resolve = [&](const std::string& operand) -> WaitTarget {
        const auto pid = job_control_helpers::parse_pid_specifier(operand);
        std::shared_ptr<JobControlJob> job;
        if ((!operand.empty() && operand[0] == '%') || (zsh && (!pid || operand.front() == '+'))) {
            auto resolved =
                job_control_helpers::resolve_control_job_target({"wait", operand}, job_manager);
            if (!resolved) {
                return {nullptr, -1, operand, rules.stop_on_invalid_job ? invalid_status : 127};
            }
            job = resolved->job;
        } else if (zsh && *pid < 0) {
            unknown_child(operand);
            return {nullptr, *pid, operand, 127};
        } else if (!pid || *pid < 0) {
            print_error({ErrorType::INVALID_ARGUMENT,
                         "wait",
                         operand + ": expected a process ID or job specification",
                         {"Use 'jobs' to list available jobs"}});
            return {nullptr, -1, operand, invalid_status};
        } else if (*pid == 0 || job_manager.is_disowned(*pid)) {
            unknown_child(operand);
            return {nullptr, *pid, operand, 127};
        } else {
            job = job_manager.get_job_by_pid_or_pgid(*pid);
        }
        if (job && !job->waitable) {
            unknown_child(operand);
            return {nullptr, pid.value_or(-1), operand, 127};
        }
        return {job, pid.value_or(-1), operand};
    };

    const bool resolve_in_order = zsh || rules.stop_on_invalid_job;
    const bool had_operands = operand_index < args.size();
    if (!had_operands) {
        for (const auto& job : job_manager.get_all_jobs(zsh)) {
            if (job->waitable) {
                targets.push_back({job, -1, {}});
            }
        }
    } else {
        for (size_t i = operand_index; i < args.size(); ++i) {
            // A previous operand can change the job list or end the command.
            targets.push_back(resolve_in_order ? WaitTarget{nullptr, -1, args[i]}
                                               : resolve(args[i]));
        }
    }

    // A profile can retain the notice until the next prompt after wait.
    const bool defer_notice = zsh || (config::active_profile().jobs && config::interactive_mode) ||
                              JobManager::monitored_notices();
    for (const auto& target : targets) {
        if (!defer_notice && target.job) {
            target.job->suppress_notifications = true;
        }
    }

    // In POSIX mode, wait forgets the status of a process that it reports by its process ID. As in
    // Bash, it keeps the status after a job operand, and the last status after a plain wait.
    const bool posix_statuses = config::is_posix_mode() && !rules.retain_completed;
    auto finish_job = [&](const std::shared_ptr<JobControlJob>& job, bool keep_pid = false,
                          bool named_by_job = false) {
        if (!job) {
            return;
        }
        const JobState state = job->state.load(std::memory_order_relaxed);
        if (state == JobState::DONE || state == JobState::TERMINATED) {
            // A script gets no other notice. Like Bash, omit the usual SIGTERM.
            if (state == JobState::TERMINATED && !config::interactive_mode &&
                !config::is_posix_mode() && job->termination_signal != SIGTERM) {
                const std::string message =
                    wait_status_utils::signal_message(job->termination_signal);
                if (!message.empty()) {
                    print_error({ErrorType::UNKNOWN_ERROR, job->display_command(), message, {}});
                }
            }
            if (JobManager::keeps_waited_statuses() || (posix_statuses && named_by_job)) {
                // Each process of a pipeline gives the status of the job.
                for (const pid_t pid : job->pids) {
                    job_manager.save_pid_status(pid, job->exit_status, had_operands || wait_next);
                    if (wait_next) {
                        job_manager.repeat_pid_status(pid);
                    }
                }
            } else if (!keep_pid) {
                for (pid_t pid : job->pids) {
                    (void)job_manager.consume_completed_pid_status(pid);
                }
            }
            if (rules.retain_completed) {
                job_manager.retain_waited_job(job->job_id, had_operands);
            } else if (!defer_notice || job->notified) {
                job_manager.remove_finished_job(job->job_id);
            }
        }
    };

    // POSIX: a trapped signal ends wait at once with a status above 128. a signal
    // that ends the shell also ends wait, without a diagnostic.
    auto interrupted_status = [&](int trapped_signal) -> std::optional<int> {
        if (trapped_signal > 0) {
            return 128 + trapped_signal;
        }
        if (cjsh_env::exit_requested()) {
            return 128 + SignalHandler::termination_signal();
        }
        return std::nullopt;
    };
    auto dispatch_signals = [&](bool reap_children) -> std::optional<int> {
        // wait returns first. The trap action then sees the status of wait.
        const TrapHold hold;
        const SignalProcessingResult pending =
            shell ? shell->process_pending_signals(reap_children) : SignalProcessingResult{};
        return interrupted_status(pending.trapped_signals.empty() ? 0
                                                                  : pending.trapped_signals.back());
    };
    if (auto interrupted = dispatch_signals(false)) {
        return *interrupted;
    }
    auto child_trap_status = [&]() -> std::optional<int> {
        int trapped_signal = 0;
        return job_control_helpers::child_trap_stops_wait(&trapped_signal)
                   ? interrupted_status(trapped_signal)
                   : std::nullopt;
    };

    auto publish_waited_id = [&](pid_t id) {
        if (!result_variable.empty() && id > 0) {
            (void)cjsh_env::set_shell_variable_value(result_variable, std::to_string(id));
            cjsh_env::TemporaryEnvAssignmentScope::record_result(result_variable,
                                                                 std::to_string(id));
        }
    };

    if (wait_next) {
        targets.erase(
            std::remove_if(targets.begin(), targets.end(),
                           [](const WaitTarget& target) { return target.error_status != 0; }),
            targets.end());
        if (targets.empty()) {
            return 127;
        }

        for (;;) {
            for (const auto& target : targets) {
                if (target.job) {
                    const JobState state = target.job->state.load(std::memory_order_relaxed);
                    if (state == JobState::DONE || state == JobState::TERMINATED ||
                        (!force_completion && state == JobState::STOPPED)) {
                        const int status =
                            state == JobState::STOPPED
                                ? 128 + (target.job->stop_signal > 0 ? target.job->stop_signal
                                                                     : SIGTSTP)
                                : target.job->exit_status;
                        publish_waited_id(target.job->pgid);
                        finish_job(target.job);
                        return status;
                    }
                } else if (job_manager.is_waited_pid(target.pid)) {
                    // wait -n reports each process one time, so a loop can reach the next one.
                    continue;
                } else if (auto cached = job_manager.read_pid_status(target.pid)) {
                    job_manager.repeat_pid_status(target.pid);
                    publish_waited_id(target.pid);
                    return *cached;
                }
            }

            // As in Bash 5.3, if no operand can still end, repeat a status that wait -n reported.
            const auto reported =
                std::find_if(targets.begin(), targets.end(), [&](const WaitTarget& target) {
                    return !target.job && job_manager.repeats_pid_status(target.pid);
                });
            if (reported != targets.end() &&
                std::none_of(targets.begin(), targets.end(),
                             [](const WaitTarget& target) { return target.job != nullptr; })) {
                publish_waited_id(reported->pid);
                return *job_manager.peek_pid_status(reported->pid);
            }

            if (auto stopped = child_trap_status()) {
                return *stopped;
            }
            int status = 0;
            pid_t pid =
                job_control_helpers::wait_for_child_event(-1, &status, WUNTRACED | WCONTINUED);
            if (pid < 0) {
                if (errno == EINTR) {
                    if (auto interrupted = dispatch_signals(true)) {
                        return *interrupted;
                    }
                    continue;
                }
                return 127;
            }

            auto changed_job = job_manager.get_job_by_pid(pid);
            job_manager.handle_child_status(pid, status);
            if (auto interrupted = dispatch_signals(false)) {
                return *interrupted;
            }

            bool selected = false;
            for (const auto& target : targets) {
                selected =
                    (target.job && target.job == changed_job) || (!target.job && target.pid == pid);
                if (selected) {
                    break;
                }
            }
            if (!selected || WIFCONTINUED(status) || (force_completion && WIFSTOPPED(status))) {
                continue;
            }

            if (changed_job) {
                const JobState state = changed_job->state.load(std::memory_order_relaxed);
                if (state != JobState::DONE && state != JobState::TERMINATED &&
                    state != JobState::STOPPED) {
                    continue;
                }
                const int result =
                    state == JobState::STOPPED ? 128 + WSTOPSIG(status) : changed_job->exit_status;
                publish_waited_id(changed_job->pgid);
                finish_job(changed_job);
                return result;
            }

            publish_waited_id(pid);
            if (JobManager::keeps_waited_statuses()) {
                (void)job_manager.read_pid_status(pid);
                job_manager.repeat_pid_status(pid);
            }
            return exec_internal::extract_exit_code(status);
        }
    }

    // As in Bash, wait without operands forgets all statuses except one. It keeps the status
    // of $! if that job ended before this wait and no earlier wait reported it.
    std::optional<std::pair<pid_t, int>> kept_status;
    const bool forgets_statuses =
        !had_operands && (JobManager::keeps_waited_statuses() || posix_statuses);
    if (const pid_t last = job_manager.get_last_background_pid();
        forgets_statuses && last > 0 && !job_manager.is_waited_pid(last)) {
        const auto job = job_manager.get_job_by_pid(last);
        if (!job) {
            if (const auto saved = job_manager.peek_pid_status(last)) {
                kept_status.emplace(last, *saved);
            }
        } else if (job->waitable && job->completed()) {
            kept_status.emplace(last, job->exit_status);
        }
    }

    int last_exit_status = rules.last_known_status ? 127 : 0;
    bool pid_error = false;
    for (auto& target : targets) {
        if (resolve_in_order && had_operands) {
            target = resolve(target.operand);
        }
        if (target.error_status != 0) {
            if (rules.last_known_status && target.error_status == 127) {
                continue;
            }
            last_exit_status = target.error_status;
            if (zsh && target.pid < 0) {
                return last_exit_status;
            }
            pid_error = zsh;
            // POSIX mode stops at an operand that is not a number.
            if ((config::is_posix_mode() || rules.stop_on_invalid_job) &&
                last_exit_status == invalid_status) {
                return last_exit_status;
            }
            continue;
        }
        if (target.job) {
            if (target.job->shell_slot) {
                job_manager.remove_job(target.job->job_id);
                last_exit_status = 0;
                pid_error = false;
                continue;
            }
            // After an unknown PID, Zsh can still wait for a named job or a saved status.
            if (pid_error && target.pid >= 0 && !target.job->completed()) {
                continue;
            }
            pid_error = false;
            if (zsh && had_operands && target.job->stopped()) {
                if (!signal_job_processes(target.job, SIGCONT)) {
                    print_error_errno({ErrorType::RUNTIME_ERROR, "wait", "SIGCONT", {}});
                    return 1;
                }
                target.job->mark_running();
                target.job->background = true;
                target.job->resumed_by_wait = true;
            }
            if (zsh && had_operands && target.pid < 0) {
                job_manager.resume_job_slot(*target.job, true);
            }
            pid_t status_pid = -1;
            int trapped_signal = 0;
            auto result = job_control_helpers::wait_for_job(
                target.job, job_manager, !force_completion, &status_pid, &trapped_signal);
            if (!result) {
                if (auto interrupted = interrupted_status(trapped_signal)) {
                    return *interrupted;
                }
                // A subshell has the job list of its parent. Without operands, wait
                // ignores a job that this process cannot wait for, as POSIX requires.
                if (!had_operands) {
                    continue;
                }
                unknown_child(target.operand);
                return 127;
            }
            last_exit_status = *result;
            publish_waited_id(target.job->pgid);
            if (zsh && target.pid > 0) {
                if (auto cached = job_manager.consume_completed_pid_status(target.pid)) {
                    last_exit_status = *cached;
                }
            }
            finish_job(target.job, zsh, had_operands && target.pid < 0);
            continue;
        }

        if (auto cached = job_manager.read_pid_status(target.pid)) {
            last_exit_status = *cached;
            publish_waited_id(target.pid);
            continue;
        }

        int status = 0;
        const int options = force_completion ? 0 : WUNTRACED;
        pid_t waited = job_control_helpers::wait_for_child_event(target.pid, &status, options);
        std::optional<int> reaped;
        while (waited < 0 && errno == EINTR) {
            if (auto interrupted = dispatch_signals(true)) {
                return *interrupted;
            }
            // The dispatch can collect the status of this process.
            reaped = job_manager.read_pid_status(target.pid);
            if (reaped) {
                break;
            }
            if (auto stopped = child_trap_status()) {
                return *stopped;
            }
            waited = job_control_helpers::wait_for_child_event(target.pid, &status, options);
        }
        if (reaped) {
            last_exit_status = *reaped;
            publish_waited_id(target.pid);
            continue;
        }
        if (waited < 0) {
            if (auto cached = job_manager.read_pid_status(target.pid)) {
                last_exit_status = *cached;
                publish_waited_id(target.pid);
                continue;
            }
            unknown_child(target.operand);
            if (resolve_in_order) {
                pid_error = zsh;
                if (!rules.last_known_status) {
                    last_exit_status = 127;
                }
                continue;
            }
            return 127;
        }
        last_exit_status =
            WIFSTOPPED(status) ? 128 + WSTOPSIG(status) : exec_internal::extract_exit_code(status);
        job_manager.handle_child_status(waited, status);
        if (JobManager::keeps_waited_statuses()) {
            (void)job_manager.read_pid_status(waited);
        }
        if (auto interrupted = dispatch_signals(false)) {
            return *interrupted;
        }
        publish_waited_id(waited);
    }

    if (forgets_statuses) {
        job_manager.forget_pid_statuses(kept_status);
    }

    // Bash/POSIX define operand-less wait as successful once all waitable jobs have been
    // consumed, irrespective of the individual job statuses.
    return had_operands ? last_exit_status : 0;
}

int disown_command(const std::vector<std::string>& args) {
    if (builtin_handle_help(
            args,
            {"Usage: disown [-arh] [JOB_SPEC|PID ...]", "       disown [--all|--running] [-h]",
             "Remove jobs, or mark them to be excluded from SIGHUP.",
             "  -a, --all      Select every job", "  -r, --running  Select running jobs only",
             "  -h             Keep jobs but suppress SIGHUP"})) {
        return 0;
    }

    auto& job_manager = JobManager::instance();
    job_manager.update_job_statuses();
    if (config::uses_job_slots()) {
        job_manager.refresh_job_slots();
    }

    bool disown_all = false;
    bool running_only = false;
    bool mark_hup_only = false;
    std::vector<std::string> operands;
    const bool zsh = config::uses_job_slots();
    bool parse_options = !zsh;

    for (size_t i = 1; i < args.size(); ++i) {
        if ((parse_options || (zsh && i == 1)) && args[i] == "--") {
            parse_options = false;
            continue;
        }
        if (parse_options && (args[i] == "--all" || args[i] == "--running")) {
            if (args[i] == "--all") {
                disown_all = true;
            } else {
                running_only = true;
            }
            continue;
        }
        if (parse_options && args[i].size() > 1 && args[i][0] == '-') {
            bool valid = true;
            for (size_t j = 1; j < args[i].size(); ++j) {
                switch (args[i][j]) {
                    case 'a':
                        disown_all = true;
                        break;
                    case 'r':
                        running_only = true;
                        break;
                    case 'h':
                        mark_hup_only = true;
                        break;
                    default:
                        valid = false;
                        break;
                }
            }
            if (!valid) {
                print_error({ErrorType::INVALID_ARGUMENT,
                             "disown",
                             "invalid option: " + args[i],
                             {"Usage: disown [-arh] [JOB_SPEC|PID ...]"}});
                return 2;
            }
            continue;
        }
        operands.push_back(args[i]);
    }

    std::vector<std::shared_ptr<JobControlJob>> targets;
    std::unordered_set<int> target_ids;
    auto add_target = [&](const std::shared_ptr<JobControlJob>& job) {
        if (job && target_ids.insert(job->job_id).second) {
            targets.push_back(job);
        }
    };

    bool resolution_error = false;
    if (disown_all || (running_only && operands.empty())) {
        for (const auto& job : job_manager.get_all_jobs()) {
            if (!running_only || job->state.load(std::memory_order_relaxed) == JobState::RUNNING) {
                add_target(job);
            }
        }
    } else if (!operands.empty()) {
        // Keep %+ and %- fixed while each successful Zsh operand hides its job.
        for (const auto& operand : operands) {
            auto resolved = job_control_helpers::resolve_control_job_target(
                {"disown", operand}, job_manager, target_ids);
            if (!resolved) {
                resolution_error = true;
                if (zsh) {
                    break;
                }
                continue;
            }
            if (!running_only ||
                resolved->job->state.load(std::memory_order_relaxed) == JobState::RUNNING) {
                add_target(resolved->job);
            }
        }
        if (resolution_error && (!zsh || targets.empty())) {
            return zsh ? 127 : 1;
        }
    } else {
        auto resolved = job_control_helpers::resolve_control_job_target({"disown"}, job_manager);
        if (!resolved) {
            return 1;
        }
        add_target(resolved->job);
    }

    if (targets.empty()) {
        if (disown_all || running_only) {
            return 0;
        }
        print_error({ErrorType::INVALID_ARGUMENT,
                     "disown",
                     "no current job",
                     {"Use 'jobs' to identify targets"}});
        return 1;
    }

    for (const auto& job : targets) {
        if (mark_hup_only) {
            job->hup_protected = true;
            continue;
        }

        if (zsh) {
            if (job->stopped()) {
                if (shell && shell->get_shell_option(ShellOption::AutoContinue)) {
                    if (!job_control_helpers::resume_in_background(job_manager, job, "disown")) {
                        return 1;
                    }
                } else {
                    print_error({ErrorType::UNKNOWN_ERROR,
                                 "disown",
                                 "warning: job is suspended, use `kill -CONT -" +
                                     std::to_string(job->pgid) + "' to resume",
                                 {}});
                }
            }
            job_manager.disown_processes(job->pids);
        }
        const int job_id = job->job_id;
        const pid_t pgid = job->pgid;
        job_manager.remove_job(job_id);
        if (pgid > 0 && shell && shell->executor) {
            shell->executor->remove_job_by_pgid(pgid);
        }
    }

    return resolution_error ? 127 : 0;
}

namespace {

bool is_blank(const std::string& value) {
    return std::all_of(value.begin(), value.end(),
                       [](unsigned char ch) { return std::isspace(ch); });
}

std::string normalize_name(const std::vector<std::string>& args) {
    if (args.size() < 3) {
        return {};
    }
    return string_utils::join_strings(args, " ", 2);
}

std::string kill_signal_list_text() {
    std::ostringstream out;
    const auto& signals = SignalHandler::available_signals();
    bool first = true;
    for (const auto& signal : signals) {
        if (signal.name == nullptr || signal.signal <= 0) {
            continue;
        }
        if (!first) {
            out << ' ';
        }
        first = false;
        out << SignalHandler::signal_to_name(signal.signal, true);
    }
    return out.str();
}

}  // namespace

std::string kill_signal_table_text() {
    const auto names = SignalHandler::trap_signal_names();
    const std::map<int, std::string> signals(names.begin(), names.end());
    std::ostringstream out;
    size_t column = 0;
    for (const auto& [number, name] : signals) {
        if (number > 0) {
            out << std::setw(2) << number << ") SIG" << name << (++column % 5 == 0 ? '\n' : '\t');
        }
    }
    if (column % 5 != 0) {
        out << '\n';
    }
    return out.str();
}

int jobname_command(const std::vector<std::string>& args) {
    if (builtin_handle_help(
            args, {"Usage: jobname JOB_SPEC NEW_NAME", "       jobname JOB_SPEC [-c|--clear]",
                   "Assign a temporary display name to a job, or clear it."})) {
        return 0;
    }

    if (args.size() < 3) {
        print_error({ErrorType::INVALID_ARGUMENT,
                     "jobname",
                     "missing job spec or new name",
                     {"Usage: jobname JOB_SPEC NEW_NAME", "       jobname JOB_SPEC [-c|--clear]"}});
        return 1;
    }

    auto& job_manager = JobManager::instance();
    job_manager.update_job_statuses();

    std::vector<std::string> resolve_args = {"jobname", args[1]};
    auto resolved = job_control_helpers::resolve_control_job_target(resolve_args, job_manager);
    if (!resolved) {
        return 1;
    }

    auto job = resolved->job;
    if (!job) {
        print_error({ErrorType::INVALID_ARGUMENT,
                     "jobname",
                     args[1] + ": no such job",
                     {"Use 'jobs' to list available jobs"}});
        return 1;
    }

    const bool clear_name = args.size() == 3 && (args[2] == "--clear" || args[2] == "-c");

    if (clear_name) {
        job->set_custom_name({});
    } else {
        std::string new_name = normalize_name(args);
        if (new_name.empty() || is_blank(new_name)) {
            print_error({ErrorType::INVALID_ARGUMENT,
                         "jobname",
                         "new name cannot be empty",
                         {"Provide the desired display name after the job spec"}});
            return 1;
        }

        job->set_custom_name(prompt::caret_notation(new_name, false));
    }
    std::cout << "[" << job->job_id << "] => " << job->display_command() << '\n';
    return 0;
}

int send_kill_target(int signal, const std::string& target, bool require_group) {
    auto& manager = JobManager::instance();
    std::shared_ptr<JobControlJob> job;
    if (auto pid = job_control_helpers::parse_pid_specifier(target)) {
        if (kill(*pid, signal) < 0) {
            print_error_errno({ErrorType::RUNTIME_ERROR, "kill", "kill", {}});
            return 1;
        }
        job = manager.get_job_by_pid_or_pgid(*pid);
    } else {
        const auto resolved =
            job_control_helpers::resolve_control_job_target({"kill", target}, manager);
        if (!resolved) {
            return 2;
        }
        job = resolved->job;
        if (job && !signal_job_processes(job, signal, require_group)) {
            print_error_errno({ErrorType::RUNTIME_ERROR, "kill", "signal job", {}});
            return 1;
        }
    }
    if (job) {
        if (signal == SIGSTOP || signal == SIGTSTP || signal == SIGTTIN || signal == SIGTTOU) {
            job->state.store(JobState::STOPPED, std::memory_order_relaxed);
            job->stop_signal = signal;
        } else if (signal == SIGCONT) {
            job->mark_running();
        }
    }
    return 0;
}

int kill_command(const std::vector<std::string>& args) {
    auto run = [&]() -> int {
        static const std::vector<std::string> usage_lines = {
            "Usage: kill [-s SIGNAL|-n SIGNUM|-SIGNAL] ID ...",
            "       kill -l [SIGNAL | EXIT_STATUS]",
            "Send a signal to processes or jobs.",
            "  -s SIGNAL  Specify a signal by name or number",
            "  -n SIGNUM  Specify a signal number",
            "  -SIGNAL    Specify a signal by name or number",
            "  -l          List signals or translate a signal operand"};
        if (builtin_handle_help(args, usage_lines)) {
            return 0;
        }
        if (args.size() < 2) {
            print_error({ErrorType::INVALID_ARGUMENT,
                         "kill",
                         "no targets specified",
                         {"Usage: kill [-s SIGNAL|-n SIGNUM|-SIGNAL] ID ..."}});
            return 2;
        }

        int signal = SIGTERM;
        size_t start_index = 1;

        const bool zsh = config::uses_job_slots();

        if (!args[1].empty() && args[1][0] == '-') {
            const bool table = args[1] == "-L" && !config::is_posix_mode() && !zsh;
            if (table || args[1] == "-l") {
                size_t first_operand = 2;
                while (first_operand < args.size() &&
                       (args[first_operand] == "-l" || args[first_operand] == "-L")) {
                    ++first_operand;
                }
                if (first_operand == args.size()) {
                    std::cout << (table || config::dialect_policy().builtin.signal_table
                                      ? kill_signal_table_text()
                                      : kill_signal_list_text() + '\n');
                    return 0;
                }
                // POSIX: kill -l N names the signal for a number or an exit status
                // above 128, and kill -l NAME prints its number.
                int status = 0;
                for (size_t i = first_operand; i < args.size(); ++i) {
                    const std::string& operand = args[i];
                    int number = 0;
                    if (numeric_utils::parse_int_strict(operand, number)) {
                        if (zsh && number >= 0) {
                            const int code = number & 127;
                            if (code == 0) {
                                std::cout << operand << '\n';
                            } else if (code == 127) {
                                std::cout << "0" << '\n';
                            } else {
                                std::cout << SignalHandler::signal_to_name(code, true) << '\n';
                            }
                            continue;
                        }
                        if (number == 0) {
                            std::cout << "EXIT\n";
                            continue;
                        }
                        number = number > 128 ? number - 128 : number;
                        if (SignalHandler::is_valid_signal(number)) {
                            std::cout << SignalHandler::signal_to_name(number, true) << '\n';
                            continue;
                        }
                    } else if (!operand.empty() &&
                               (!zsh || operand.compare(0, 3, "SIG") == 0 ||
                                string_utils::to_lower_copy(operand).rfind("sig", 0) != 0) &&
                               (number = job_control_helpers::parse_signal(operand)) > 0) {
                        std::cout << number << '\n';
                        continue;
                    }
                    print_error({ErrorType::INVALID_ARGUMENT,
                                 "kill",
                                 "invalid signal specification: " + operand,
                                 {}});
                    status = zsh ? status + 1 : 1;
                }
                return status;
            }
            if (args[1] == "--") {
                start_index = 2;
            } else {
                std::string signal_str;
                if (args[1] == "-s" || args[1] == "-n") {
                    if (args.size() < 3) {
                        print_error({ErrorType::INVALID_ARGUMENT, "kill",
                                     args[1] + " requires a signal", usage_lines});
                        return config::dialect_policy().builtin.job_error_status_one ? 1 : 2;
                    }
                    signal_str = args[2];
                    start_index = 3;
                } else {
                    signal_str = args[1].substr(1);
                    start_index = 2;
                }

                if (args[1] == "-n" &&
                    !std::all_of(signal_str.begin(), signal_str.end(),
                                 [](unsigned char ch) { return std::isdigit(ch) != 0; })) {
                    print_error({ErrorType::INVALID_ARGUMENT,
                                 "kill",
                                 "invalid signal number: " + signal_str,
                                 {"Use -l to list valid signals"}});
                    return 1;
                }

                if (zsh && signal_str.empty()) {
                    signal = -1;
                } else {
                    if (zsh && signal_str == "SIG0") {
                        signal_str.erase(0, 3);
                    }
                    signal = job_control_helpers::parse_signal(signal_str);
                }
                if (signal == -1) {
                    print_error({ErrorType::INVALID_ARGUMENT,
                                 "kill",
                                 "invalid signal: " + signal_str,
                                 {"Use -l to list valid signals"}});
                    return 1;
                }
                // "--" may also follow the signal, as in kill -s TERM -- PID.
                if (start_index < args.size() && args[start_index] == "--") {
                    ++start_index;
                }
            }
        }

        if (start_index >= args.size()) {
            print_error({ErrorType::INVALID_ARGUMENT,
                         "kill",
                         "no targets specified",
                         {"Usage: kill [-s SIGNAL|-n SIGNUM|-SIGNAL] ID ..."}});
            return 2;
        }

        JobManager::instance().update_job_statuses();
        bool had_error = false;
        for (size_t i = start_index; i < args.size(); ++i) {
            if (send_kill_target(signal, args[i]) != 0) {
                had_error = true;
            }
        }
        return had_error ? 1 : 0;
    };

    try {
        return run();
    } catch (...) {
        print_error({ErrorType::INVALID_ARGUMENT, "kill", "unable to process arguments", {}});
        return 1;
    }
}
