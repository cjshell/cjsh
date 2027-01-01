/*
  job_control.h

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

#ifndef CJSH_CORE_SRC_EXECUTION_JOB_CONTROL_H
#define CJSH_CORE_SRC_EXECUTION_JOB_CONTROL_H

#include <sys/types.h>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "dialect.h"
#include "error_out.h"
#include "job_state.h"  // IWYU pragma: export
#include "parser.h"

class Shell;
class Exec;

class JobManager {
   public:
    static JobManager& instance();

    int add_job(pid_t pgid, const std::vector<pid_t>& pids, const std::string& command,
                bool background = false, bool = true, bool process_group = true);

    int add_job(const std::shared_ptr<JobControlJob>& job, const std::string& command);

    void remove_job(int job_id);
    void remove_finished_job(int job_id);
    // Some wait implementations keep completed jobs until the shell starts another process.
    void retain_waited_job(int job_id, bool report_signals);
    static bool report_signal(int wait_status);
    static void report_stage_signals(const JobControlJob& job, bool include_last);
    static bool monitored_notices();
    void prepare_job_slot();
    void select_waited_jobs(config::ShellDialect target);
    // The state of a job as `jobs` and the notices show it.
    static std::string job_state_text(const JobControlJob& job);
    std::string job_line(const JobControlJob& job, bool long_format, bool group_id = false) const;

    std::shared_ptr<JobControlJob> get_job(int job_id);

    std::shared_ptr<JobControlJob> get_job_by_pid(pid_t pid);

    std::shared_ptr<JobControlJob> get_job_by_pid_or_pgid(pid_t id);

    std::vector<std::shared_ptr<JobControlJob>> get_all_jobs(bool include_shell = false);

    void disown_processes(const std::vector<pid_t>& pids);
    bool is_disowned(pid_t pid) const;
    void update_job_statuses();

    void set_current_job(int job_id);

    int get_current_job() const;

    int get_previous_job() const;

    void set_last_background_pid(pid_t pid);

    pid_t get_last_background_pid() const;

    void cleanup_finished_jobs(bool at_prompt = false);

    void set_shell(Shell* shell);

    void notify_job_stopped(const std::shared_ptr<JobControlJob>& job) const;
    void notify_job_finished(const std::shared_ptr<JobControlJob>& job) const;
    void handle_child_status(pid_t pid, int status, Exec* executor = nullptr);

    void resume_job_slot(const JobControlJob& job, bool wait = false);
    void reserve_subshell_slot();
    void refresh_job_slots();
    bool confirm_exit_with_jobs();
    void hangup_running_jobs();
    void discard_wait_statuses();
    void clear_all_jobs();
    std::optional<int> consume_completed_pid_status(pid_t pid);

    // Native and Bash modes keep the status of a process after wait reports it.
    static bool keeps_waited_statuses();
    void save_pid_status(pid_t pid, int status, bool waited);
    // Read a status for wait. The mode decides if a later wait can read it again.
    std::optional<int> read_pid_status(pid_t pid);
    std::optional<int> peek_pid_status(pid_t pid) const;
    bool is_waited_pid(pid_t pid) const;
    // wait -n reported the saved status of PID, so a later wait -n can report it again.
    void repeat_pid_status(pid_t pid);
    bool repeats_pid_status(pid_t pid) const;
    // Forget all statuses except the one that a wait without operands must keep.
    void forget_pid_statuses(const std::optional<std::pair<pid_t, int>>& kept);

   private:
    friend class JobSlotScope;
    JobManager() = default;
    int next_job_id() const;
    int highest_job_slot(int except, int resuming = -1) const;
    std::unordered_map<int, std::shared_ptr<JobControlJob>> jobs;
    // A real job in another dialect can use the number that the shell reserves.
    std::shared_ptr<JobControlJob> subshell_slot;
    bool has_subshell_slot() const;
    std::uint64_t next_sequence = 0;
    int current_job = -1;
    int previous_job = -1;
    pid_t last_background_pid = -1;
    struct WaitedJob {
        config::ShellDialect dialect;
        std::shared_ptr<JobControlJob> job;
    };
    std::unordered_map<int, WaitedJob> waited_jobs;
    void fill_job_marks();
    struct PidStatus {
        pid_t pid;
        int status;
        bool waited;
        bool repeats;
    };
    // The oldest status is first. save_pid_status limits the size.
    std::vector<PidStatus> completed_pid_statuses;
    std::vector<PidStatus>::const_iterator find_pid_status(pid_t pid) const;
    std::unordered_set<pid_t> disowned_pids;
    Shell* shell = nullptr;
    bool allow_deferred_notifications = false;

    void update_current_previous(int new_current);
};

namespace job_control_helpers {

struct ResolvedJob {
    int job_id;
    std::shared_ptr<JobControlJob> job;
};

std::optional<ResolvedJob> resolve_control_job_target(const std::vector<std::string>& args,
                                                      JobManager& job_manager,
                                                      const std::unordered_set<int>& hidden = {});

bool resume_in_background(JobManager& job_manager, const std::shared_ptr<JobControlJob>& job,
                          const char* command);

pid_t wait_for_child_event(pid_t target, int* status, int options);

// The wait builtin must wait longer while a CHLD action is pending. POSIX mode
// stops wait and sets the signal. As in Bash, the other dialects run the action and continue.
// A true result means that wait stops.
bool child_trap_stops_wait(int* trapped_signal);

// With trapped_signal, a trapped signal ends the wait: it returns no value and sets the signal.
std::optional<int> wait_for_job(const std::shared_ptr<JobControlJob>& job, JobManager& job_manager,
                                bool return_on_stop = true, pid_t* status_pid = nullptr,
                                int* trapped_signal = nullptr);

std::optional<pid_t> parse_pid_specifier(const std::string& target);

int parse_signal(const std::string& signal_str);

}  // namespace job_control_helpers

namespace job_utils {

struct ExitErrorResult {
    ErrorType type;
    std::string message;
};

ExitErrorResult make_exit_error_result(const std::string& command, int exit_code,
                                       const std::string& success_message,
                                       const std::string& failure_prefix);

bool command_consumes_terminal_stdin(const Command& cmd);

}  // namespace job_utils

#endif  // CJSH_CORE_SRC_EXECUTION_JOB_CONTROL_H
