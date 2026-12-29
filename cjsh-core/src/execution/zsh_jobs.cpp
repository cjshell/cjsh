/*
  zsh_jobs.cpp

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

#include "job_control.h"

#include "cjsh_filesystem.h"
#include "error_out.h"
#include "exec.h"
#include "isocline.h"
#include "numeric_utils.h"
#include "shell.h"
#include "shell_env.h"
#include "signal_handler.h"

#include <signal.h>
#include <unistd.h>
#include <algorithm>
#include <cstddef>
#include <iomanip>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

ZshJobScope::ZshJobScope(bool reuse, bool source) {
    auto& state = shell->zsh;
    // A group or function shares its caller's slot outside a sourced file.
    auto& manager = JobManager::instance();
    const auto child = manager.get_job(1);
    const bool in_group = child && child->shell_slot && manager.get_current_job() != 1;
    if (reuse && (in_group || !state.foreground_jobs.empty()) &&
        std::none_of(state.evaluations.begin(), state.evaluations.end(),
                     [](const auto& frame) { return frame.context == "file"; })) {
        return;
    }
    slot = manager.next_job_id();
    state.foreground_jobs.insert(slot);
    owner = &state;
    update_marks = state.update_job_marks;
    if (source) {
        state.update_job_marks = true;
    }
}

ZshJobScope::~ZshJobScope() {
    if (owner && owner->foreground_jobs.erase(slot)) {
        owner->update_job_marks = update_marks;
    }
}

int JobManager::highest_zsh_job(int except, int resuming) const {
    int highest = -1;
    int stopped = -1;
    for (const auto& [id, job] : jobs) {
        if (id != except) {
            highest = std::max(highest, id);
            if (id != resuming && job->stopped()) {
                stopped = std::max(stopped, id);
            }
        }
    }
    if (stopped > 0) {
        return stopped;
    }
    if (shell) {
        for (int id : shell->zsh.foreground_jobs) {
            if (id != except) {
                highest = std::max(highest, id);
            }
        }
    }
    return highest;
}

void JobManager::refresh_zsh_jobs() {
    // A child can inherit a marker for a job that only its parent can see.
    const auto active = [&](int id) {
        if (id < 0 || jobs.count(id)) {
            return true;
        }
        if (!shell) {
            return false;
        }
        return shell->zsh.foreground_jobs.count(id) != 0;
    };
    if (!active(current_job)) {
        current_job = active(previous_job) ? previous_job : highest_zsh_job(-1);
        previous_job = highest_zsh_job(current_job);
    }
}

bool JobManager::confirm_zsh_exit() {
    if (!shell || !shell->is_job_control_enabled() || SignalHandler::is_forked_child()) {
        return true;
    }
    auto& checked = shell->zsh.jobs_checked_at;
    const auto sequence = cjsh_env::command_sequence();
    if (checked && sequence - *checked <= 1) {
        return true;
    }
    update_job_statuses();
    cleanup_finished_jobs(true);
    if (shell->get_shell_option(ShellOption::CheckJobs)) {
        for (const auto& job : get_all_jobs()) {
            if (job->stopped() || shell->get_shell_option(ShellOption::CheckRunningJobs)) {
                checked = sequence;
                print_error({ErrorType::UNKNOWN_ERROR,
                             "",
                             job->stopped() ? "you have suspended jobs." : "you have running jobs.",
                             {}});
                return false;
            }
        }
    }
    return true;
}

void JobManager::hangup_zsh_jobs() {
    if (!shell || !shell->is_job_control_enabled() ||
        !shell->get_shell_option(ShellOption::Huponexit)) {
        return;
    }
    int count = 0;
    for (const auto& job : get_all_jobs()) {
        if (job->owner == getpid() && job->process_group && job->pgid > 0 &&
            job->pgid != getpgrp() && !job->stopped() && !job->completed() && !job->hup_protected &&
            killpg(job->pgid, SIGHUP) == 0) {
            ++count;
        }
    }
    if (count) {
        const ActiveLineScope exit_line(config::execute_command ? 1 : 0);
        print_error({ErrorType::UNKNOWN_ERROR,
                     "",
                     "warning: " + std::to_string(count) + " jobs SIGHUPed",
                     {}});
    }
}

void JobManager::enter_zsh_subshell() {
    // Keep saved statuses and job markers. The child cannot wait for live parent jobs.
    if (shell) {
        auto& state = shell->zsh;
        state.update_job_marks = false;
        state.foreground_jobs.clear();
    }
    jobs.clear();
    disowned_pids.clear();
    // The subshell occupies slot 1 until wait or disown releases it.
    auto child = std::make_shared<JobControlJob>();
    child->job_id = 1;
    child->shell_slot = true;
    child->process_group = false;
    child->directory = cjsh_filesystem::safe_current_directory();
    jobs.emplace(child->job_id, child);
}

namespace {
std::string job_signal_text(int signal_number) {
    switch (signal_number) {
        case SIGSTOP:
            return "suspended (signal)";
        case SIGTSTP:
            return "suspended";
        case SIGTTIN:
            return "suspended (tty input)";
        case SIGTTOU:
            return "suspended (tty output)";
        case SIGTERM:
            return "terminated";
        case SIGKILL:
            return "killed";
        case SIGINT:
            return "interrupt";
        case SIGPIPE:
            return "broken pipe";
        case SIGHUP:
            return "hangup";
        case SIGQUIT:
            return "quit";
        case SIGABRT:
            return "abort";
        case SIGSEGV:
            return "segmentation fault";
        case SIGALRM:
            return "alarm";
        case SIGUSR1:
            return "user-defined signal 1";
        case SIGUSR2:
            return "user-defined signal 2";
        default:
            return SignalHandler::signal_to_name(signal_number);
    }
}

std::string stage_state(const JobControlJob& job, size_t index, bool resume) {
    const pid_t pid = job.pids[index];
    if (job.remaining_pids.count(pid) && (resume || !job.stopped_pids.count(pid))) {
        return resume ? "continued" : "running";
    }
    if (!job.stage_signals.empty() && job.stage_signals[index]) {
        return job_signal_text(job.stage_signals[index]);
    }
    const int status = job.pipeline_statuses[index];
    return status == 0 ? "done" : "exit " + std::to_string(status);
}
}  // namespace

std::string JobManager::zsh_job_line(const JobControlJob& job, bool long_format, bool group_id,
                                     ZshNotice notice) const {
    const std::string_view command = job.display_command();
    const bool stages = !job.has_custom_name() && job.stage_offsets.size() + 1 == job.pids.size();
    const size_t count = stages ? job.pids.size() : 1;
    const bool foreground = notice == ZshNotice::Foreground;
    std::vector<std::string> states;
    size_t width = 9;
    for (size_t i = 0; i < count; ++i) {
        states.push_back(stage_state(job, i, notice == ZshNotice::Resume));
        width = std::max(width, states.back().size());
    }

    int columns = 0;
    if (count > 1) {
        (void)numeric_utils::parse_int_strict(cjsh_env::get_shell_variable_value("COLUMNS"),
                                              columns);
        if (columns <= 0 && config::interactive_mode) {
            columns = 80;
        }
    }
    const auto offset = [&](size_t i) {
        return i < count ? job.stage_offsets[i - 1] : command.size();
    };
    const std::string id = std::to_string(job.job_id);
    const char mark = job.job_id == current_job ? '+' : job.job_id == previous_job ? '-' : ' ';
    std::ostringstream line;
    size_t start = 0;
    size_t padding = 0;
    for (size_t first = 0; first < count;) {
        if (foreground) {
            line << "cjsh: ";
        } else if (first == 0) {
            line << '[' << id << "]  " << mark << ' ';
        } else {
            line << std::string(id.size() + 6 + padding, ' ');
        }
        size_t end = first + 1;
        if (long_format) {
            line << job.pids[first] << ' ';
        } else if (group_id && first == 0) {
            const std::string leader =
                std::to_string(job.process_group ? job.pgid : job.pids.front());
            line << leader << ' ';
            padding = leader.size() + 1;
        } else {
            // Zsh groups adjacent stages that have the same status and fit the terminal.
            size_t used = width + (foreground ? 5 : 10);
            while (end < count && states[end] == states[first] && columns > 0) {
                const size_t length = offset(end + 1) - offset(end);
                if (used + length > static_cast<size_t>(columns)) {
                    break;
                }
                ++end;
                used += length - (end < count ? 3 : 0) + 2;
            }
        }
        const size_t stop = offset(end);
        line << std::left << std::setw(static_cast<int>(width + 2)) << states[first]
             << command.substr(start, stop - start) << '\n';
        first = end;
        start = stop;
    }
    return line.str();
}

void JobManager::write_zsh_notice(const std::string& text) const {
    if (!shell || !shell->is_job_control_enabled()) {
        return;
    }
    if (config::interactive_mode && ic_queue_notification(text.c_str())) {
        return;
    }
    // Notices go to the controlling terminal even when a builtin redirects its output.
    if (shell->executor) {
        const int fd = shell->executor->terminal_descriptor();
        if (fd >= 0 && isatty(fd) && cjsh_filesystem::write_all(fd, text).is_ok()) {
            return;
        }
    }
    std::cerr << text;
}

void JobManager::notify_zsh_started(const JobControlJob& job) const {
    std::ostringstream line;
    line << '[' << job.job_id << ']';
    for (const pid_t pid : job.pids) {
        line << ' ' << pid;
    }
    line << '\n';
    write_zsh_notice(line.str());
}

void JobManager::notify_zsh_status(const JobControlJob& job) const {
    if (job.pids.empty()) {
        return;
    }
    const bool foreground = !job.background;
    if (foreground && !job.stopped() &&
        std::none_of(job.stage_signals.begin(), job.stage_signals.end(),
                     [](int sig) { return sig != 0 && sig != SIGPIPE && sig != SIGINT; })) {
        return;
    }
    const bool newline = foreground && job.stop_signal == SIGTSTP;
    write_zsh_notice(
        (newline ? "\n" : "") +
        zsh_job_line(job, false, false, foreground ? ZshNotice::Foreground : ZshNotice::List));
}

void JobManager::resume_zsh_job(const JobControlJob& job, bool wait) {
    if (current_job == job.job_id) {
        current_job = previous_job;
        previous_job = -1;
    }
    if (previous_job == job.job_id || previous_job < 0) {
        previous_job = highest_zsh_job(current_job, job.job_id);
    }
    if (current_job < 0) {
        current_job = previous_job;
        previous_job = highest_zsh_job(current_job, job.job_id);
    }
    if (!wait) {
        write_zsh_notice(
            zsh_job_line(job, false, false, job.stopped() ? ZshNotice::Resume : ZshNotice::List));
    }
}
