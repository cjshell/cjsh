/*
  dash_jobs.cpp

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

#include "dash_builtins.h"

#include <cstddef>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include "builtin.h"
#include "builtin_option_parser.h"
#include "error_out.h"
#include "job_control.h"
#include "job_control_commands.h"
#include "shell.h"

namespace {

std::shared_ptr<JobControlJob> find_job(JobManager& manager, const std::string& command,
                                        const std::string* operand) {
    std::vector<std::string> lookup{command};
    if (operand) {
        if (operand->empty() || operand->front() != '%') {
            print_error({ErrorType::INVALID_ARGUMENT, command, "No such job: " + *operand, {}});
            return nullptr;
        }
        lookup.push_back(*operand);
    }
    const auto target = job_control_helpers::resolve_control_job_target(lookup, manager);
    return target ? target->job : nullptr;
}

}  // namespace

int dash_wait(Built_ins&, const std::vector<std::string>& args) {
    WaitRules rules;
    rules.extended_options = false;
    rules.stop_on_invalid_job = true;
    rules.retain_completed = true;
    rules.last_known_status = true;
    return wait_command(args, rules);
}

int dash_list_jobs(Built_ins&, const std::vector<std::string>& args) {
    size_t first = 1;
    char format = 0;
    if (!builtin_parse_short_options(args, first, "jobs", [&](char option) {
            format = option;
            return option == 'l' || option == 'p';
        })) {
        return 2;
    }

    auto& manager = JobManager::instance();
    manager.update_job_statuses();
    const auto show = [&](const JobControlJob& job) {
        if (format == 'p') {
            std::cout << (job.process_group ? job.pgid : job.pids.front()) << '\n';
            return;
        }
        std::cout << manager.job_line(job, format == 'l');
        if (job.completed()) {
            for (pid_t pid : job.pids) {
                (void)manager.consume_completed_pid_status(pid);
            }
            manager.remove_finished_job(job.job_id);
        }
    };

    if (first == args.size()) {
        const auto jobs = manager.get_all_jobs();
        for (auto it = jobs.rbegin(); it != jobs.rend(); ++it) {
            show(**it);
        }
    } else {
        for (size_t i = first; i < args.size(); ++i) {
            const auto job = find_job(manager, "jobs", &args[i]);
            if (!job) {
                return 2;
            }
            show(*job);
        }
    }
    return 0;
}

int dash_control_job(Built_ins& self, const std::vector<std::string>& args) {
    size_t first = 1;
    const auto& command = args.front();
    if (!builtin_parse_short_options(args, first, command, [](char) { return false; })) {
        return 2;
    }
    auto& manager = JobManager::instance();
    manager.update_job_statuses();
    do {
        const auto* operand = first < args.size() ? &args[first] : nullptr;
        const auto job = find_job(manager, command, operand);
        if (!job) {
            return 2;
        }
        if (!job->process_group) {
            print_error({ErrorType::RUNTIME_ERROR,
                         command,
                         "job " + (operand ? *operand : std::string("(null)")) +
                             " not created under job control",
                         {}});
            return 2;
        }
        if (command == "fg") {
            if (!self.owner_shell()->is_job_control_enabled()) {
                std::cout << job->display_command() << '\n';
                print_error({ErrorType::RUNTIME_ERROR,
                             command,
                             "Cannot set tty process group (Bad file descriptor)",
                             {}});
                return 2;
            }
            return fg_command({command, "%" + std::to_string(job->job_id)});
        }
        if (job->stopped() && !job_control_helpers::resume_in_background(manager, job, "bg")) {
            return 2;
        }
        manager.set_current_job(job->job_id);
        std::cout << '[' << job->job_id << "] " << job->display_command() << '\n';
    } while (++first < args.size());
    return 0;
}
