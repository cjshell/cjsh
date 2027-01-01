/*
  job_control.cpp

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

#include "job_control.h"
#include "dialect_jobs.h"

#include "cjsh_filesystem.h"
#include "exec.h"
#include "exec_internal.h"
#include "isocline.h"
#include "numeric_utils.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"
#include "signal_handler.h"
#include "string_utils.h"
#include "wait_status_utils.h"

#include <sys/select.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

#include "error_out.h"

// Manage job lookup, notifications, and statuses retained for wait.
// Execution and job control update the same records.
namespace {

// let the editor place notifications around active input when possible. stderr
// remains the fallback for noninteractive use or an unavailable notification queue.
void print_job_notification(const std::string& message) {
    if (config::interactive_mode && isatty(STDERR_FILENO) &&
        ic_queue_notification(message.c_str())) {
        return;
    }
    std::cerr << '\n' << message;
}

std::string signal_status_message(int signal_number) {
    std::string signal_name = SignalHandler::signal_to_name(signal_number);
    std::string description = "Terminated by signal " + std::to_string(signal_number);

    for (const auto& signal : SignalHandler::available_signals()) {
        if (signal.signal == signal_number && signal.description != nullptr) {
            description = signal.description;
            break;
        }
    }

    const size_t context_start = description.find(" (");
    if (context_start != std::string::npos) {
        (void)description.erase(context_start);
    }
    if (!signal_name.empty() && signal_name != std::to_string(signal_number)) {
        description += " (" + signal_name + ")";
    }
    return description;
}

enum class JobMatchKind : uint8_t {
    None,
    Exact,
    Prefix
};

JobMatchKind job_command_match_kind(const std::shared_ptr<JobControlJob>& job,
                                    const std::string& spec) {
    if (spec.empty()) {
        return JobMatchKind::None;
    }

    const auto& comparison_source = job->has_custom_name() ? job->custom_name : job->command;
    const auto trimmed_command = string_utils::trim_ascii_whitespace_copy(comparison_source);
    if (trimmed_command.empty()) {
        return JobMatchKind::None;
    }

    const std::string_view spec_view(spec);
    if (trimmed_command == spec_view) {
        return JobMatchKind::Exact;
    }

    const auto first_space = trimmed_command.find_first_of(" \t");
    std::string_view command_word(trimmed_command);
    if (first_space != std::string::npos) {
        command_word = command_word.substr(0, first_space);
    }

    if (command_word == spec_view) {
        return JobMatchKind::Exact;
    }

    if (command_word.rfind(spec_view, 0) == 0) {
        return JobMatchKind::Prefix;
    }

    return JobMatchKind::None;
}

// share jobspec policy across control builtins. absent operands use the current
// job with a newest-job fallback; explicit operands must resolve unambiguously.
std::shared_ptr<JobControlJob> find_job_by_command(const std::string& spec, JobManager& job_manager,
                                                   bool& ambiguous) {
    ambiguous = false;
    std::shared_ptr<JobControlJob> exact_match;
    std::vector<std::shared_ptr<JobControlJob>> prefix_matches;

    const auto jobs = job_manager.get_all_jobs();
    for (const auto& job : jobs) {
        switch (job_command_match_kind(job, spec)) {
            case JobMatchKind::Exact:
                if (exact_match) {
                    ambiguous = true;
                    return nullptr;
                }
                exact_match = job;
                break;
            case JobMatchKind::Prefix:
                prefix_matches.push_back(job);
                break;
            case JobMatchKind::None:
                break;
        }
    }

    if (exact_match) {
        return exact_match;
    }

    if (prefix_matches.size() == 1) {
        return prefix_matches.front();
    }

    if (!prefix_matches.empty()) {
        ambiguous = true;
    }

    return nullptr;
}

// A Zsh name selects the newest match. Only a percent sign introduces a job number.
std::shared_ptr<JobControlJob> resolve_latest_job(std::string_view spec, JobManager& manager,
                                                  const std::unordered_set<int>& hidden) {
    const bool marked = !spec.empty() && spec.front() == '%';
    if (marked) {
        spec.remove_prefix(1);
        const auto by_id = [&](int id) {
            return hidden.count(id) == 0 ? manager.get_job(id) : nullptr;
        };
        if (spec.empty() || spec.front() == '%' || spec.front() == '+') {
            return by_id(manager.get_current_job());
        }
        if (spec.front() == '-') {
            return by_id(manager.get_previous_job());
        }
        const auto digits = spec.substr(0, spec.find_first_not_of("0123456789"));
        if (!digits.empty()) {
            int id = 0;
            return numeric_utils::parse_int_strict(digits, id) ? by_id(id) : nullptr;
        }
    }

    const bool substring = marked && !spec.empty() && spec.front() == '?';
    if (substring) {
        spec.remove_prefix(1);
    }
    const auto jobs = manager.get_all_jobs();
    for (auto it = jobs.rbegin(); it != jobs.rend(); ++it) {
        const auto& job = *it;
        if (hidden.count(job->job_id) == 0) {
            const auto position = job->display_command().find(spec);
            if (position == 0 || (substring && position != std::string::npos)) {
                return job;
            }
        }
    }
    return nullptr;
}

std::shared_ptr<JobControlJob> resolve_job_argument(const std::vector<std::string>& args,
                                                    JobManager& job_manager, int& job_id_out) {
    job_id_out = job_manager.get_current_job();

    if (args.size() <= 1) {
        auto job = job_manager.get_job(job_id_out);
        if (job) {
            return job;
        }

        const auto jobs = job_manager.get_all_jobs();
        if (config::uses_job_slots() || jobs.empty()) {
            print_error({ErrorType::UNKNOWN_ERROR, args[0], "no current job", {}});
            return nullptr;
        }

        auto fallback = jobs.back();
        job_id_out = fallback->job_id;
        job_manager.set_current_job(job_id_out);
        return fallback;
    }

    const std::string& original_spec = args[1];

    std::string job_spec = string_utils::trim_ascii_whitespace_copy(original_spec);

    if (job_spec.empty()) {
        print_error({ErrorType::INVALID_ARGUMENT,
                     args[0],
                     original_spec + ": no such job",
                     {"Use 'jobs' to list available jobs"}});
        return nullptr;
    }

    auto resolve_relative_job = [&](char marker) -> std::shared_ptr<JobControlJob> {
        int target_id =
            marker == '+' ? job_manager.get_current_job() : job_manager.get_previous_job();
        // As in Bash, %- also names the only job.
        if (marker == '-' && target_id < 0 && !config::is_posix_mode()) {
            target_id = job_manager.get_current_job();
        }
        if (target_id < 0) {
            print_error(
                {ErrorType::INVALID_ARGUMENT,
                 args[0],
                 original_spec + (marker == '+' ? ": current job not set" : ": no previous job"),
                 {"Use 'jobs' to list available jobs"}});
            return nullptr;
        }

        auto job = job_manager.get_job(target_id);
        if (!job) {
            print_error({ErrorType::INVALID_ARGUMENT,
                         args[0],
                         original_spec + ": no such job",
                         {"Use 'jobs' to list available jobs"}});
            return nullptr;
        }

        job_id_out = job->job_id;
        return job;
    };

    const bool explicit_jobspec = job_spec[0] == '%';
    if (explicit_jobspec) {
        (void)job_spec.erase(0, 1);
    }

    if ((explicit_jobspec && (job_spec.empty() || job_spec == "%" || job_spec == "+")) ||
        (!explicit_jobspec && job_spec == "+")) {
        return resolve_relative_job('+');
    }
    if (job_spec == "-") {
        return resolve_relative_job('-');
    }

    int parsed_value = 0;
    if (numeric_utils::parse_int_strict(job_spec, parsed_value) && parsed_value > 0) {
        auto job = job_manager.get_job(parsed_value);
        if (job) {
            job_id_out = parsed_value;
            return job;
        }

        // a leading '%' makes a number unambiguously a job id. bare numbers may
        // also identify a process or process-group leader for control builtins.
        if (!explicit_jobspec) {
            auto job_by_pid = job_manager.get_job_by_pid_or_pgid(static_cast<pid_t>(parsed_value));
            if (job_by_pid) {
                job_id_out = job_by_pid->job_id;
                return job_by_pid;
            }
        }
    }

    const auto* rules = config::active_profile().jobs;
    const auto matches = rules ? rules->matches : nullptr;
    if (matches || (!job_spec.empty() && job_spec[0] == '?')) {
        const std::string needle = job_spec.substr(1);
        std::shared_ptr<JobControlJob> match;
        if (matches || !needle.empty()) {
            for (const auto& candidate : job_manager.get_all_jobs()) {
                if (matches ? !matches(*candidate, job_spec)
                            : candidate->display_command().find(needle) == std::string::npos) {
                    continue;
                }
                if (match) {
                    print_error({ErrorType::INVALID_ARGUMENT,
                                 args[0],
                                 original_spec + ": multiple jobs match command",
                                 {"Use job id or PID to disambiguate"}});
                    return nullptr;
                }
                match = candidate;
            }
        }
        if (match) {
            job_id_out = match->job_id;
            return match;
        }
    }

    bool ambiguous = false;
    auto job = matches ? nullptr : find_job_by_command(job_spec, job_manager, ambiguous);
    if (job) {
        job_id_out = job->job_id;
        return job;
    }

    if (ambiguous) {
        print_error({ErrorType::INVALID_ARGUMENT,
                     args[0],
                     original_spec + ": multiple jobs match command",
                     {"Use job id or PID to disambiguate"}});
    } else {
        print_error({ErrorType::INVALID_ARGUMENT,
                     args[0],
                     original_spec + ": no such job",
                     {"Use 'jobs' to list available jobs"}});
    }

    return nullptr;
}

}  // namespace

namespace job_control_helpers {

int parse_signal(const std::string& signal_str) {
    if (signal_str.empty()) {
        return SIGTERM;
    }

    int resolved = SignalHandler::name_to_signal(signal_str);
    if (resolved == 0) {
        // POSIX allows signal 0 as a special case for error checking.
        return 0;
    }

    if (resolved > 0 && SignalHandler::is_valid_signal(resolved)) {
        return resolved;
    }

    return -1;
}

std::optional<ResolvedJob> resolve_control_job_target(const std::vector<std::string>& args,
                                                      JobManager& job_manager,
                                                      const std::unordered_set<int>& hidden) {
    if (config::uses_job_slots() && args.size() > 1) {
        auto job = resolve_latest_job(args[1], job_manager, hidden);
        if (!job) {
            std::string_view spec = args[1];
            std::string message;
            if (!spec.empty() && spec.front() == '%') {
                spec.remove_prefix(1);
                if (spec.empty() || spec.front() == '%' || spec.front() == '+') {
                    message = "no current job";
                } else if (spec.front() == '-') {
                    message = "no previous job";
                } else if (spec.front() >= '0' && spec.front() <= '9') {
                    message = args[1] + ": no such job";
                }
            }
            if (message.empty()) {
                message = "job not found: " + std::string(spec);
            }
            print_error({ErrorType::UNKNOWN_ERROR, args[0], message, {}});
            return std::nullopt;
        }
        return ResolvedJob{job->job_id, job};
    }
    int job_id = job_manager.get_current_job();
    auto job = resolve_job_argument(args, job_manager, job_id);
    if (!job) {
        return std::nullopt;
    }
    return ResolvedJob{job->job_id, job};
}

bool child_trap_stops_wait(int* trapped_signal) {
    if (trapped_signal == nullptr || !SignalHandler::child_trap_pending()) {
        return false;
    }
    if (config::is_posix_mode()) {
        *trapped_signal = SIGCHLD;
        return true;
    }
    SignalHandler::run_pending_child_trap();
    return cjsh_env::exit_requested();
}

pid_t wait_for_child_event(pid_t target, int* status, int options) {
    static const auto signals = [] {
        std::vector<int> numbers;
        for (const auto& signal : SignalHandler::available_signals()) {
            if (signal.can_trap) {
                numbers.push_back(signal.signal);
            }
        }
        return numbers;
    }();

    pid_t waited = -1;
    int wait_error = EINTR;
    {
        const SignalMask mask(signals);
        if (!SignalHandler::has_pending_signals()) {
            const pid_t ready = waitpid(target, status, options | WNOHANG);
            if (ready != 0) {
                waited = ready;
                wait_error = errno;
                if (ready > 0) {
                    SignalHandler::note_child_ended();
                }
            } else {
                // Some forked shells use the default SIGCHLD action and need the timeout.
                const timespec interval{0, 10'000'000};
                if (pselect(0, nullptr, nullptr, nullptr, &interval, mask.previous_mask()) < 0) {
                    wait_error = errno;
                }
            }
        }
    }
    errno = wait_error;
    return waited;
}

// wait using aggregate job state rather than assuming the last waitpid result is
// the pipeline result. stop policy belongs to the caller, and terminal ownership
// must already have been arranged by a foreground-control caller when needed.
std::optional<int> wait_for_job(const std::shared_ptr<JobControlJob>& job, JobManager& job_manager,
                                bool return_on_stop, pid_t* status_pid, int* trapped_signal) {
    if (!job) {
        return std::nullopt;
    }

    auto current_result = [&]() -> std::optional<int> {
        const JobState state = job->state.load(std::memory_order_relaxed);
        if (state == JobState::DONE || state == JobState::TERMINATED) {
            if (status_pid != nullptr) {
                *status_pid = job->last_pid;
            }
            return job->exit_status;
        }
        if (return_on_stop && state == JobState::STOPPED) {
            return 128 + (job->stop_signal > 0 ? job->stop_signal : SIGTSTP);
        }
        return std::nullopt;
    };

    if (auto ready = current_result()) {
        return ready;
    }

    const auto dispatch_signals = [&](bool reap_children) {
        // wait returns first. The trap action then sees the status of wait.
        const TrapHold hold;
        const SignalProcessingResult pending =
            shell ? shell->process_pending_signals(reap_children) : SignalProcessingResult{};
        if (trapped_signal != nullptr && !pending.trapped_signals.empty()) {
            *trapped_signal = pending.trapped_signals.back();
            return true;
        }
        return cjsh_env::exit_requested();
    };

    for (;;) {
        if (job->remaining_pids.empty()) {
            return current_result();
        }

        // without monitor-mode grouping, wait for tracked pids individually rather
        // than accidentally waiting for the shell's own process group.
        const pid_t target = job->process_group ? -job->pgid : *job->remaining_pids.begin();
        int status = 0;
        const int options = WUNTRACED | WCONTINUED;
        const pid_t pid = trapped_signal != nullptr
                              ? wait_for_child_event(target, &status, options)
                              : SignalHandler::wait_for_foreground_child(target, &status, options);
        if (pid < 0) {
            if (errno == EINTR) {
                if (dispatch_signals(true)) {
                    return std::nullopt;
                }
                if (auto ready = current_result()) {
                    return ready;
                }
                if (child_trap_stops_wait(trapped_signal)) {
                    return std::nullopt;
                }
                continue;
            }
            if (errno == ECHILD) {
                // another safe-point reaper may already have published completion.
                // consult the shared job state before treating this as unavailable.
                job_manager.update_job_statuses();
                if (auto ready = current_result()) {
                    return ready;
                }
                return std::nullopt;
            }
            return std::nullopt;
        }

        // Apply each wait report once to the shared job record.
        job_manager.handle_child_status(pid, status);
        if (status_pid != nullptr && (WIFEXITED(status) || WIFSIGNALED(status))) {
            *status_pid = pid;
        }
        if (trapped_signal != nullptr && dispatch_signals(false)) {
            return std::nullopt;
        }
        if (auto ready = current_result()) {
            return ready;
        }
        if (child_trap_stops_wait(trapped_signal)) {
            return std::nullopt;
        }
    }
}

std::optional<pid_t> parse_pid_specifier(const std::string& target) {
    int parsed_value = 0;
    if (!numeric_utils::parse_int_strict(target, parsed_value)) {
        return std::nullopt;
    }
    return static_cast<pid_t>(parsed_value);
}

}  // namespace job_control_helpers

namespace job_utils {

ExitErrorResult make_exit_error_result(const std::string& command, int exit_code,
                                       const std::string& success_message,
                                       const std::string& failure_prefix) {
    ExitErrorResult result{ErrorType::RUNTIME_ERROR, success_message};
    if (exit_code == 0) {
        return result;
    }
    result.message = failure_prefix + std::to_string(exit_code);
    if (exit_code == 127) {
        if (!cjsh_filesystem::command_exists(command)) {
            result.type = ErrorType::COMMAND_NOT_FOUND;
            // The child printed the diagnostic and its suggestions. A missing command
            // with no message counts as reported, so the parent needs no suggestions.
            result.message.clear();
            return result;
        }
    } else if (exit_code == 126) {
        result.type = ErrorType::PERMISSION_DENIED;
    }
    return result;
}

// classify whether a command can still inherit terminal input. this is redirection
// metadata, not evidence that the process is currently blocked in a read.
bool command_consumes_terminal_stdin(const Command& cmd) {
    return !cmd.redirects_fd(STDIN_FILENO);
}

}  // namespace job_utils

// retain launch order and the last pipeline pid even after children exit. the
// remaining and stopped sets track aggregate lifecycle independently of that order.
JobControlJob::JobControlJob(int id, pid_t group_id, const std::vector<pid_t>& process_ids,
                             const std::string& cmd, bool is_background, bool has_process_group)
    : job_id(id),
      pgid(group_id),
      pids(process_ids),
      remaining_pids(process_ids.begin(), process_ids.end()),
      last_pid(process_ids.empty() ? -1 : process_ids.back()),
      command(cmd),
      command_name(cmd),
      pipeline_statuses(process_ids.size(), -1),
      background(is_background),
      process_group(has_process_group) {
}

int JobControlJob::StageSignal::number() const {
    if (WIFSTOPPED(wait_status)) {
        return WSTOPSIG(wait_status);
    }
    return WIFSIGNALED(wait_status) ? WTERMSIG(wait_status) : 0;
}

void JobControlJob::mark_running() {
    state.store(JobState::RUNNING, std::memory_order_relaxed);
    stopped_pids.clear();
    resumed_by_wait = false;
    for (size_t i = 0; i < stage_signals.size(); ++i) {
        if (remaining_pids.count(pids[i]) != 0) {
            stage_signals[i] = {};
        }
    }
    stop_signal = 0;
    stop_notified.store(false, std::memory_order_relaxed);
}

void JobControlJob::record_wait_status(pid_t pid, int wait_status) {
    const auto position = std::find(pids.begin(), pids.end(), pid);
    if (position == pids.end()) {
        return;
    }
    const size_t index = static_cast<size_t>(std::distance(pids.begin(), position));
    if (WIFSTOPPED(wait_status) || WIFSIGNALED(wait_status)) {
        stage_signals.resize(pids.size());
        stage_signals[index].wait_status = wait_status;
    } else if (!stage_signals.empty()) {
        stage_signals[index] = {};
    }
    if (WIFSTOPPED(wait_status)) {
        stopped_pids.insert(pid);
        stop_signal = WSTOPSIG(wait_status);
        status = wait_status;
    } else if (WIFCONTINUED(wait_status)) {
        stopped_pids.erase(pid);
        stop_signal = 0;
        state.store(JobState::RUNNING, std::memory_order_relaxed);
        stop_notified.store(false, std::memory_order_relaxed);
        return;
    } else if (WIFEXITED(wait_status) || WIFSIGNALED(wait_status)) {
        status = wait_status;
        pipeline_statuses[index] = exec_internal::extract_exit_code(wait_status);
        if (pid == last_pid || last_pid <= 0) {
            last_status = wait_status;
            termination_signal = WIFSIGNALED(wait_status) ? WTERMSIG(wait_status) : 0;
            exit_status = exec_internal::extract_exit_code(wait_status);
        }
        stopped_pids.erase(pid);
        remaining_pids.erase(pid);
    } else {
        return;
    }

    if (remaining_pids.empty()) {
        if (pipefail) {
            for (int stage_status : pipeline_statuses) {
                if (stage_status > 0) {
                    exit_status = stage_status;
                }
            }
        }
        state.store(termination_signal == 0 ? JobState::DONE : JobState::TERMINATED,
                    std::memory_order_relaxed);
    } else if (stopped_pids.size() >= remaining_pids.size()) {
        state.store(JobState::STOPPED, std::memory_order_relaxed);
    } else {
        state.store(JobState::RUNNING, std::memory_order_relaxed);
    }
}

// the executor keeps its own record of each job. drop that record too, or the
// executor table grows by one entry for each finished background job.
std::string JobManager::job_state_text(const JobControlJob& job) {
    switch (job.state.load(std::memory_order_relaxed)) {
        case JobState::RUNNING:
            return "Running";
        case JobState::STOPPED:
            return "Stopped";
        case JobState::TERMINATED:
            return wait_status_utils::signal_text(job.termination_signal);
        case JobState::DONE:
            break;
    }
    // As in Bash, the text describes the last stage. pipefail changes only the status of wait.
    const int last_stage = exec_internal::extract_exit_code(job.last_status);
    if (last_stage == 0) {
        return "Done";
    }
    const std::string code = std::to_string(last_stage);
    return config::is_posix_mode() ? "Done(" + code + ")" : "Exit " + code;
}

// The line that the jobs utility prints for a job. POSIX requires the format without -l for
// a job notice, and Bash prints its notices in the format of its jobs builtin.
std::string JobManager::job_line(const JobControlJob& job, bool long_format, bool group_id) const {
    if (job.pids.empty()) {
        return {};
    }
    if (config::active_profile().jobs) {
        return config::active_profile().jobs->format(*this, job, long_format, group_id,
                                                     JobNotice::List);
    }
    const char mark = job.job_id == current_job ? '+' : job.job_id == previous_job ? '-' : ' ';
    const std::string state_text = job_state_text(job);
    const pid_t leader = job.process_group ? job.pgid : job.pids.front();
    std::ostringstream line;
    line << '[' << job.job_id << ']';
    if (config::is_posix_mode()) {
        line << ' ' << mark << ' ';
        if (long_format) {
            line << leader << ' ';
        }
        line << state_text << ' ' << job.display_command();
    } else {
        line << mark << ' ';
        if (long_format) {
            line << leader;
        }
        const bool running = job.state.load(std::memory_order_relaxed) == JobState::RUNNING;
        line << ' ' << std::setw(26) << std::left << state_text << ' ' << job.display_command()
             << (running && job.background ? " &" : "");
    }
    line << '\n';
    return line.str();
}

bool JobManager::monitored_notices() {
    const auto* profile = config::active_profile().jobs;
    const auto* owner = instance().shell;
    return profile && profile->notify_monitored_scripts && owner && owner->is_job_control_enabled();
}

bool JobManager::report_signal(int wait_status) {
    const auto* profile = config::active_profile().jobs;
    if (!profile || !profile->report_signal) {
        return false;
    }
    profile->report_signal(wait_status);
    return true;
}

void JobManager::report_stage_signals(const JobControlJob& job, bool include_last) {
    const size_t skip = include_last ? 0 : 1;
    for (size_t index = 0; index + skip < job.stage_signals.size(); ++index) {
        const int status = job.stage_signals[index].wait_status;
        if (WIFSIGNALED(status)) {
            (void)report_signal(status);
        }
    }
}

void JobManager::retain_waited_job(int job_id, bool report_signals) {
    const auto job = get_job(job_id);
    if (job && waited_jobs.emplace(job_id, WaitedJob{config::shell_dialect(), job}).second &&
        report_signals) {
        report_stage_signals(*job, true);
    }
}

void JobManager::prepare_job_slot() {
    if (waited_jobs.empty()) {
        return;
    }
    // A foreground command also needs one slot. Preserve the other results for jobs and wait.
    int id = has_subshell_slot() ? 2 : 1;
    while (jobs.count(id) && !waited_jobs.count(id)) {
        ++id;
    }
    if (waited_jobs.count(id)) {
        remove_finished_job(id);
    }
}

// A repeated wait can see the completed job only in the dialect that retained it.
// A new process can reuse its slot even while another dialect hides the result.
void JobManager::select_waited_jobs(config::ShellDialect target) {
    bool changed = false;
    for (const auto& [id, saved] : waited_jobs) {
        if (saved.dialect == target) {
            changed |= jobs.emplace(id, saved.job).second;
        } else if (jobs.erase(id)) {
            changed = true;
            if (shell && shell->executor) {
                shell->executor->remove_job_by_pgid(saved.job->pgid);
            }
        }
    }
    if (changed) {
        current_job = previous_job = -1;
        fill_job_marks();
    }
}

void JobManager::remove_finished_job(int job_id) {
    auto it = jobs.find(job_id);
    if (it != jobs.end() && shell && shell->executor) {
        shell->executor->remove_job_by_pgid(it->second->pgid);
    }
    remove_job(job_id);
}

JobManager& JobManager::instance() {
    static JobManager instance;
    return instance;
}

int JobManager::add_job(pid_t pgid, const std::vector<pid_t>& pids, const std::string& command,
                        bool background, bool, bool process_group) {
    return add_job(
        std::make_shared<JobControlJob>(0, pgid, pids, command, background, process_group),
        command);
}

int JobManager::next_job_id() const {
    int job_id = has_subshell_slot() ? 2 : 1;
    const auto* profile = config::active_profile().jobs;
    if (profile && (profile->use_slots || profile->reuse_numbers)) {
        while (jobs.count(job_id) != 0 || (profile->use_slots && shell &&
                                           shell->dialect_state.foreground_jobs.count(job_id))) {
            ++job_id;
        }
        return job_id;
    }
    // Bash chooses the number after the largest one in use.
    for (const auto& entry : jobs) {
        job_id = std::max(job_id, entry.first + 1);
    }
    return job_id;
}

int JobManager::add_job(const std::shared_ptr<JobControlJob>& job, const std::string& command) {
    const int job_id = next_job_id();
    job->job_id = job_id;
    job->sequence = ++next_sequence;
    job->command = command;
    if (config::uses_job_slots()) {
        job->directory = cjsh_filesystem::safe_current_directory();
    }
    (void)waited_jobs.erase(job_id);
    jobs[job_id] = job;
    if (config::uses_job_slots() && shell) {
        if (shell->dialect_state.update_job_marks && job->background) {
            const auto current = get_job(current_job);
            const auto previous = get_job(previous_job);
            if (!current || !current->stopped()) {
                current_job = job_id;
                previous_job = highest_job_slot(job_id);
            } else if (!previous || !previous->stopped()) {
                previous_job = job_id;
            }
        }
    } else {
        update_current_previous(job_id);
    }
    return job_id;
}

void JobManager::remove_job(int job_id) {
    const bool reserved = job_id == 1 && has_subshell_slot();
    if (!reserved) {
        (void)waited_jobs.erase(job_id);
    }
    auto it = jobs.find(job_id);
    if (reserved || it != jobs.end()) {
        if (reserved) {
            subshell_slot.reset();
        } else {
            (void)jobs.erase(it);
        }
        if (config::uses_job_slots()) {
            if (current_job == job_id) {
                current_job = previous_job > 0 ? previous_job : highest_job_slot(-1);
                previous_job = highest_job_slot(current_job);
            } else if (previous_job == job_id) {
                previous_job = highest_job_slot(current_job);
            }
            return;
        }

        if (current_job == job_id) {
            current_job = previous_job;
        }
        if (previous_job == job_id || previous_job == current_job) {
            previous_job = -1;
        }

        fill_job_marks();
    }
}

void JobManager::fill_job_marks() {
    // Reused numbers cannot identify the latest job.
    const auto newest = [&](int except) {
        std::uint64_t latest = 0;
        int result = -1;
        for (const auto& [id, job] : jobs) {
            if (id != except && job->sequence > latest) {
                result = id;
                latest = job->sequence;
            }
        }
        return result;
    };
    if (current_job < 0 || jobs.count(current_job) == 0) {
        current_job = newest(-1);
    }
    if (previous_job < 0 || jobs.count(previous_job) == 0) {
        previous_job = newest(current_job);
    }
}

std::shared_ptr<JobControlJob> JobManager::get_job(int job_id) {
    if (job_id == 1 && has_subshell_slot()) {
        return subshell_slot;
    }
    auto it = jobs.find(job_id);
    return it != jobs.end() ? it->second : nullptr;
}

std::shared_ptr<JobControlJob> JobManager::get_job_by_pid(pid_t pid) {
    for (const auto& pair : jobs) {
        const auto& job = pair.second;
        if (std::find(job->pids.begin(), job->pids.end(), pid) != job->pids.end()) {
            return job;
        }
    }
    return nullptr;
}

std::shared_ptr<JobControlJob> JobManager::get_job_by_pid_or_pgid(pid_t id) {
    for (const auto& pair : jobs) {
        const auto& job = pair.second;
        const bool matches_process =
            job->pgid == id || std::find(job->pids.begin(), job->pids.end(), id) != job->pids.end();
        if (matches_process) {
            return job;
        }
    }
    return nullptr;
}

std::vector<std::shared_ptr<JobControlJob>> JobManager::get_all_jobs(bool include_shell) {
    std::vector<std::shared_ptr<JobControlJob>> result;
    result.reserve(jobs.size());
    if (include_shell && has_subshell_slot()) {
        result.push_back(subshell_slot);
    }
    for (const auto& pair : jobs) {
        result.push_back(pair.second);
    }

    const auto* profile = config::active_profile().jobs;
    std::sort(result.begin(), result.end(), [profile](const auto& a, const auto& b) {
        return profile && profile->reuse_numbers ? a->sequence < b->sequence
                                                 : a->job_id < b->job_id;
    });

    return result;
}

void JobManager::disown_processes(const std::vector<pid_t>& pids) {
    for (const auto pid : pids) {
        if (const auto saved = find_pid_status(pid); saved != completed_pid_statuses.end()) {
            (void)completed_pid_statuses.erase(saved);
        }
        if (shell) {
            auto& reports = shell->dialect_state.background_reports;
            (void)reports.erase(
                std::remove_if(reports.begin(), reports.end(),
                               [pid](const auto& entry) { return entry.first == pid; }),
                reports.end());
        }
        disowned_pids.insert(pid);
    }
}

bool JobManager::is_disowned(pid_t pid) const {
    return disowned_pids.count(pid) != 0;
}

// poll only registered live children, leaving captured prompt workers to their
// own waiters. gather reports before applying state changes and notifications.
void JobManager::update_job_statuses() {
    // Reap disowned processes without publishing a job or a wait status.
    for (auto it = disowned_pids.begin(); it != disowned_pids.end();) {
        const auto pid = waitpid(*it, nullptr, WNOHANG);
        if (pid > 0 || (pid < 0 && errno == ECHILD)) {
            it = disowned_pids.erase(it);
        } else {
            ++it;
        }
    }
    std::vector<std::pair<pid_t, int>> status_changes;

    // poll a snapshot because handle_child_status mutates each job's live-process set.
    for (auto& pair : jobs) {
        auto job = pair.second;
        const std::vector<pid_t> pids(job->remaining_pids.begin(), job->remaining_pids.end());

        for (pid_t pid : pids) {
            int status = 0;
            int status_updates = 0;
            const int max_status_updates = 16;

            while (status_updates < max_status_updates) {
                pid_t result = waitpid(pid, &status, WNOHANG | WUNTRACED | WCONTINUED);

                if (result == 0) {
                    break;
                }

                if (result == -1) {
                    if (errno == EINTR) {
                        continue;
                    }
                    if (errno == ECHILD) {
                        break;
                    }
                    print_error({ErrorType::RUNTIME_ERROR,
                                 ErrorSeverity::WARNING,
                                 "waitpid",
                                 "failed to poll pid " + std::to_string(pid) + ": " +
                                     std::string(std::strerror(errno)),
                                 {}});
                    break;
                }

                ++status_updates;
                (void)status_changes.emplace_back(pid, status);
                if (WIFEXITED(status) || WIFSIGNALED(status)) {
                    break;
                }
            }
        }
    }

    for (const auto& [pid, status] : status_changes) {
        handle_child_status(pid, status);
    }
}

void JobManager::set_current_job(int job_id) {
    update_current_previous(job_id);
}

int JobManager::get_current_job() const {
    return current_job;
}

int JobManager::get_previous_job() const {
    return previous_job;
}

void JobManager::set_last_background_pid(pid_t pid) {
    last_background_pid = pid;
}

pid_t JobManager::get_last_background_pid() const {
    return last_background_pid;
}

void JobManager::set_shell(Shell* shell) {
    this->shell = shell;
}

// emit a stop once per stop/resume cycle. POSIX background notifications can wait
// for a prompt boundary unless notify mode requests immediate reporting.
void JobManager::notify_job_stopped(const std::shared_ptr<JobControlJob>& job) const {
    if (!job || job->stop_notified.load(std::memory_order_relaxed)) {
        return;
    }

    if (!config::interactive_mode && !config::force_interactive && !monitored_notices()) {
        return;
    }

    if (config::is_posix_mode() && job->background.load(std::memory_order_relaxed) &&
        !allow_deferred_notifications && shell && !shell->get_shell_option(ShellOption::Notify)) {
        return;
    }

    job->state.store(JobState::STOPPED, std::memory_order_relaxed);

    if (config::active_profile().jobs) {
        config::active_profile().jobs->status(*this, *job);
        job->stop_notified.store(true, std::memory_order_relaxed);
        return;
    }

    char status_char = ' ';
    if (job->job_id == current_job) {
        status_char = '+';
    } else if (job->job_id == previous_job) {
        status_char = '-';
    }

    std::ostringstream message;
    if (config::dialect_policy().execution.posix_job_notices) {
        message << job_line(*job, false);
    } else {
        message << '[' << job->job_id << "]" << status_char << "  Stopped\t"
                << job->display_command() << '\n';
    }
    print_job_notification(message.str());

    job->stop_notified.store(true, std::memory_order_relaxed);
}

// notification completion controls when cleanup may remove a finished job.
// deliberately silent cases still mark it notified; deferred cases leave it pending.
void JobManager::notify_job_finished(const std::shared_ptr<JobControlJob>& job) const {
    if (!job || job->notified) {
        return;
    }
    if (job->suppress_notifications) {
        job->notified = true;
        return;
    }

    const JobState state = job->state.load(std::memory_order_relaxed);
    const bool is_background = job->background.load(std::memory_order_relaxed);
    const bool is_interactive = config::interactive_mode || config::force_interactive;

    if (!is_interactive && !monitored_notices()) {
        job->notified = true;
        return;
    }

    if (config::active_profile().jobs && job->completed()) {
        if (is_background && !allow_deferred_notifications && shell &&
            !shell->get_shell_option(ShellOption::Notify)) {
            return;
        }
        config::active_profile().jobs->status(*this, *job);
        job->notified = true;
        return;
    }
    if (state == JobState::DONE && !is_background) {
        job->notified = true;
        return;
    }
    if (state != JobState::DONE && state != JobState::TERMINATED) {
        return;
    }
    if (config::is_posix_mode() && is_background && !allow_deferred_notifications && shell &&
        !shell->get_shell_option(ShellOption::Notify)) {
        return;
    }

    if (config::dialect_policy().execution.posix_job_notices) {
        print_job_notification(job_line(*job, false));
        job->notified = true;
        return;
    }

    std::ostringstream message;
    message << '[' << job->job_id << "]";
    if (!is_background) {
        char status_char = ' ';
        if (job->job_id == current_job) {
            status_char = '+';
        } else if (job->job_id == previous_job) {
            status_char = '-';
        }
        message << status_char << "  ";
    } else {
        message << ' ';
    }

    message << (state == JobState::TERMINATED ? signal_status_message(job->termination_signal)
                                              : job_state_text(*job))
            << '\t' << job->display_command() << '\n';
    print_job_notification(message.str());
    job->notified = true;
}

// apply a waitpid report, not a signal-handler callback. retain a bounded cache of
// terminal statuses even for pids no longer visible, for later wait calls to read.
void JobManager::handle_child_status(pid_t pid, int status, Exec* executor) {
    if (is_disowned(pid)) {
        if (WIFEXITED(status) || WIFSIGNALED(status)) {
            (void)disowned_pids.erase(pid);
        }
        return;
    }
    if (WIFEXITED(status) || WIFSIGNALED(status)) {
        save_pid_status(pid, exec_internal::extract_exit_code(status), false);
    }

    auto job = get_job_by_pid(pid);
    const bool managed = job != nullptr;
    if (!job) {
        if (executor == nullptr && shell) {
            executor = shell->executor.get();
        }
        if (executor != nullptr) {
            job = executor->find_job_by_pid(pid);
        }
    }
    if (!job) {
        return;
    }

    if (managed && config::uses_job_slots() && shell && job->background &&
        (WIFSTOPPED(status) || (WIFCONTINUED(status) && !job->resumed_by_wait))) {
        auto& reports = shell->dialect_state.background_reports;
        if (reports.size() >= 256) {
            (void)reports.erase(reports.begin());
        }
        // Zsh saves the platform's status byte for a continuation report.
        reports.emplace_back(pid,
                             WIFSTOPPED(status) ? 128 + WSTOPSIG(status) : WEXITSTATUS(status));
    }
    job->record_wait_status(pid, status);
    if (managed) {
        if (config::uses_job_slots() && job->stopped() && shell &&
            shell->dialect_state.update_job_marks) {
            current_job = job->job_id;
            previous_job = highest_job_slot(current_job);
        }
        if (job->completed()) {
            notify_job_finished(job);
            // Zsh keeps a process status after it prints the last notice for a job.
            if (config::uses_job_slots() && job->background && job->notified &&
                (config::interactive_mode || config::force_interactive)) {
                remove_finished_job(job->job_id);
            }
        } else if (job->stopped() && !job->defer_stop_notification) {
            notify_job_stopped(job);
        }
    }
}

void JobManager::update_current_previous(int new_current) {
    if (current_job != new_current) {
        previous_job = current_job;
        current_job = new_current;
    }
}

// A prompt releases deferred notifications. A monitored script consumes its jobs
// in reverse launch order, so each notice sees the updated current and previous jobs.
void JobManager::cleanup_finished_jobs(bool at_prompt) {
    allow_deferred_notifications = at_prompt;
    const auto notify = [&](const std::shared_ptr<JobControlJob>& job) {
        const JobState state = job->state.load(std::memory_order_relaxed);
        if (at_prompt && state == JobState::STOPPED) {
            notify_job_stopped(job);
        }
        if (state != JobState::DONE && state != JobState::TERMINATED) {
            return false;
        }
        notify_job_finished(job);
        return job->notified;
    };

    if (monitored_notices()) {
        const auto ordered = get_all_jobs(true);
        for (auto it = ordered.rbegin(); it != ordered.rend(); ++it) {
            const auto& job = *it;
            if (notify(job)) {
                for (pid_t pid : job->pids) {
                    (void)consume_completed_pid_status(pid);
                }
                remove_finished_job(job->job_id);
            }
        }
    } else {
        // Retain the markers until all notices refer to the same job table.
        std::vector<int> to_remove;
        for (const auto& [id, job] : jobs) {
            if (notify(job)) {
                to_remove.push_back(id);
            }
        }
        for (int id : to_remove) {
            remove_finished_job(id);
        }
    }
    allow_deferred_notifications = false;
}

void JobManager::discard_wait_statuses() {
    subshell_slot.reset();
    if (const auto* profile = config::active_profile().jobs;
        profile && !profile->inherit_parent_jobs) {
        const pid_t last = last_background_pid;
        clear_all_jobs();
        last_background_pid = last;
        return;
    }
    // The jobs builtin can still list the jobs of the parent.
    if (shell) {
        shell->dialect_state.background_reports.clear();
    }
    completed_pid_statuses.clear();
    waited_jobs.clear();
    for (const auto& [id, job] : jobs) {
        job->waitable = false;
    }
}

// gate editor typeahead using the current foreground job's stdin-signal state.
// eligibility alone is insufficient; retain a short grace period after a signal
// so the editor does not immediately consume input intended for that job.
void JobManager::clear_all_jobs() {
    subshell_slot.reset();
    if (shell) {
        shell->dialect_state.background_reports.clear();
    }
    jobs.clear();
    waited_jobs.clear();
    completed_pid_statuses.clear();
    disowned_pids.clear();
    current_job = -1;
    previous_job = -1;
    last_background_pid = -1;
}

// remove a saved status. wait uses read_pid_status, which can keep the status.
// these entries can outlive the notification and removal of the visible job.
std::optional<int> JobManager::consume_completed_pid_status(pid_t pid) {
    if (config::uses_job_slots() && shell) {
        auto& reports = shell->dialect_state.background_reports;
        auto report = std::find_if(reports.begin(), reports.end(),
                                   [pid](const auto& entry) { return entry.first == pid; });
        if (report != reports.end()) {
            const int result = report->second;
            (void)reports.erase(report);
            return result;
        }
    }
    const auto it = find_pid_status(pid);
    if (it == completed_pid_statuses.end()) {
        return std::nullopt;
    }
    const int status = it->status;
    (void)completed_pid_statuses.erase(it);
    return status;
}

std::vector<JobManager::PidStatus>::const_iterator JobManager::find_pid_status(pid_t pid) const {
    return std::find_if(completed_pid_statuses.begin(), completed_pid_statuses.end(),
                        [pid](const PidStatus& entry) { return entry.pid == pid; });
}

bool JobManager::keeps_waited_statuses() {
    return !config::is_posix_mode() && !config::uses_job_slots();
}

void JobManager::save_pid_status(pid_t pid, int status, bool waited) {
    bool repeats = false;
    if (const auto saved = find_pid_status(pid); saved != completed_pid_statuses.end()) {
        repeats = waited && saved->repeats;
        (void)completed_pid_statuses.erase(saved);
    }
    // Reported and unreported statuses have separate limits, so neither group can replace the
    // other.
    constexpr std::ptrdiff_t max_statuses_per_group = 256;
    const auto same_group = [waited](const PidStatus& entry) { return entry.waited == waited; };
    if (std::count_if(completed_pid_statuses.begin(), completed_pid_statuses.end(), same_group) >=
        max_statuses_per_group) {
        (void)completed_pid_statuses.erase(
            std::find_if(completed_pid_statuses.begin(), completed_pid_statuses.end(), same_group));
    }
    completed_pid_statuses.push_back({pid, status, waited, repeats});
}

std::optional<int> JobManager::read_pid_status(pid_t pid) {
    if (!keeps_waited_statuses()) {
        return consume_completed_pid_status(pid);
    }
    const auto status = peek_pid_status(pid);
    if (status) {
        save_pid_status(pid, *status, true);
    }
    return status;
}

std::optional<int> JobManager::peek_pid_status(pid_t pid) const {
    const auto it = find_pid_status(pid);
    return it == completed_pid_statuses.end() ? std::nullopt : std::optional<int>(it->status);
}

bool JobManager::is_waited_pid(pid_t pid) const {
    const auto it = find_pid_status(pid);
    return it != completed_pid_statuses.end() && it->waited;
}

void JobManager::repeat_pid_status(pid_t pid) {
    const auto it = find_pid_status(pid);
    if (it != completed_pid_statuses.end()) {
        completed_pid_statuses[static_cast<size_t>(it - completed_pid_statuses.begin())].repeats =
            true;
    }
}

bool JobManager::repeats_pid_status(pid_t pid) const {
    const auto it = find_pid_status(pid);
    return it != completed_pid_statuses.end() && it->repeats;
}

void JobManager::forget_pid_statuses(const std::optional<std::pair<pid_t, int>>& kept) {
    completed_pid_statuses.clear();
    if (kept) {
        save_pid_status(kept->first, kept->second, false);
    }
}
