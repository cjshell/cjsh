/*
  exec_internal.h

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

#ifndef CJSH_CORE_SRC_EXECUTION_EXEC_INTERNAL_H
#define CJSH_CORE_SRC_EXECUTION_EXEC_INTERNAL_H

#include <fcntl.h>
#include <sys/types.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "cjsh_filesystem.h"

enum class CommandRedirectionType : std::uint8_t;
enum class ErrorType : std::uint8_t;
struct Command;
struct CommandRedirection;

// Helpers that exec.cpp shares with other shell core files. They are not part of the Exec
// interface.
namespace exec_internal {

struct PtyPair {
    int master_fd{-1};
    int slave_fd{-1};
};

inline void close_output_pty(const std::optional<PtyPair>& output_pty) {
    if (output_pty.has_value()) {
        cjsh_filesystem::safe_close(output_pty->master_fd);
        cjsh_filesystem::safe_close(output_pty->slave_fd);
    }
}

// The redirections of the command stay in effect for the EXIT trap of the child, as in Bash.
// A copy of the replaced descriptors would keep a pipe of the parent open while the child runs.
[[noreturn]] void finish_shell_child(int status);
// Call this in a handler. Print the message of an error that the child did not report.
[[noreturn]] void finish_failed_child();

struct PipelineDescriptors {
    std::vector<std::array<int, 2>>& pipes;
    const std::array<int, 2>& launch_barrier;
    const std::optional<PtyPair>& output_pty;

    // Return the one-based pipe number on failure and zero on success.
    size_t prepare_stage(size_t stage) const;

    void close_pipes() const {
        for (const auto& ends : pipes) {
            cjsh_filesystem::safe_close(ends[0]);
            cjsh_filesystem::safe_close(ends[1]);
        }
    }
};

struct RunningSubstitution {
    pid_t pid{-1};
    bool is_input{false};  // true for <( ), false for >( )
    bool is_argument{false};
    int descriptor{-1};  // the end of the pipe that the command uses, or -1 with a FIFO
    std::string fifo_path;
    int readiness_read_fd{-1};
};

struct ProcessSubstitutionResources {
    std::string directory_path;
    std::vector<RunningSubstitution> children;

    // Only the command itself may inherit the descriptors of its arguments.
    void pass_argument_descriptors() const {
        for (const auto& child : children) {
            if (child.is_argument && child.descriptor >= 0) {
                (void)fcntl(child.descriptor, F_SETFD, 0);
            }
        }
    }

    void close_descriptors(bool keep_arguments = false) {
        for (auto& child : children) {
            if (!keep_arguments || !child.is_argument) {
                cjsh_filesystem::safe_close(std::exchange(child.descriptor, -1));
            }
        }
    }
};

ProcessSubstitutionResources setup_process_substitutions(
    Command& cmd, const PipelineDescriptors* pipeline_descriptors = nullptr);
void cleanup_process_substitutions(ProcessSubstitutionResources& resources,
                                   bool terminate_children = false);
void apply_child_redirections(const Command& command);
int append_flags(CommandRedirectionType type);

inline std::atomic<int> g_command_not_found_handler_depth{0};

pid_t fork_command_child(bool background = false);
[[noreturn]] void child_exit_with_error(ErrorType type, const std::string& command,
                                        const std::string& message, int status = EXIT_FAILURE);
[[noreturn]] void report_exec_failure(const std::vector<std::string>& args, int saved_errno,
                                      std::optional<std::string_view> search_path = std::nullopt);

int extract_exit_code(int status);

// Flush a command's output. Report a failed write and return the command's final status.
int flush_command_output(const std::string& command_name, int status);

// Flush the C++ and C output streams so a forked child cannot repeat pending text.
void flush_standard_streams_before_fork();

#if defined(__APPLE__) || defined(__linux__)
// Spawn an external command with optional pipe endpoints and simple redirections.
// Returns -1 without starting a child if a redirection needs the fork path or spawn fails.
pid_t spawn_external_command_with_actions(
    const std::vector<std::string>& args, const std::string& path, int stdin_fd, int stdout_fd,
    const std::vector<CommandRedirection>& redirections,
    const std::vector<std::array<int, 2>>* forbidden_dup_pipes = nullptr,
    bool separate_process_group = false);
#endif

// Replace this process with the command, or report the failure and exit.
[[noreturn]] void exec_external_child(const std::vector<std::string>& args,
                                      const char* cached_path);

// Signal process substitution children and their groups. Kill any that remain after a short wait.
void signal_substitutions(const std::vector<pid_t>& pids, int signum);

}  // namespace exec_internal

#endif  // CJSH_CORE_SRC_EXECUTION_EXEC_INTERNAL_H
