/*
  shell.h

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
#include <unistd.h>

#include "error_out.h"
#include "parser.h"
#include "shell_dialect.h"
#include "signal_handler.h"
#include "zsh_editor.h"
#include "zsh_history.h"
#include "zsh_modules.h"

namespace cjsh_env {
struct PreparedCommand;
}

class Exec;
class Built_ins;
class ShellScriptInterpreter;
struct Command;

enum class ShellOption : std::uint8_t {
    Errexit,
    Noclobber,
    Nounset,
    Xtrace,
    Verbose,
    Noexec,
    Noglob,
    Globstar,
    Allexport,
    Huponexit,
    Pipefail,
    Monitor,
    Hashall,
    Notify,
    Ignoreeof,
    Nolog,
    Vi,
    Emacs,
    Extglob,
    KshGlob,
    ExpandAliases,
    BraceExpand,
    HistExpand,
    Autocd,
    Errtrace,
    Nullglob,
    Failglob,
    Dotglob,
    Nocaseglob,
    Nocasematch,
    Globskipdots,
    InheritErrexit,
    Promptvars,
    Checkwinsize,
    Functrace,
    Physical,
    History,
    PatsubReplacement,
    Globasciiranges,
    Lastpipe,
    Cmdhist,
    Histappend,
    InteractiveComments,
    Sourcepath,
    Progcomp,
    AssocExpandOnce,
    Extdebug,
    XpgEcho,
    Execfail,
    ShiftVerbose,
    CdableVars,
    LoginShell,
    VarredirClose,
    Hostcomplete,
    Checkhash,
    LocalvarInherit,
    LocalvarUnset,
    ShortLoops,
    ShortRepeat,
    ShWordSplit,
    GlobSubst,
    BraceCcl,
    NumericGlobSort,
    CaseMatch,
    Equals,
    PrintEightBit,
    RcExpandParam,
    BadPattern,
    AppendCreate,
    AppendHistory,
    ExtendedHistory,
    IncAppendHistory,
    IncAppendHistoryTime,
    ClobberEmpty,
    KshArrays,
    KshZeroSubscript,
    AliasFuncDef,
    FunctionArgZero,
    Rcs,
    Beep,
    CheckJobs,
    CheckRunningJobs,
    AutoContinue,
    AutoList,
    AlwaysToEnd,
    AutoMenu,
    CompleteInWord,
    ListAmbiguous,
    MenuComplete,
    BgNice,
    ListTypes,
    HashDirs,
    PathDirs,
    PushdSilent,
    Interactive,
    Zle,
    LocalOptions,
    LocalPatterns,
    LocalTraps,
    PosixAliases,
    PosixBuiltins,
    GlobalExport,
    ShGlob,
    PromptSubst,
    PromptPercent,
    PromptBang,
    Multibyte,
    Multios,
    ShNullCmd,
    CshNullCmd,
    Count
};

struct ZshEmulation {
    std::string_view name = "zsh";
    bool reset = false;
    std::vector<std::pair<ShellOption, bool>> overrides;
};

class ZshTrapScope;

struct ZshState {
    config::ZshOptionState options;
    ZshEditor editor;
    ZshHistory history;
    ZshModules modules;
    ZshTrapScope* trap_scope = nullptr;
    bool explicit_exit = false;
    char* const* process_argv = nullptr;
    void set_job_title(std::string_view title) const;

    struct TerminalSize {
        int rows = -1;
        int columns = -1;
        int default_rows = 24;
        int default_columns = 80;

        int dimension(const std::string& name) const {
            if (rows < 0) {
                return 0;
            }
            if (name == "LINES") {
                return rows > 0 ? rows : default_rows;
            }
            return columns > 0 ? columns : default_columns;
        }
    } terminal;

    std::unordered_set<int> foreground_jobs;
    std::vector<std::pair<pid_t, int>> background_reports;
    bool update_job_marks = true;
    std::optional<std::uint64_t> jobs_checked_at;

    // Simple commands trace to the caller's descriptor. Functions use their own stderr.
    struct Trace {
        int output = STDERR_FILENO;
        const std::string* assignment = nullptr;
    } trace;
    class TraceScope {
       public:
        TraceScope(Trace& active, Trace next)
            : current(active), saved(std::exchange(active, next)) {
        }
        ~TraceScope() {
            current = saved;
        }
        TraceScope(const TraceScope&) = delete;
        TraceScope& operator=(const TraceScope&) = delete;

       private:
        Trace& current;
        Trace saved;
    };
    using AliasMap = std::unordered_map<std::string, std::string>;
    AliasMap global_aliases;
    AliasMap suffix_aliases;
    const AliasMap::value_type* suffix_alias(const std::string& name) const;
    std::string substitution_pattern;
    std::string substitution_replacement;
    struct Location {
        std::string file;
        size_t line = 0;

        std::string text() const {
            return file + ":" + std::to_string(line);
        }
    };
    struct Frame {
        std::string_view context;
        std::string name;
        Location caller;
        Location call_file;
        Location source;
    };
    std::vector<Frame> evaluations;

    const Frame* active_frame() const;
    Location definition_location(std::string_view file, size_t line) const;
};

// A shell command can occupy a job number without appearing in the jobs listing.
class ZshJobScope {
   public:
    explicit ZshJobScope(bool reuse, bool source = false);
    ~ZshJobScope();
    ZshJobScope(const ZshJobScope&) = delete;
    ZshJobScope& operator=(const ZshJobScope&) = delete;

   private:
    ZshState* owner = nullptr;
    int slot = 0;
    bool update_marks = false;
};

class ZshEvaluation {
   public:
    explicit ZshEvaluation(std::string_view context, std::string_view name = {},
                           std::string_view source = {}, size_t line = 0);
    ~ZshEvaluation();
    ZshEvaluation(const ZshEvaluation&) = delete;
    ZshEvaluation& operator=(const ZshEvaluation&) = delete;

   private:
    ZshState* owner_ = nullptr;
    std::optional<ZshJobScope> job;
};

struct ShellOptionDescriptor {
    ShellOption option;
    char short_flag;
    const char* name;
    bool shopt = false;
    bool bash_only = false;
    bool zsh_only = false;

    bool available() const {
        return (!bash_only || config::is_bash_mode()) && (!zsh_only || config::is_zsh_mode());
    }
};

const std::array<ShellOptionDescriptor, static_cast<size_t>(ShellOption::Count)>&
get_shell_option_descriptors();
std::optional<ShellOption> parse_shell_option(const std::string& name);
std::optional<ShellOption> parse_shopt_option(const std::string& name);
std::optional<ShellOption> parse_shell_option_short(char short_flag);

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
                               const std::string& sourced_as = {});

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
    // True when monitor mode gives a command substitution its own process group.
    bool monitor_groups_substitutions() const {
        return shell_options[static_cast<size_t>(ShellOption::Monitor)] && !job_control_suspended &&
               !SignalHandler::has_controlling_terminal();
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
    int execute_zsh_hooks(const std::string& event, const std::vector<std::string>& arguments = {});

    struct OptionSnapshot {
        std::array<bool, static_cast<size_t>(ShellOption::Count)> values{};
        std::array<bool, static_cast<size_t>(ShellOption::Count)> explicit_flags{};
        config::ZshOptionState zsh_options;
        bool extglob = false;
        bool history_expansion = false;
    };

    static bool is_session_interactive_option(ShellOption option);
    OptionSnapshot capture_option_snapshot() const;
    void apply_scoped_dialect_options(config::ShellDialect target,
                                      const config::StickyDialectPtr& context);
    std::vector<std::pair<ShellOption, bool>> collect_scoped_option_overrides(
        config::ShellDialect target) const;
    void restore_option_snapshot(const OptionSnapshot& snapshot);

    void apply_startup_options(const std::vector<std::pair<std::string, bool>>& options);
    void set_shell_option(ShellOption option, bool value);
    ZshState zsh;
    class ZshOptionScope {
       public:
        explicit ZshOptionScope(Shell& owner,
                                const std::shared_ptr<const ZshEmulation>& sticky = {});
        ~ZshOptionScope();
        ZshOptionScope(const ZshOptionScope&) = delete;
        ZshOptionScope& operator=(const ZshOptionScope&) = delete;

       private:
        Shell& owner;
        std::string_view emulation;
        std::shared_ptr<const ZshEmulation> previous;
        std::array<bool, static_cast<size_t>(ShellOption::Count)> values;
        std::array<bool, static_cast<size_t>(ShellOption::Count)> explicit_values;
        bool restore;
    };
    void set_globignore_dotglob(bool enabled);
    bool get_shell_option(ShellOption option) const {
        switch (option) {
            case ShellOption::Errexit:
            case ShellOption::Noclobber:
            case ShellOption::Nounset:
            case ShellOption::Xtrace:
            case ShellOption::Verbose:
            case ShellOption::Noexec:
            case ShellOption::Noglob:
            case ShellOption::Allexport:
            case ShellOption::Pipefail:
            case ShellOption::Monitor:
            case ShellOption::Ignoreeof:
            case ShellOption::Nolog:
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
        explicit ErrexitScope(Shell* shell, bool suppress = true)
            : shell_(suppress ? shell : nullptr) {
            if (shell_) {
                ++shell_->errexit_suppression_depth;
            }
        }
        ~ErrexitScope() {
            if (shell_) {
                --shell_->errexit_suppression_depth;
            }
        }
        ErrexitScope(const ErrexitScope&) = delete;
        ErrexitScope& operator=(const ErrexitScope&) = delete;

       private:
        Shell* shell_;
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

    int check_syntax(const std::string& script);

    bool interactive_mode = false;
    pid_t shell_pid;
    bool interactive_input_started = false;
    void execute_exit_trap_and_hooks(int status, bool allow_hooks);
    // The process that ran the exit handlers. A subshell of an exit hook has another pid.
    pid_t exit_handlers_pid = 0;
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
