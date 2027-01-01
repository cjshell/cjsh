/*
  zsh_jobs.cpp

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

#include "dialect/modules/zsh/zsh_dialect.h"
#include "dialect_jobs.h"
#include "job_control.h"

#include "cjsh_filesystem.h"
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
    if (index < job.stage_signals.size() && job.stage_signals[index].wait_status) {
        return job_signal_text(job.stage_signals[index].number());
    }
    const int status = job.pipeline_statuses[index];
    return status == 0 ? "done" : "exit " + std::to_string(status);
}
std::string job_line(const JobManager& manager, const JobControlJob& job, bool long_format,
                     bool group_id, JobNotice notice) {
    const std::string_view command = job.display_command();
    const bool stages = !job.has_custom_name() && job.stage_offsets.size() + 1 == job.pids.size();
    const size_t count = stages ? job.pids.size() : 1;
    const bool foreground = notice == JobNotice::Foreground;
    std::vector<std::string> states;
    size_t width = 9;
    for (size_t i = 0; i < count; ++i) {
        states.push_back(stage_state(job, i, notice == JobNotice::Resume));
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
    const char mark = job.job_id == manager.get_current_job()    ? '+'
                      : job.job_id == manager.get_previous_job() ? '-'
                                                                 : ' ';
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

void write_notice(const std::string& text) {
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

void notify_started(const JobControlJob& job) {
    std::ostringstream line;
    line << '[' << job.job_id << ']';
    for (const pid_t pid : job.pids) {
        line << ' ' << pid;
    }
    line << '\n';
    write_notice(line.str());
}

void notify_status(const JobManager& manager, const JobControlJob& job) {
    if (job.pids.empty()) {
        return;
    }
    const bool foreground = !job.background;
    if (foreground && !job.stopped() &&
        std::none_of(job.stage_signals.begin(), job.stage_signals.end(), [](const auto& stage) {
            const int sig = stage.number();
            return sig != 0 && sig != SIGPIPE && sig != SIGINT;
        })) {
        return;
    }
    const bool newline = foreground && job.stop_signal == SIGTSTP;
    write_notice(
        (newline ? "\n" : "") +
        job_line(manager, job, false, false, foreground ? JobNotice::Foreground : JobNotice::List));
}

}  // namespace

constexpr DialectJobs config::zsh_jobs{job_line, write_notice, notify_started, notify_status, true};
