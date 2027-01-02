/*
  shell.h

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

#ifndef CJSH_CORE_SRC_SHELL_SHELL_H
#define CJSH_CORE_SRC_SHELL_SHELL_H

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <termios.h>

#include "dialect_options.h"  // IWYU pragma: export
#include "dialect_services.h"
#include "dialect_state.h"  // IWYU pragma: export
#include "error_out.h"
#include "parser.h"
#include "shell_dialect.h"
#include "shell_option.h"  // IWYU pragma: export
#include "signal_handler.h"

namespace cjsh_filesystem {
struct ScriptInput;
}

namespace cjsh_env {
struct PreparedCommand;
}

class Exec;
class Built_ins;
class ShellScriptInterpreter;
struct Command;

enum class HookType : std::uint8_t {
    Precmd,
    Preexec,
    Chpwd,
    Idle,
    Count
};

struct HookTypeDescriptor {
    HookType type;
    const char* name;
};

const std::array<HookTypeDescriptor, static_cast<size_t>(HookType::Count)>&
get_hook_type_descriptors();
std::optional<HookType> parse_hook_type(const std::string& name);

class Shell {
   public:
    Shell();
    ~Shell();
    void run_exit_handlers(int status);
    // Run the EXIT trap that this subshell set. Return the exit status that results.
    int run_exit_trap(int status);
    // True while this process runs its exit hooks or its EXIT trap.
    bool running_exit_handlers() const;
    // The exit status of a usage error in this child process if an EXIT trap started the child.
    // As in Bash, it is $? at the start of the last trap action, also after that action ended.
    std::optional<int> exit_trap_child_status() const;
    void note_trap_action(int entry_status) {
        trap_entry_status = entry_status;
    }
    bool main_exit_handlers_active() const {
        return main_exit_handlers_started;
    }
    bool has_active_exit_handlers() const;
    // Run shell text. With INPUT_TEXT, the text is shell input, and set -v writes its lines.
    int execute(const std::string& script, bool skip_validation = false, size_t first_line = 0,
                bool input_text = false);
    // Run each complete command of the shell input in turn. The syntax tree decides
    // where each one ends.
    int execute_commands(const std::string& script, size_t first_line = 0);
    int execute_command(std::vector<std::string> args);
    int execute_prepared_command(cjsh_env::PreparedCommand command);
    void trace_command(const Command& command) const;
    void trace_command(const std::vector<std::string>& args, size_t assignment_count) const;
    int execute_script_file(const std::filesystem::path& path, bool optional = false);
    int execute_script_content(const std::string& content, const std::string& source_path,
                               const std::string& sourced_as = {},
                               const cjsh_filesystem::ScriptInput* input = nullptr);

    SignalProcessingResult process_pending_signals(bool reap_children = true);
    void setup_interactive_handlers();
    void mark_terminal_dirty() {
        prompt_terminal_dirty.store(true, std::memory_order_relaxed);
    }
    void recover_prompt_terminal();
    bool suspend() const;
    bool manages_terminal() const;
    // Give the terminal back to the process group that owned it at startup. With
    // `rejoin`, also move this shell into that group, as before exec. Returns true
    // when the terminal was handed back.
    bool return_terminal_to_original_group(bool rejoin) const;
    // Undo return_terminal_to_original_group(true) after an exec failed.
    void retake_terminal_after_failed_exec() const;
    bool is_job_control_enabled() const {
        return job_control_enabled;
    }
    // Subshells keep the signal policy of the job. A substitution suspends it.
    bool monitors_job_signals() const {
        return get_shell_option(ShellOption::Monitor) && !job_control_suspended;
    }
    // True when monitor mode gives a command substitution its own process group.
    bool monitor_groups_substitutions() const {
        return monitors_job_signals() && !SignalHandler::has_controlling_terminal();
    }
    void inherit_job_process_group();
    void suspend_job_control();
    bool set_job_control_enabled(bool enabled);

    void set_interactive_mode(bool flag);
    void begin_interactive_input() {
        interactive_input_started = true;
    }
    bool get_interactive_mode() const {
        return interactive_mode;
    }
    void set_abbreviations(const std::unordered_map<std::string, std::string>& new_abbreviations);
    std::unordered_map<std::string, std::string>& get_abbreviations();
    void apply_abbreviations_to_line_editor();
    void set_aliases(const std::unordered_map<std::string, std::string>& new_aliases);
    std::unordered_map<std::string, std::string>& get_aliases() {
        return parser->get_aliases();
    }

    std::vector<std::string>& get_directory_stack();

    void register_hook(HookType hook_type, const std::string& function_name);
    void unregister_hook(HookType hook_type, const std::string& function_name);
    std::vector<std::string> get_hooks(HookType hook_type) const;
    void clear_hooks(HookType hook_type);
    void execute_hooks(HookType hook_type, const std::vector<std::string>& arguments = {});
    int execute_dialect_hooks(const std::string& event,
                              const std::vector<std::string>& arguments = {});

    using OptionSnapshot = config::OptionSnapshot;

    static bool is_session_interactive_option(ShellOption option);
    OptionSnapshot capture_option_snapshot() const;
    void apply_scoped_dialect_options(config::ShellDialect target,
                                      const config::StickyDialectPtr& context);
    void capture_scoped_dialect_options(config::StickyDialectContext& context) const;
    void restore_option_snapshot(const OptionSnapshot& snapshot);
    void restore_local_options(const OptionSnapshot& snapshot);
    void sync_exported_options();

    void apply_startup_options(const std::vector<std::pair<std::string, bool>>& options);
    void set_shell_option(ShellOption option, bool value);
    DialectState dialect_state;
    DialectService<DialectEditor> editors;
    DialectService<DialectHistory> histories;
    DialectService<DialectModules> module_sets;

    DialectEditor& dialect_editor() {
        return editors.get(config::active_profile().editor);
    }
    DialectHistory& dialect_history() {
        return histories.get(config::active_profile().history);
    }
    DialectModules& dialect_modules() {
        return module_sets.get(config::active_profile().modules);
    }
    class EmulationScope {
       public:
        explicit EmulationScope(Shell& owner,
                                const std::shared_ptr<const DialectEmulation>& sticky = {});
        ~EmulationScope();
        EmulationScope(const EmulationScope&) = delete;
        EmulationScope& operator=(const EmulationScope&) = delete;

       private:
        Shell& owner;
        const DialectOptions& mapping;
        std::string_view emulation;
        config::DialectOptionState::LocalFlags local_flags;
        std::shared_ptr<const DialectEmulation> previous;
        std::array<bool, static_cast<size_t>(ShellOption::Count)> values;
        std::array<bool, static_cast<size_t>(ShellOption::Count)> explicit_values;
        bool restore;
    };
    void set_globignore_dotglob(bool enabled);
    bool dialect_option(ShellOption option, config::ShellDialect dialect) const {
        const auto index = static_cast<size_t>(option);
        const auto& profile = config::dialect_profile(dialect);
        if (option == ShellOption::Extglob &&
            profile.policy.expansion.extended_glob_option == option) {
            return extglob_override.value_or(profile.option_default(option));
        }
        return explicit_shell_options[index] && !profile.fixed_options[index]
                   ? shell_options[index]
                   : profile.option_default(option);
    }
    bool get_shell_option(ShellOption option) const {
        switch (option) {
            case ShellOption::Errexit:
            case ShellOption::Noclobber:
            case ShellOption::Nounset:
            case ShellOption::Xtrace:
            case ShellOption::Verbose:
            case ShellOption::Noglob:
            case ShellOption::Allexport:
            case ShellOption::Pipefail:
            case ShellOption::Nolog:
                return dialect_option(option, config::shell_dialect());
            case ShellOption::Noexec:
            case ShellOption::Monitor:
            case ShellOption::Ignoreeof:
                return shell_options[static_cast<size_t>(option)];
            default:
                return get_dynamic_shell_option(option);
        }
    }
    void set_errexit_severity(const std::string& severity);
    std::string get_errexit_severity() const;
    bool should_abort_on_nonzero_exit(int exit_code) const;
    // true in a context where errexit does not apply, such as an if condition.
    bool errexit_suppressed() const {
        return errexit_suppression_depth != 0;
    }
    class ErrexitScope {
       public:
        enum class Mode : std::uint8_t {
            Inherit,
            Suppress,
            Independent
        };
        explicit ErrexitScope(Shell* shell, bool suppress = true)
            : ErrexitScope(shell, suppress ? Mode::Suppress : Mode::Inherit) {
        }
        ErrexitScope(Shell* shell, Mode mode) : shell_(mode == Mode::Inherit ? nullptr : shell) {
            if (shell_) {
                previous_ = shell_->errexit_suppression_depth;
                shell_->errexit_suppression_depth = mode == Mode::Suppress ? previous_ + 1 : 0;
            }
        }
        ~ErrexitScope() {
            if (shell_) {
                shell_->errexit_suppression_depth = previous_;
            }
        }
        ErrexitScope(const ErrexitScope&) = delete;
        ErrexitScope& operator=(const ErrexitScope&) = delete;

       private:
        Shell* shell_;
        unsigned previous_ = 0;
    };

    std::unordered_set<std::string> get_available_commands() const;
    std::string get_previous_directory() const;
    Built_ins* get_builtins() {
        return builtins.get();
    }
    ShellScriptInterpreter* get_interpreter() {
        return interpreter.get();
    }
    Parser* get_parser() {
        return parser.get();
    }
    pid_t get_shell_pid() const {
        return shell_pid;
    }

    std::unique_ptr<Exec> executor;

   private:
    void change_shell_option(ShellOption option, bool value);
    void setup_signal_handlers();
    void save_terminal_state();
    void restore_terminal_state();
    void setup_job_control();
    bool reclaim_terminal() const;
    bool is_errexit_enabled() const;
    bool get_dynamic_shell_option(ShellOption option) const;

    int check_syntax(const std::string& script, size_t first_line);

    bool interactive_mode = false;
    pid_t shell_pid;
    bool interactive_input_started = false;
    void execute_exit_trap_and_hooks(int status, bool allow_hooks);
    // The process that ran the exit handlers. A subshell of an exit hook has another pid.
    pid_t exit_handlers_pid = 0;
    // $? at the start of the last exit handler or trap action. Child processes inherit it.
    int trap_entry_status = 0;
    // The exit handlers of the main shell started. Its children keep this value.
    bool main_exit_handlers_started = false;
    int shell_terminal = -1;
    bool owns_shell_terminal = false;
    pid_t shell_pgid = 0;
    // The process group that owned the terminal foreground when this shell started.
    pid_t original_pgid = 0;
    struct termios shell_tmodes;
    bool terminal_state_saved = false;
    std::atomic<bool> prompt_terminal_dirty{true};
    bool job_control_enabled = false;
    // True in a substitution child, which keeps the monitor option without job control.
    bool job_control_suspended = false;
    bool interactive_job_control_available = false;
    // The process of a script with monitor mode that gives the terminal to its jobs, or 0.
    pid_t script_terminal_owner = 0;

    std::unique_ptr<SignalHandler> signal_handler;
    std::unique_ptr<Built_ins> builtins;
    std::unique_ptr<Parser> parser;
    std::unique_ptr<ShellScriptInterpreter> interpreter;

    std::unordered_map<std::string, std::string> abbreviations;
    std::array<bool, static_cast<size_t>(ShellOption::Count)> shell_options{};
    std::array<bool, static_cast<size_t>(ShellOption::Count)> explicit_shell_options{};
    // Zsh uses the Extglob slot for extendedglob and KshGlob for the parser.
    std::optional<bool> extglob_override;
    std::vector<std::string> directory_stack;
    ErrorSeverity errexit_severity_level = ErrorSeverity::ERROR;
    unsigned errexit_suppression_depth = 0;

    struct HookEntry {
        std::string target;
        config::StickyDialectPtr sticky_dialect;
    };
    std::array<std::vector<HookEntry>, static_cast<size_t>(HookType::Count)> hooks;
};

extern std::unique_ptr<Shell> shell;

int read_exit_code_or(int fallback);

#endif  // CJSH_CORE_SRC_SHELL_SHELL_H
