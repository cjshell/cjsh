/*
  shell_env.h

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

#ifndef CJSH_CORE_SRC_SHELL_SHELL_ENV_H
#define CJSH_CORE_SRC_SHELL_SHELL_ENV_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "variable_manager.h"

struct passwd;
class Shell;

namespace config {
struct DialectProfile;
// Return the ordinary global binding while the selected dialect supplies its own value.
VariableManager::DialectBinding* hidden_dialect_binding(std::string_view name);
enum class ExitConfirmationMode : std::uint8_t {
    Smart,
    Always,
    Never
};

extern bool login_mode;
extern bool interactive_mode;
extern bool force_interactive;
extern bool execute_command;
// The commands come from standard input: no -c option and no script operand.
extern bool commands_from_stdin;
extern std::string cmd_to_execute;
extern bool no_exec;
extern bool no_config;
extern bool no_system_paths;
extern std::string config_directory;
extern bool cache_persistence_enabled;
extern bool history_persistence_enabled;
extern bool colors_enabled;
extern bool source_enabled;
extern bool completions_enabled;
extern bool completion_learning_enabled;
extern std::optional<bool> smart_cd_override;
bool smart_cd_enabled();
extern bool extglob_enabled;
extern bool syntax_highlighting_enabled;
extern bool show_version;
extern bool show_help;
extern bool minimal_mode;
extern bool show_startup_time;
extern bool secure_mode;
extern bool show_title_line;
extern bool history_enabled;
extern bool history_expansion_enabled;
extern bool newline_after_execution;
extern bool suppress_sh_warning;
extern bool status_line_enabled;
extern bool status_reporting_enabled;
extern bool error_suggestions_enabled;
extern bool prompt_vars_enabled;
extern long idle_timeout_seconds;
extern long prompt_refresh_seconds;
extern ExitConfirmationMode exit_confirmation_mode;
}  // namespace config

namespace cjsh_env {

void setup_environment_variables(const char* argv0 = nullptr);
void setup_path_variables(const std::string& paths_file = "/etc/paths",
                          const std::string& paths_directory = "/etc/paths.d");

std::string get_shell_variable_value(const std::string& name);
std::string get_shell_variable_value(const char* name);
bool shell_variable_is_set(const std::string& name);
bool shell_variable_is_set(const char* name);
bool set_shell_variable_value(const std::string& name, const std::string& value);
bool unset_shell_variable_value(const std::string& name);
bool set_shell_or_local_variable_value(Shell* shell, const std::string& name,
                                       const std::string& value, bool append = false);
bool unset_shell_or_local_variable_value(Shell* shell, const std::string& name);

std::string pre_execution_prompt();
bool update_terminal_dimensions();
void sync_env_vars_from_system(Shell& shell);
std::unordered_map<std::string, std::string>& env_vars();
void mirror_set_to_process_env(const std::string& name, const std::string& value);
// Keep the process name cache current when the shell changes the environment.
int set_process_env(const char* name, const char* value, int overwrite);
int unset_process_env(const std::string& name);
// A false result rules out a process value. Use getenv to confirm a possible match.
bool process_env_may_have(const std::string& name);
// True if the visible variable NAME supplies its own value to the environment.
bool supplies_process_env(const std::string& name);
void mirror_unset_from_process_env(const std::string& name);
void mark_exported(const std::string& name);
void forget_exported(const std::string& name);  // Leaves the environment unchanged.
void unmark_exported(const std::string& name);
bool is_marked_exported(const std::string& name);
std::vector<std::string> exported_variable_names();
std::string quote_shell_value(const std::string& value);
// The value formats that bash prints. Each one gives $'...' text when the value
// has a character that is not printable.
bool value_needs_ansi_quote(std::string_view value);
enum class AnsiQuoteStyle : std::uint8_t {
    Default,
    Octal
};
std::string quote_ansi_value(std::string_view value,
                             AnsiQuoteStyle style = AnsiQuoteStyle::Default);
// "..." text, as in the declare -p output.
std::string quote_declared_value(std::string_view value);
// The bare value when no character is special, or '...' text, as in the set output.
std::string quote_reusable_value(std::string_view value);
// The (...) text of an array, as in the declare -p and set output. Bash writes a
// space after each element of an associative array.
std::string format_array_assignment(const std::vector<std::pair<std::string, std::string>>& entries,
                                    bool associative);
// '...' text, as in the ${name@Q} result.
std::string quote_single_value(std::string_view value);
// One word of the xtrace output.
std::string quote_trace_value(std::string_view value);
// A backslash before each special character, as in the printf %q result.
std::string quote_backslash_value(std::string_view value);

namespace detail {
enum class ExitReason : std::uint8_t {
    None,
    Requested,
    Command,
    Errexit,
    ScriptError,
    InvalidStatus
};
extern ExitReason g_exit_reason;
extern std::uint64_t g_special_var_epoch;
}  // namespace detail

inline bool exit_requested() {
    return detail::g_exit_reason != detail::ExitReason::None;
}

inline bool script_error_requested() {
    return detail::g_exit_reason == detail::ExitReason::ScriptError ||
           detail::g_exit_reason == detail::ExitReason::Errexit;
}

// True while the shell exits and the EXIT trap must see the parameters and variables of the
// function that exits. A script error ends the function first, as in Bash. An exit in an exit
// hook does not change what the trap sees.
bool exit_keeps_function_context();

inline std::uint64_t special_var_epoch() {
    return detail::g_special_var_epoch;
}

inline void invalidate_special_var_cache() {
    ++detail::g_special_var_epoch;
}

void set_underscore_variable(std::string_view value);

// Record the main thread's stack position. Call it once, at the start of main.
void record_stack_base(const void* base);
// Refresh the budget after ulimit changes the stack limit. Keep the original stack position.
void refresh_stack_budget();
// True when nested functions, eval, or source have used most of the main stack.
// Other shells crash with a stack overflow here. cjsh stops the command instead.
bool stack_nearly_exhausted();
void request_exit();
// The exit or exec builtin ends the shell. A function that runs it keeps its prefix variables.
void request_command_exit();
// The exit builtin got an invalid status. The function ends before the EXIT trap runs.
void request_invalid_exit(int status);
void clear_exit_request();
void set_exit_code(int status);
std::optional<int> get_exit_code();
void clear_exit_code();
// A fatal script error terminates a noninteractive shell in both dialects.
int script_error_exit(int status);
// An errexit failure ends the shell. The cjsh dialect keeps an interactive shell.
int errexit_exit(int status);
int parameter_error_exit();
// POSIX shell errors terminate a noninteractive execution environment, independent of -e.
int posix_error_exit(int status);
// An assignment or expansion error. An interactive POSIX shell skips the rest of the line.
int posix_line_error_exit(int status);
// An assignment to a readonly variable ends a noninteractive POSIX or Zsh script.
int readonly_assignment_exit(const std::vector<std::string>& args = {}, size_t first = 0);

bool startup_active();
void set_startup_active(bool value);

std::uint64_t command_sequence();
void increment_command_sequence();

void reset_shell_state();

std::optional<std::string_view> find_path_assignment_override(
    const std::vector<std::pair<std::string, std::string>>& env_assignments);

struct PreparedCommand {
    std::vector<std::string> args;
    std::vector<std::pair<std::string, std::string>> assignments;
    std::optional<bool> is_builtin;
    bool tail_exec = false;
    // `command -p`: search the default path of the system for the command.
    bool default_path = false;
    // The caller wrote the xtrace line. The `command` builtin sets this for the command it runs.
    bool traced = false;
    // A caller with only expanded words has no job text.
    std::optional<std::string> job_text;

    void set_args(std::vector<std::string> words, size_t assignment_count);
    const std::vector<std::string>& original_args() const {
        return prefixed_args.empty() ? args : prefixed_args;
    }

   private:
    std::vector<std::string> prefixed_args;
};

PreparedCommand prepare_command(std::vector<std::string> args);

// Apply the effect of a new value of NAME, or of its removal: a locale or GLOBIGNORE.
void variable_changed(std::string_view name);
bool variable_has_effect(std::string_view name);
// The value of GLOBIGNORE that the shell assigned. Like Bash, a value from the environment has no
// effect.
const std::string& active_globignore();

class TemporaryEnvAssignmentScope {
   public:
    TemporaryEnvAssignmentScope(Shell* shell,
                                const std::vector<std::pair<std::string, std::string>>& assignments,
                                bool persist = false, bool mirror_process_env = true);
    ~TemporaryEnvAssignmentScope();
    TemporaryEnvAssignmentScope(const TemporaryEnvAssignmentScope&) = delete;
    TemporaryEnvAssignmentScope& operator=(const TemporaryEnvAssignmentScope&) = delete;
    // Keep the assignment of NAME after the builtin, as V=1 export V does. VALUE replaces the
    // assigned value. Return false if the prefix of the active builtin has no such name.
    static bool keep(const std::string& name, const std::optional<std::string>& value,
                     bool make_readonly);
    // declare -x and declare -r keep the prefix variable of eval or source after that command, with
    // its last value. Return false if the variable is not from such a prefix.
    static bool keep_from_command(const std::string& name, bool make_readonly);
    // The value that a new local variable gets from the prefix assignment of a builtin, of its
    // function, or of a caller. Call this before the local exists. An ARRAY gets no value from a
    // caller.
    static std::optional<std::string> value_for_local(const std::string& name, bool array = false);
    // Return the export state before the first temporary assignment to the global binding.
    static bool exported_before_prefix(const std::string& name, std::optional<bool> hidden_export);
    // COMMAND runs with this prefix. printf -v, let, getopts and wait -p write their results to the
    // prefix variable, and also to the variable behind it. Only a declaration builtin keeps the
    // value of its prefix. The locals that eval and source declare behind a prefix of the same name
    // end with the command.
    void runs_builtin(const std::vector<std::string>& command);
    // End the prefix of the active declaration builtin or of set, or only its variable NAME. The
    // variable from before the prefix is visible again.
    static void end_own(const std::string& name = {});
    // Return the value of the prefix NAME of the active declaration, and end that prefix.
    static std::optional<std::string> take_own_value(const std::string& name);
    // True if that prefix hides a global variable NAME that has a value.
    static bool own_hides(const std::string& name);
    static bool own_hides_global_array(const std::string& name);
    // True if that prefix hides an array NAME of the current function.
    static bool own_hides_local_array(const std::string& name);
    // The prefix belongs to a function call, so a local of the function can take its place.
    void calls_function() {
        calls_function_ = true;
    }
    // Record a result for the variable behind the prefix. Without VALUE, the command unset it.
    static void record_result(const std::string& reference, std::optional<std::string> value,
                              std::optional<std::string> number = std::nullopt);
    // Assign a result of a builtin. Evaluate a subscript only once.
    static bool write_result(Shell* shell, std::string reference, const std::string& value);
    // Remove the innermost prefix assignment of NAME, which shows the previous variable again.
    static bool remove(const std::string& name);
    // True if export -n removed the export attribute of the visible prefix variable NAME. The
    // environment then holds the value from before the prefix.
    static bool hides_export(const std::string& name,
                             std::optional<size_t> local_frame = std::nullopt);
    // Remove the export attribute of the prefix variable NAME, or of the local in LOCAL_FRAME that
    // took its place. Return false if no prefix has such a variable.
    static bool unexport(const std::string& name, std::optional<size_t> local_frame = std::nullopt);
    static void export_again(const std::string& name,
                             std::optional<size_t> local_frame = std::nullopt);
    // Record which prefix variable a new local in LOCAL_FRAME takes the place of.
    static void local_created(const std::string& name, size_t local_frame);
    // The local in LOCAL_FRAME was unset. It took the place of a prefix variable, so the prefix
    // variable also ends. EXPORTED is the export attribute of the local before that.
    static void local_unset(const std::string& name, size_t local_frame, bool exported);

   private:
    struct Backup {
        std::string name;
        std::optional<std::string> process_value;
        std::optional<std::string> shell_value;
        std::vector<VariableManager::HidingBinding> hiding;
        // The exports that locals of the callers hide. A write to the prefix must not reach them.
        std::vector<VariableManager::SavedExport> outer_exports;
        std::optional<std::string> kept_value;
        struct Result {
            std::string reference;
            std::optional<std::string> value;
            // The number that an integer variable stored for VALUE.
            std::optional<std::string> number;
        };
        std::vector<Result> results;
        bool make_readonly = false;
        // declare -x or declare -r ran on the prefix variable of eval or source.
        bool keeps_last_value = false;
        // The array that the command assigned to such a variable.
        std::vector<VariableManager::HidingBinding> kept_array;
        // The old global had a declaration without a value, such as declare -i NAME.
        bool declared_unset = false;
        // A builtin with its own prefix declared a local during this command.
        bool keeps_local = false;
        bool exported = false;
        bool readonly = false;
        bool masked = false;
        bool unexported = false;
        // A local of the function did not take the place of this prefix variable.
        bool behind_local = false;
        // The local that took the place of this prefix variable was unset.
        bool local_was_unset = false;
        // The prefix variable has its own attributes. The old ones are in hiding.
        bool owns_attributes = false;
        // The function already had a name reference of this name, which the prefix does not hide.
        bool has_reference = false;
        // The prefix gave a plain value to a computed variable such as RANDOM.
        bool hides_dynamic = false;
        // The attributes that the declaration builtin gave to the prefix variable.
        std::uint16_t kept_attributes = 0;
        // The global variable after declare -g changed it behind this prefix.
        std::optional<VariableManager::DialectBinding> global;
    };

   public:
    // Gives declare -g the global variable that a prefix assignment hides.
    class HiddenGlobal {
       public:
        explicit HiddenGlobal(const std::string& name);
        ~HiddenGlobal();
        HiddenGlobal(const HiddenGlobal&) = delete;
        HiddenGlobal& operator=(const HiddenGlobal&) = delete;
        // False if no prefix hides a global variable of this name.
        bool exists() const {
            return backup_ != nullptr;
        }
        static bool any_prefix() {
            return active_ != nullptr;
        }
        bool is_integer() const;
        bool is_readonly() const {
            return backup_->global->declared_readonly;
        }
        bool is_associative() const {
            return exists() && backup_->global->associative.has_value();
        }
        bool is_array() const {
            return is_associative() || (exists() && backup_->global->indexed.has_value());
        }
        // Put the global variable in the place of the prefix value until this object ends.
        void show();

       private:
        void exchange();
        void show_new_export();

        TemporaryEnvAssignmentScope* scope_ = nullptr;
        Backup* backup_ = nullptr;
        bool shown_ = false;
        std::vector<VariableManager::SavedExport> saved_exports_;
        std::vector<size_t> bare_locals_;
    };

   private:
    Backup* find(const std::string& name);
    // True for the prefix of the function that owns LOCAL_FRAME, and of a builtin in that function.
    bool reaches(size_t local_frame) const {
        return depth_ == local_frame + 1 || (depth_ == local_frame && calls_function_);
    }
    static Backup* find_visible(const std::string& name,
                                std::optional<size_t> local_frame = std::nullopt);
    static Backup* find_result(const std::string& reference);
    void restore(Backup& backup);
    void restore_visible(Backup& backup);
    void keep_after_restore(Backup& backup) const;
    void take_last_value(Backup& backup) const;
    // Decide which local of the function stays after a builtin with a prefix of the same name.
    // Return its frame if it is the local that the builtin declared.
    std::optional<size_t> end_new_local(Backup& backup);
    void erase(Backup* backup) {
        (void)backups_.erase(backups_.begin() + (backup - backups_.data()));
    }
    // A persistent prefix changes and exports the local NAME, so the value ends with the function.
    // Return false if NAME is not a local variable.
    bool persist_in_local(const std::string& name, const std::string& value);
    // Remove the environment values of arrays, and give references their first targets.
    void end_persistent();
    void write_results_after_restore(const Backup& backup) const;
    static size_t function_depth();
    // The prefix of a function that runs exit stays active for the EXIT trap. An unset in the trap
    // then shows the previous variable again.
    void keep_for_exit();
    TemporaryEnvAssignmentScope(TemporaryEnvAssignmentScope&&) = default;

    Shell* shell_;
    bool mirror_process_env_ = true;
    const config::DialectProfile& profile_;
    // The mode at the start of the scope. A function can change it.
    bool restores_exports_ = false;
    bool keeps_results_ = false;
    bool declares_ = false;
    // The prefix belongs directly to a declaration builtin or to set.
    bool can_end_early_ = false;
    bool calls_function_ = false;
    std::vector<Backup> backups_;
    struct ExportedArray {
        std::string name;
        size_t frame;
        std::optional<std::string> previous;
    };
    std::vector<ExportedArray> exported_arrays_;  // local arrays that a persistent prefix changed
    std::vector<std::string> persisted_;          // global names that keep the value of the prefix
    std::vector<VariableManager::TiedPrefix> tied_backups_;
    size_t depth_ = 0;
    size_t saved_exports_ = 0;
    TemporaryEnvAssignmentScope* outer_ = nullptr;
    static TemporaryEnvAssignmentScope* active_;
    // The global that a HiddenGlobal shows in the place of the prefix variable.
    static const Backup* shown_global_;
};

bool is_valid_env_name(const std::string& name);
std::string_view ifs_separator(std::string_view ifs);
std::string get_ifs_delimiters();
std::string_view get_ifs_delimiters_view(std::string& storage);
size_t collect_env_assignments(const std::vector<std::string>& args,
                               std::vector<std::pair<std::string, std::string>>& env_assignments);
void apply_env_assignments(const std::vector<std::pair<std::string, std::string>>& env_assignments);
// Report the readonly names in a prefix and remove them. True when execution can continue:
// Bash runs a command without the assignment, and Zsh stops it.
bool remove_readonly_assignments(std::vector<std::pair<std::string, std::string>>& env_assignments,
                                 bool has_command);
// Split a configured command into its arguments. An argument, also the first, can be empty.
std::vector<std::string> parse_shell_command(const std::string& command);
std::vector<char*> build_exec_argv(const std::vector<std::string>& args);

class ReplacementShellLevel {
   public:
    ReplacementShellLevel();
    ~ReplacementShellLevel();
    ReplacementShellLevel(const ReplacementShellLevel&) = delete;
    ReplacementShellLevel& operator=(const ReplacementShellLevel&) = delete;

   private:
    std::string previous;
    bool was_set = false;
};

}  // namespace cjsh_env

// Bash ignores a NUL byte in the text of a script.
void remove_null_bytes(std::string& text);

bool recover_interactive_input(int status);
int handle_non_interactive_mode(const std::string& script_file, int initial_status = 0);

#endif  // CJSH_CORE_SRC_SHELL_SHELL_ENV_H
