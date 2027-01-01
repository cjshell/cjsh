/*
  job_slots.cpp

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

#include "cjsh_filesystem.h"
#include "error_out.h"
#include "exec.h"
#include "shell.h"
#include "shell_env.h"
#include "signal_handler.h"

#include <signal.h>
#include <unistd.h>
#include <algorithm>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "dialect_jobs.h"
#include "shell_dialect.h"

JobSlotScope::JobSlotScope(bool reuse, bool source) {
    auto& state = shell->dialect_state;
    // A group or function shares its caller's slot outside a sourced file.
    auto& manager = JobManager::instance();
    const auto child = manager.get_job(1);
    const bool in_group = child && child->shell_slot && manager.get_current_job() != 1;
    if (reuse && (in_group || !state.foreground_jobs.empty()) &&
        std::none_of(state.evaluations().begin(), state.evaluations().end(),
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

JobSlotScope::~JobSlotScope() {
    if (owner && owner->foreground_jobs.erase(slot)) {
        owner->update_job_marks = update_marks;
    }
}

int JobManager::highest_job_slot(int except, int resuming) const {
    int highest = except != 1 && has_subshell_slot() ? 1 : -1;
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
        for (int id : shell->dialect_state.foreground_jobs) {
            if (id != except) {
                highest = std::max(highest, id);
            }
        }
    }
    return highest;
}

void JobManager::refresh_job_slots() {
    // A child can inherit a marker for a job that only its parent can see.
    const auto active = [&](int id) {
        if (id < 0 || get_job(id)) {
            return true;
        }
        if (!shell) {
            return false;
        }
        return shell->dialect_state.foreground_jobs.count(id) != 0;
    };
    if (!active(current_job)) {
        current_job = active(previous_job) ? previous_job : highest_job_slot(-1);
        previous_job = highest_job_slot(current_job);
    }
}

bool JobManager::confirm_exit_with_jobs() {
    if (!shell || !shell->is_job_control_enabled() || SignalHandler::is_forked_child()) {
        return true;
    }
    auto& checked = shell->dialect_state.jobs_checked_at;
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

void JobManager::hangup_running_jobs() {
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

bool JobManager::has_subshell_slot() const {
    return subshell_slot && config::uses_job_slots() && jobs.count(1) == 0;
}

void JobManager::reserve_subshell_slot() {
    // Keep saved statuses and job markers. The child cannot wait for live parent jobs.
    if (shell) {
        auto& state = shell->dialect_state;
        state.update_job_marks = false;
        state.foreground_jobs.clear();
    }
    jobs.clear();
    waited_jobs.clear();
    disowned_pids.clear();
    // The subshell occupies slot 1 until wait or disown releases it.
    auto child = std::make_shared<JobControlJob>();
    child->job_id = 1;
    child->shell_slot = true;
    child->process_group = false;
    child->directory = cjsh_filesystem::safe_current_directory();
    subshell_slot = std::move(child);
}

void JobManager::resume_job_slot(const JobControlJob& job, bool wait) {
    if (current_job == job.job_id) {
        current_job = previous_job;
        previous_job = -1;
    }
    if (previous_job == job.job_id || previous_job < 0) {
        previous_job = highest_job_slot(current_job, job.job_id);
    }
    if (current_job < 0) {
        current_job = previous_job;
        previous_job = highest_job_slot(current_job, job.job_id);
    }
    if (!wait) {
        const auto& reports = *config::active_profile().jobs;
        reports.write(reports.format(*this, job, false, false,
                                     job.stopped() ? JobNotice::Resume : JobNotice::List));
    }
}
