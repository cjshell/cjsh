/*
  cjsh_filesystem.h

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

#ifndef CJSH_CORE_SRC_FILESYSTEM_CJSH_FILESYSTEM_H
#define CJSH_CORE_SRC_FILESYSTEM_CJSH_FILESYSTEM_H

#include <sys/types.h>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

struct Command;

namespace cjsh_filesystem {

struct Error {
    std::string message;
    explicit Error(std::string msg) : message(std::move(msg)) {
    }
};

template <typename T>
class Result {
   public:
    explicit Result(T value) : value_(std::move(value)) {
    }
    explicit Result(const Error& error) : error_(error.message) {
    }

    static Result<T> ok(T value) {
        return Result<T>(std::move(value));
    }
    static Result<T> error(const std::string& message) {
        return Result<T>(Error(message));
    }

    bool is_ok() const {
        return value_.has_value();
    }
    bool is_error() const {
        return !value_.has_value();
    }

    const T& value() const {
        if (!value_) {
            throw std::runtime_error("Attempted to access value of error Result");
        }
        return *value_;
    }

    T& value() {
        if (!value_) {
            throw std::runtime_error("Attempted to access value of error Result");
        }
        return *value_;
    }

    const std::string& error() const {
        if (value_) {
            throw std::runtime_error("Attempted to access error of ok Result");
        }
        return error_;
    }

   private:
    std::optional<T> value_;
    std::string error_;
};

template <>
class Result<void> {
   public:
    Result() = default;
    explicit Result(const Error& error) : error_(error.message), has_value_(false) {
    }

    static Result<void> ok() {
        return Result<void>();
    }
    static Result<void> error(const std::string& message) {
        return Result<void>(Error(message));
    }

    bool is_ok() const {
        return has_value_;
    }
    bool is_error() const {
        return !has_value_;
    }

    const std::string& error() const {
        if (has_value_) {
            throw std::runtime_error("Attempted to access error of ok Result");
        }
        return error_;
    }

   private:
    std::string error_;
    bool has_value_{true};
};

Result<int> safe_open(const std::string& path, int flags, mode_t mode = 0644);
int dup_cloexec(int fd, int min_fd);
Result<void> safe_dup2(int oldfd, int newfd);
// Install fd as target and close fd. When fd already is target, as after a closed
// standard stream, keep it open and make it inheritable.
Result<void> move_fd(int fd, int target);
void safe_close(int fd);

// own temporary descriptors across early returns. release is reserved for the
// point where ownership passes to a caller or a redirection's target descriptor.
class ScopedFd {
   public:
    explicit ScopedFd(int fd = -1) : fd_(fd) {
    }

    ~ScopedFd() {
        safe_close(fd_);
    }

    ScopedFd(const ScopedFd&) = delete;
    ScopedFd& operator=(const ScopedFd&) = delete;

    ScopedFd(ScopedFd&& other) noexcept : fd_(other.release()) {
    }

    ScopedFd& operator=(ScopedFd&& other) noexcept {
        if (this != &other) {
            safe_close(fd_);
            fd_ = other.release();
        }
        return *this;
    }

    int get() const {
        return fd_;
    }

    int release() {
        int released = fd_;
        fd_ = -1;
        return released;
    }

   private:
    int fd_;
};

// Keep internal files and redirection backups outside the shell's descriptor namespace.
// Their numbers can change when a nested command refers to the same descriptor.
class PrivateFd {
   public:
    explicit PrivateFd(bool protect = true);
    ~PrivateFd();
    PrivateFd(const PrivateFd&) = delete;
    PrivateFd& operator=(const PrivateFd&) = delete;

    static bool contains(int fd);
    static bool preserve(const Command& command);

    int get() const {
        return file.get();
    }
    void reset(ScopedFd replacement = ScopedFd{}) {
        file = std::move(replacement);
    }

   private:
    ScopedFd file;
    PrivateFd* next;
    PrivateFd** link;
    static thread_local PrivateFd* active;
};

enum class DirectoryMode : std::uint8_t {
    Existing,
    Create,
    TemporaryRoot
};
ScopedFd open_storage_directory(const std::filesystem::path& path,
                                DirectoryMode mode = DirectoryMode::Existing);
ScopedFd open_storage_file(int directory, const std::filesystem::path& name, int flags,
                           bool private_only = false);
ScopedFd open_storage_path(std::filesystem::path& path, int flags, bool allow_alias);

// Save the destination after open succeeds. An open that returned the destination found it closed.
using SaveDescriptor = std::function<Result<void>(int fd, bool was_closed)>;
Result<void> redirect_fd(const std::string& file, int target_fd, int flags,
                         bool force_overwrite = false, const SaveDescriptor& save = {});
Result<void> set_close_on_exec(int fd);
// A read of FD failed because no data is available. Remove O_NONBLOCK from FD, as Bash does.
// Return true when the caller can read again.
bool retry_blocking_read(int fd);
Result<void> create_pipe_cloexec(int pipe_fds[2]);
void close_pipe(int pipe_fds[2]);
// A stream relay must close all descriptors except its endpoints.
void for_each_open_fd(const std::function<void(int)>& visit);
void close_unrelated(int pipe_fd, const std::vector<int>& files);

// True for a logical path of the current directory: an absolute path that has no dot or
// dot-dot component and names the current directory. POSIX accepts only such a value of PWD.
bool names_current_directory(const std::string& path, bool allow_dot_segments = false);

// Append the input of FD to OUTPUT up to the end. A signal that ends the shell or the command
// also ends a wait for a pipe or a terminal. The call then fails with EINTR.
bool read_to_end(int fd, std::string& output);
Result<void> write_file_content(const std::string& path, std::string_view content);
Result<std::string> read_file_content(const std::string& path, bool require_regular_file = false);

// Each active script owns its input until its execution ends.
struct ScriptInput {
    Result<std::string> prepare(const std::string& path, bool require_regular_file = false);
    bool streaming() const {
        return descriptor.get() >= 0;
    }
    int execute(bool sourced, bool prompts, int initial_status,
                std::string_view pending = {}) const;
    int error = 0;
    int failed_descriptor = -1;

   private:
    PrivateFd descriptor;
};
Result<void> write_all(int fd, std::string_view data);
Result<void> setup_here_document_stdin(std::string_view content, int target_fd);
Result<void> setup_here_string_stdin(const std::string& here_string, int target_fd);
bool should_noclobber_prevent_overwrite(const std::string& filename, bool force_overwrite = false);
bool command_exists(const std::string& command_path);
bool resolves_to_executable(const std::string& name, const std::string& cwd);
bool token_has_explicit_path_hint(const std::string& value);
std::filesystem::path expand_shell_path_token(const std::string& value, const std::string& cwd,
                                              const std::string& previous_directory);
std::string resolve_shell_token_path(const std::string& value, const std::string& cwd,
                                     const std::string& previous_directory);
std::string resolve_existing_shell_directory_token(const std::string& value, const std::string& cwd,
                                                   const std::string& previous_directory);
bool is_auto_cd_directory_token(const std::string& value, const std::string& cwd,
                                const std::string& previous_directory);
std::filesystem::path normalize_override_path(std::string_view raw_value);

struct PathHashEntry {
    std::string command;
    std::string path;
    std::uint64_t hits;
    bool manually_added;
    bool needs_recheck = false;
    std::uint64_t sequence = 0;
};

// HOME, or the account home when HOME is unset or empty. Empty when neither exists.
std::filesystem::path find_user_home();
const std::filesystem::path& g_user_home_path();

const std::filesystem::path& g_cjsh_config_path();

const std::filesystem::path& g_cjsh_cache_path();

const std::filesystem::path& g_cjsh_profile_path();
const std::filesystem::path& g_cjsh_env_path();
const std::filesystem::path& g_cjsh_source_path();
const std::filesystem::path& g_cjsh_logout_path();

const std::filesystem::path& g_cjsh_profile_alt_path();
const std::filesystem::path& g_cjsh_env_alt_path();
const std::filesystem::path& g_cjsh_source_alt_path();
const std::filesystem::path& g_cjsh_logout_alt_path();

const std::filesystem::path& g_cjsh_history_path();
bool has_custom_history_path();
void finalize_history_path();

const std::filesystem::path& g_cjsh_first_boot_path();

const std::filesystem::path& g_cjsh_generated_completions_path();

std::vector<std::string> get_executables_in_path();
bool file_exists(const std::filesystem::path& path);
bool initialize_cjsh_directories();
bool completion_cache_available();
void initialize_history_storage();
std::string find_executable_in_path(const std::string& name);
// Give the absolute form of a path that a command search returned. An empty path stays empty.
std::string absolute_command_path(const std::string& path);
// The path of the system that finds each standard utility.
const std::string& default_utility_path();
std::string automatic_helper_path(std::string_view path);
// Search the default path of the system, as `command -p` does. PATH and the hash table do not
// change.
std::string find_executable_in_default_path(const std::string& name);
// Search an explicit PATH string without consulting or mutating the global hash cache.
std::string find_executable_in_path_string(const std::string& name, std::string_view path_value);

// Reuse PATH lookups while the editor redraws. Execution and explicit queries
// outside this scope always retain their normal filesystem validation.
class ScopedInteractivePathLookup {
   public:
    explicit ScopedInteractivePathLookup(bool passive = true);
    ~ScopedInteractivePathLookup();
    ScopedInteractivePathLookup(const ScopedInteractivePathLookup&) = delete;
    ScopedInteractivePathLookup& operator=(const ScopedInteractivePathLookup&) = delete;

   private:
    bool previous_passive_;
};

void reset_interactive_path_cache();
void prepare_prompt_path_cache();
// Changes when a PATH lookup or the candidate list can give a different result.
std::uint64_t path_lookup_generation();

// Names only: callers must check executability after matching a candidate.
std::vector<std::string> get_path_completion_candidates();
std::vector<std::string> get_path_completion_candidates_with_prefix(std::string_view prefix,
                                                                    bool case_sensitive);
std::string resolve_executable_for_execution(const std::string& name);
std::string resolve_executable_readonly(const std::string& name);
// Only the platform can identify the running image independently of the environment.
std::string running_executable_path();
std::string resolve_cjsh_executable_path(const std::vector<std::string>& startup_args = {});
std::string resolve_cjsh_argv0(const std::vector<std::string>& startup_args = {},
                               const std::string& executable_path = {});
bool hash_executable(const std::string& name, std::string* resolved_path = nullptr);
bool set_path_hash_entry(const std::string& name, const std::string& path);
bool remove_path_hash_entry(const std::string& name);
std::optional<std::string> get_path_hash_entry(const std::string& name, bool current_only = false);
std::vector<PathHashEntry> get_path_hash_entries();
void reset_path_hash();
// Retain the last paths for display. Search again when the shell executes a command.
void recheck_path_hash_after_cd();

std::string safe_current_directory();
std::string formatted_current_directory(bool abbreviate_home, bool basename_only);

bool create_profile_file(const std::filesystem::path& target_path = g_cjsh_profile_path());
bool create_env_file(const std::filesystem::path& target_path = g_cjsh_env_path());
bool create_source_file(const std::filesystem::path& target_path = g_cjsh_source_path());
bool create_logout_file(const std::filesystem::path& target_path = g_cjsh_logout_path());

bool is_first_boot();

void process_profile_files();
void process_env_files();
void process_posix_env_file();
void process_logout_file();
void process_source_files();
}  // namespace cjsh_filesystem

#endif  // CJSH_CORE_SRC_FILESYSTEM_CJSH_FILESYSTEM_H
