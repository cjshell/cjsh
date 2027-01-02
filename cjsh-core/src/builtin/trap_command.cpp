/*
  trap_command.cpp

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

#include "trap_command.h"
#include <signal.h>
#include <unistd.h>

#include "builtin_help.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstddef>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>
#include "builtin.h"
#include "control_flow.h"
#include "error_out.h"
#include "function_evaluator.h"
#include "grammar_rules.h"
#include "interpreter.h"
#include "job_control.h"
#include "job_control_commands.h"
#include "numeric_utils.h"
#include "pipeline_status_utils.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"
#include "signal_handler.h"
#include "syntax_parser.h"
#include "syntax_printer.h"
#include "syntax_tree.h"

namespace {

struct ActiveTrapFrame {
    int entry_status = 0;
    size_t function_depth = 0;
    size_t source_depth = 0;
    bool exit_action = false;
};

struct TrapManagerState {
    std::unordered_map<int, std::string> traps;
    std::unordered_map<int, config::StickyDialectPtr> trap_dialects;
    std::unordered_map<int, TrapFunction> trap_functions;
    bool interrupted = false;
    std::optional<std::unordered_map<int, std::string>> inherited_traps_for_display;
    std::unordered_map<int, struct sigaction> original_actions;
    std::vector<ActiveTrapFrame> active_trap_frames;
    std::optional<ActiveTrapFrame> parent_action;
    Shell* shell = nullptr;
    bool exit_trap_executed = false;
    bool has_exit_trap = false;
    std::string exit_trap_command;
    config::StickyDialectPtr exit_trap_dialect;
    pid_t err_trap_pid = 0;
    pid_t exit_trap_pid = 0;
    pid_t debug_trap_pid = 0;
    size_t debug_trap_func_depth = 0;
    pid_t return_trap_pid = 0;
    size_t return_trap_func_depth = 0;
    pid_t subshell_reset_pid = 0;
    bool executing_err_trap = false;
    bool zerr_name = false;
    bool executing_debug_trap = false;
    bool executing_return_trap = false;
    bool debug_trap_suppressed = false;
};

std::atomic<bool> g_has_debug_trap{false};
std::atomic<bool> g_has_return_trap{false};

TrapManagerState& trap_manager_state() {
    static TrapManagerState* state = new TrapManagerState();
    return *state;
}

int read_current_shell_status() {
    const std::string last_status = cjsh_env::get_shell_variable_value("?");
    return last_status.empty() ? 0 : numeric_utils::parse_exit_status_or(last_status, 0);
}

std::optional<TrapFunction> find_trap_function(int signal) {
    const auto& functions = trap_manager_state().trap_functions;
    const auto it = functions.find(signal);
    return it == functions.end() ? std::nullopt : std::optional{it->second};
}

// Zsh never runs these trap functions inside another trap.
bool nested_trap_function(int signal) {
    const auto& state = trap_manager_state();
    return !state.active_trap_frames.empty() && state.trap_functions.count(signal) != 0;
}

int run_trap_function(ShellScriptInterpreter& interpreter, const TrapFunction& function, int signal,
                      bool exits_shell) {
    // Zsh numbers ZERR and DEBUG after the last standard signal.
    constexpr int last_signal = 31;
    const int number = signal == -2 ? last_signal + 1 : signal == -3 ? last_signal + 2 : signal;
    bool returned = false;
    const int status = interpreter.execute_function_call({function.name, function.definition},
                                                         {std::to_string(number)}, &returned);
    if (!returned || status == 0 || exits_shell || cjsh_env::exit_requested()) {
        return 0;
    }
    // The shell stops as after an interrupt, but keeps the status of the function.
    interpreter.interrupt_evaluation(status);
    trap_manager_state().interrupted = true;
    return status;
}

// Marks the trap that runs now, so that the commands of its action do not run it again.
class RunningTrap {
   public:
    explicit RunningTrap(bool& flag) : flag_(flag), exits_(cjsh_env::exit_requested()) {
        flag_ = true;
    }
    ~RunningTrap() {
        // As in Bash, the trap stays off for the EXIT trap if its own action ended the shell.
        flag_ = !exits_ && cjsh_env::exit_requested() &&
                config::dialect_policy().execution.exit_disables_running_trap;
    }
    RunningTrap(const RunningTrap&) = delete;
    RunningTrap& operator=(const RunningTrap&) = delete;

   private:
    bool& flag_;
    const bool exits_;  // the shell ended before the action
};

int execute_trap_body(Shell& owner, std::string_view command, int entry_status,
                      size_t first_line = 0, config::StickyDialectPtr sticky_dialect = nullptr,
                      bool exit_action = false,
                      const std::optional<TrapFunction>& function = std::nullopt, int signal = 0,
                      bool exits_shell = false) {
    auto* interpreter = owner.get_interpreter();
    if (!interpreter) {
        return 0;
    }
    // Copy command text so subshell reset or re-trapping cannot free active source text.
    const std::string owned_command(command);
    std::optional<config::ScopedDialect> dialect_scope;
    if (sticky_dialect) {
        dialect_scope.emplace(std::move(sticky_dialect), true);
    }
    owner.note_trap_action(entry_status);
    auto& state = trap_manager_state();
    state.active_trap_frames.push_back({entry_status, interpreter->function_scope_depth(),
                                        interpreter->source_scope_depth(), exit_action});
    struct PopTrapFrame {
        std::vector<ActiveTrapFrame>& frames;
        ~PopTrapFrame() {
            if (!frames.empty()) {
                frames.pop_back();
            }
        }
    } pop_frame{state.active_trap_frames};

    auto& control = interpreter->control_flow_state();
    struct RestoreControlFlow {
        ControlFlowState& current;
        ControlFlowState saved;
        ~RestoreControlFlow() {
            if (saved.pending()) {
                current = saved;
            }
        }
    } restore{control, std::exchange(control, {})};
    // A trap may run between a return/break and its enclosing boundary. Give
    // the trap a fresh context, then preserve that interrupted unwind request.
    if (function) {
        return run_trap_function(*interpreter, *function, signal, exits_shell);
    }
    const int status = owner.execute(owned_command, false, first_line);
    if (!exit_action && owner.running_exit_handlers()) {
        // Bash also ends the EXIT trap after an exit with too many operands in the action of
        // another trap. Here it continues, because a script uses it to remove its files.
        (void)interpreter->resume_input();
    }
    return status;
}

}  // namespace

void trap_manager_initialize() {
    (void)trap_manager_state();
}

void trap_manager_enter_subshell(TrapSubshell context) {
    auto& state = trap_manager_state();
    const pid_t pid = getpid();
    if (state.subshell_reset_pid == pid) {
        return;
    }
    state.subshell_reset_pid = pid;
    if (state.shell != nullptr && state.shell->get_interpreter() != nullptr) {
        state.shell->get_interpreter()->get_variable_manager().enter_subshell();
    }

    const bool pipeline = context == TrapSubshell::Pipeline;
    const bool zsh = config::dialect_policy().execution.scoped_traps;
    const bool bash_substitution = config::dialect_policy().execution.inherit_substitution_traps &&
                                   context == TrapSubshell::Substitution;
    if (zsh) {
        JobManager::instance().reserve_subshell_slot();
    } else if (!bash_substitution) {
        JobManager::instance().discard_wait_statuses();
    }

    // Keep the parent's listing separate from the handlers that the child can run.
    if (zsh) {
        state.inherited_traps_for_display.reset();
    } else if (!state.inherited_traps_for_display && !state.traps.empty()) {
        state.inherited_traps_for_display = state.traps;
    }

    const bool keep_err_trap = zsh || (!config::is_posix_mode() && state.shell != nullptr &&
                                       state.shell->get_shell_option(ShellOption::Errtrace));
    for (auto it = state.traps.begin(); it != state.traps.end();) {
        const int signum = it->first;
        const bool ignored_signal = signum > 0 && (it->second.empty() || it->second == "-");
        const bool inherited = (signum == -2 && keep_err_trap) || (signum == -3 && zsh);
        if (zsh && (pipeline || state.trap_functions.count(signum) != 0) && signum > 0 &&
            !ignored_signal) {
            SignalHandler::set_signal_disposition(signum, SignalDisposition::TRAPPED);
            ++it;
        } else if ((ignored_signal && (!zsh || pipeline)) || inherited) {
            ++it;
        } else {
            (void)state.original_actions.erase(signum);
            (void)state.trap_dialects.erase(signum);
            (void)state.trap_functions.erase(signum);
            it = state.traps.erase(it);
        }
    }

    state.has_exit_trap = false;
    state.exit_trap_executed = false;
    state.exit_trap_command.clear();
    state.exit_trap_dialect.reset();
    if (zsh) {
        state.err_trap_pid = state.debug_trap_pid = pid;
    } else {
        state.executing_err_trap = false;
        state.executing_debug_trap = false;
    }
    state.executing_return_trap = false;
    state.debug_trap_suppressed = false;
    // A subshell can inherit the default exit and return status without inheriting the trap.
    if (!state.active_trap_frames.empty()) {
        state.parent_action = state.active_trap_frames.back();
    }
    state.active_trap_frames.clear();
    g_has_debug_trap.store(zsh && state.traps.count(-3) != 0, std::memory_order_relaxed);
    g_has_return_trap.store(false, std::memory_order_relaxed);
}

namespace {
// Only one form of a trap exists for a signal. The function goes away with its trap.
void forget_trap_function(int signal) {
    auto& functions = trap_manager_state().trap_functions;
    if (const auto it = functions.find(signal); it != functions.end()) {
        const auto name = it->second.name;
        (void)functions.erase(it);
        shell->get_interpreter()->replace_function(name, nullptr);
    }
}

void trap_manager_set_trap(int signal, const std::string& command, config::StickyDialectPtr dialect,
                           const std::optional<TrapFunction>& function = std::nullopt) {
    auto& state = trap_manager_state();
    state.inherited_traps_for_display.reset();
    forget_trap_function(signal);
    if (function) {
        state.trap_functions[signal] = *function;
        shell->get_interpreter()->replace_function(function->name, function->definition);
    }

    if (signal > 0 && state.traps.find(signal) == state.traps.end()) {
        struct sigaction action{};
        if (sigaction(signal, nullptr, &action) == 0) {
            state.original_actions[signal] = action;
        }
    }
    state.traps[signal] = command;
    if (dialect) {
        state.trap_dialects[signal] = dialect;
    } else {
        (void)state.trap_dialects.erase(signal);
    }
    if (signal == -2) {
        state.err_trap_pid = getpid();
    } else if (signal == -3) {
        state.debug_trap_pid = getpid();
        auto* interpreter = state.shell != nullptr ? state.shell->get_interpreter() : nullptr;
        state.debug_trap_func_depth =
            interpreter != nullptr ? interpreter->function_scope_depth() : 0;
        g_has_debug_trap.store(!command.empty() && command != "-", std::memory_order_relaxed);
    } else if (signal == -4) {
        state.return_trap_pid = getpid();
        auto* interpreter = state.shell != nullptr ? state.shell->get_interpreter() : nullptr;
        state.return_trap_func_depth =
            interpreter != nullptr ? interpreter->function_scope_depth() : 0;
        g_has_return_trap.store(!command.empty() && command != "-", std::memory_order_relaxed);
    }

    if (signal == 0) {
        state.has_exit_trap = true;
        state.exit_trap_command = command;
        state.exit_trap_dialect = std::move(dialect);
        state.exit_trap_pid = getpid();
        return;
    }

    if (signal == -2 || signal == -3 || signal == -4) {
        return;
    }

    if (command.empty() || command == "-") {
        SignalHandler::ignore_signal(signal);
    } else {
        SignalHandler::set_signal_disposition(signal, SignalDisposition::TRAPPED);
    }
}

void trap_manager_remove_trap(int signal) {
    auto& state = trap_manager_state();
    state.inherited_traps_for_display.reset();
    forget_trap_function(signal);
    (void)state.traps.erase(signal);
    (void)state.trap_dialects.erase(signal);
    auto original = state.original_actions.find(signal);
    if (original != state.original_actions.end()) {
        if (signal > 0 && ((config::interactive_mode && original->second.sa_handler == SIG_IGN) ||
                           (config::dialect_policy().execution.preserve_ignored_signals &&
                            SignalHandler::inherited_ignored(signal)))) {
            SignalHandler::set_signal_disposition(signal, SignalDisposition::DEFAULT);
        } else {
            SignalHandler::restore_signal_disposition(signal, original->second);
        }
        state.original_actions.erase(original);
    } else if (signal > 0 && config::interactive_mode && SignalHandler::inherited_ignored(signal)) {
        SignalHandler::set_signal_disposition(signal, SignalDisposition::DEFAULT);
    } else if (signal > 0 && !SignalHandler::inherited_ignored(signal) &&
               SignalHandler::child_ignored(signal)) {
        // An asynchronous list ignores this signal without a trap.
        struct sigaction action{};
        action.sa_handler = SIG_DFL;
        sigemptyset(&action.sa_mask);
        SignalHandler::restore_signal_disposition(signal, action);
    }

    if (signal == 0) {
        state.has_exit_trap = false;
        state.exit_trap_command.clear();
        state.exit_trap_dialect.reset();
    } else if (signal == -3) {
        g_has_debug_trap.store(false, std::memory_order_relaxed);
    } else if (signal == -4) {
        g_has_return_trap.store(false, std::memory_order_relaxed);
    }
}
}  // namespace

LocalTrapScope::LocalTrapScope()
    : previous(std::exchange(shell->dialect_state.trap_scope, this)),
      zerr_name(trap_manager_state().zerr_name) {
}

void LocalTrapScope::remember(int signal) {
    // The first change to each signal determines its scope for this invocation.
    if (std::any_of(changes.begin(), changes.end(),
                    [signal](const Change& change) { return change.signal == signal; })) {
        return;
    }
    const bool local = signal == 0 || shell->get_shell_option(ShellOption::LocalTraps);
    auto& change = changes.emplace_back(Change{signal, local, std::nullopt, nullptr, std::nullopt});
    const auto& state = trap_manager_state();
    if (const auto it = state.traps.find(signal); local && it != state.traps.end()) {
        change.action = it->second;
        change.function = find_trap_function(signal);
        if (const auto owner = state.trap_dialects.find(signal);
            owner != state.trap_dialects.end()) {
            change.dialect = owner->second;
        }
    }
}

int LocalTrapScope::execute_exit(int status) {
    if (std::any_of(changes.begin(), changes.end(),
                    [](const Change& change) { return change.signal == 0; })) {
        auto& state = trap_manager_state();
        if (state.has_exit_trap && !state.exit_trap_command.empty()) {
            const auto action = state.exit_trap_command;
            const auto dialect = state.exit_trap_dialect;
            const auto function = find_trap_function(0);
            const bool nested = nested_trap_function(0);
            // The definition stays until the trap ends, because an autoloaded function loads there.
            (void)state.trap_functions.erase(0);
            trap_manager_remove_trap(0);
            struct ForgetFunction {
                const std::optional<TrapFunction>& function;
                ~ForgetFunction() {
                    if (function && !find_trap_function(0)) {
                        shell->get_interpreter()->replace_function(function->name, nullptr);
                    }
                }
            } forget{function};
            if (nested) {
                return status;
            }
            // Evaluation that an error stopped does not run the trap. An exit does, then goes on.
            const auto reason = cjsh_env::detail::g_exit_reason;
            const auto exit_code = cjsh_env::get_exit_code();
            if (reason == cjsh_env::detail::ExitReason::ScriptError ||
                shell->get_interpreter()->interrupt_status() ||
                SignalHandler::termination_signal()) {
                return status;
            }
            cjsh_env::clear_exit_request();
            pipeline_status_utils::set_last_status_env(exit_code.value_or(status));
            const int result = execute_trap_body(*shell, action, status, 0, dialect, true, function,
                                                 0, reason != cjsh_env::detail::ExitReason::None);
            if (trap_manager_consume_interrupt()) {
                return result;
            }
            if (!cjsh_env::exit_requested()) {
                cjsh_env::detail::g_exit_reason = reason;
                if (exit_code) {
                    cjsh_env::set_exit_code(*exit_code);
                }
            }
            pipeline_status_utils::set_last_status_env(status);
        }
    }
    return status;
}

LocalTrapScope::~LocalTrapScope() {
    shell->dialect_state.trap_scope = previous;
    for (const auto& change : changes) {
        if (!change.local) {
            continue;
        }
        if (change.signal == -2) {
            trap_manager_state().zerr_name = zerr_name;
        }
        if (change.action) {
            trap_manager_set_trap(change.signal, *change.action, change.dialect, change.function);
        } else {
            trap_manager_remove_trap(change.signal);
        }
    }
}

FunctionErrTrapScope::FunctionErrTrapScope() {
    auto& state = trap_manager_state();
    const auto it = state.traps.find(-2);
    if (it == state.traps.end() || it->second.empty() || config::is_posix_mode() ||
        shell->get_shell_option(ShellOption::Errtrace)) {
        return;
    }
    action_ = std::move(it->second);
    pid_ = getpid();
    trap_pid_ = state.err_trap_pid;
    (void)state.traps.erase(it);
    if (const auto owner = state.trap_dialects.find(-2); owner != state.trap_dialects.end()) {
        dialect_ = std::move(owner->second);
        (void)state.trap_dialects.erase(owner);
    }
}

FunctionErrTrapScope::~FunctionErrTrapScope() {
    auto& state = trap_manager_state();
    // A trap that the function set replaces the trap of the caller. A subshell inherits neither.
    if (!action_ || getpid() != pid_ || cjsh_env::exit_keeps_function_context()) {
        return;
    }
    if (!state.traps.try_emplace(-2, std::move(*action_)).second) {
        return;
    }
    state.err_trap_pid = trap_pid_;
    if (dialect_) {
        state.trap_dialects[-2] = std::move(dialect_);
    }
}

void trap_manager_execute_trap(int signal) {
    auto& state = trap_manager_state();
    auto it = state.traps.find(signal);
    if (it != state.traps.end() && (state.shell != nullptr)) {
        const int entry_status = read_current_shell_status();
        const auto dialect_it = state.trap_dialects.find(signal);
        const auto trap_dialect =
            dialect_it == state.trap_dialects.end() ? nullptr : dialect_it->second;
        execute_trap_body(*state.shell, it->second, entry_status, 0,  // the lines start at 1
                          trap_dialect, false, find_trap_function(signal), signal);
        auto* interpreter = state.shell->get_interpreter();
        if (!state.interrupted && !cjsh_env::exit_requested() &&
            (interpreter == nullptr || !interpreter->control_flow_state().pending())) {
            pipeline_status_utils::set_last_status_env(entry_status);
        }
    }
}

void trap_manager_update(int signal, const std::string& action) {
    if (action == "-") {
        trap_manager_remove_trap(signal);
    } else {
        trap_manager_set_trap(signal, action, config::sticky_dialect_for_definitions());
    }
}

std::vector<std::pair<int, std::string>> trap_manager_list_traps(TrapListing listing) {
    auto& state = trap_manager_state();
    const auto& source = listing == TrapListing::Inherited && state.inherited_traps_for_display
                             ? *state.inherited_traps_for_display
                             : state.traps;
    std::vector<std::pair<int, std::string>> result;
    result.reserve(source.size());
    for (const auto& pair : source) {
        result.push_back(pair);
    }

    const bool zsh = config::dialect_policy().execution.scoped_traps;
    const auto rank = [zsh](int condition) {
        switch (condition) {
            case -3:
                return NSIG + (zsh ? 1 : 0);
            case -2:
                return NSIG + (zsh ? 0 : 1);
            case -4:
                return NSIG + 2;
            default:
                return condition;
        }
    };
    std::sort(result.begin(), result.end(), [&rank](const auto& left, const auto& right) {
        return rank(left.first) < rank(right.first);
    });
    return result;
}

bool trap_manager_has_trap(int signal) {
    auto& state = trap_manager_state();
    return state.traps.find(signal) != state.traps.end();
}

bool trap_manager_has_active_exit_trap_for_current_pid() {
    auto& state = trap_manager_state();
    return state.has_exit_trap && !state.exit_trap_executed && state.shell != nullptr &&
           getpid() == state.exit_trap_pid;
}

bool trap_manager_has_active_traps_for_current_pid() {
    if (trap_manager_has_active_exit_trap_for_current_pid() || trap_manager_has_active_err_trap() ||
        trap_manager_has_active_debug_trap() || trap_manager_has_active_return_trap()) {
        return true;
    }
    const auto& state = trap_manager_state();
    return std::any_of(state.traps.begin(), state.traps.end(), [](const auto& entry) {
        return entry.first > 0 && !entry.second.empty() && entry.second != "-";
    });
}

bool trap_manager_has_active_err_trap() {
    if (config::is_posix_mode()) {
        return false;
    }
    auto& state = trap_manager_state();
    auto it = state.traps.find(-2);
    if (it == state.traps.end() || it->second.empty() || it->second == "-" ||
        state.shell == nullptr || state.executing_err_trap || nested_trap_function(-2)) {
        return false;
    }
    // FunctionErrTrapScope removes the trap of the caller from a function.
    return config::dialect_policy().execution.scoped_traps ||
           state.shell->get_shell_option(ShellOption::Errtrace) || getpid() == state.err_trap_pid;
}

namespace {
const ActiveTrapFrame* status_frame() {
    const auto& state = trap_manager_state();
    if (!state.active_trap_frames.empty()) {
        return &state.active_trap_frames.back();
    }
    if (state.parent_action && config::dialect_policy().execution.inherit_trap_status) {
        return &*state.parent_action;
    }
    return nullptr;
}
}  // namespace

std::optional<int> trap_manager_active_exit_status() {
    if (const auto* frame = status_frame()) {
        return frame->entry_status;
    }
    return std::nullopt;
}

std::optional<int> trap_manager_active_return_status(size_t current_func_depth,
                                                     size_t current_source_depth) {
    if (const auto* frame = status_frame(); frame && frame->function_depth == current_func_depth &&
                                            frame->source_depth == current_source_depth) {
        return frame->entry_status;
    }
    return std::nullopt;
}

void trap_manager_set_shell(Shell* shell) {
    trap_manager_state().shell = shell;
}

bool trap_manager_action_running() {
    return !trap_manager_state().active_trap_frames.empty();
}

bool trap_manager_in_exit_trap() {
    const auto& frames = trap_manager_state().active_trap_frames;
    return !frames.empty() && frames.back().exit_action;
}

void trap_manager_execute_exit_trap() {
    auto& state = trap_manager_state();
    if (state.exit_trap_executed) {
        return;
    }
    state.exit_trap_executed = true;

    // a subshell lists the parent's EXIT trap but does not run it (POSIX). it runs
    // only an EXIT trap that it set itself.
    if (state.has_exit_trap && (state.shell != nullptr) && getpid() == state.exit_trap_pid) {
        const int entry_status = read_current_shell_status();
        if (auto* interpreter = state.shell->get_interpreter();
            interpreter && interpreter->interrupt_status()) {
            interpreter->clear_line_error();
        }
        execute_trap_body(*state.shell, state.exit_trap_command, entry_status, 0,
                          state.exit_trap_dialect, true, find_trap_function(0), 0, true);
    }
}

ScopedDebugTrapSuppression::ScopedDebugTrapSuppression() {
    auto& state = trap_manager_state();
    previous = state.debug_trap_suppressed;
    state.debug_trap_suppressed = true;
}

ScopedDebugTrapSuppression::~ScopedDebugTrapSuppression() {
    trap_manager_state().debug_trap_suppressed = previous;
}

bool trap_manager_has_active_debug_trap() {
    if (!g_has_debug_trap.load(std::memory_order_relaxed) || config::is_posix_mode()) {
        return false;
    }
    auto& state = trap_manager_state();
    auto it = state.traps.find(-3);
    if (it == state.traps.end() || it->second.empty() || it->second == "-" ||
        state.shell == nullptr || state.executing_debug_trap || state.debug_trap_suppressed ||
        getpid() != state.debug_trap_pid || nested_trap_function(-3)) {
        return false;
    }
    if (!config::dialect_policy().execution.scoped_traps &&
        !state.shell->get_shell_option(ShellOption::Functrace)) {
        auto* interpreter = state.shell->get_interpreter();
        const size_t current_depth =
            interpreter != nullptr ? interpreter->function_scope_depth() : 0;
        if (current_depth > state.debug_trap_func_depth) {
            return false;
        }
    }
    return true;
}

bool trap_manager_has_active_return_trap() {
    if (!g_has_return_trap.load(std::memory_order_relaxed) || config::is_posix_mode()) {
        return false;
    }
    auto& state = trap_manager_state();
    auto it = state.traps.find(-4);
    return it != state.traps.end() && !it->second.empty() && it->second != "-" &&
           state.shell != nullptr && !state.executing_return_trap &&
           getpid() == state.return_trap_pid;
}

int trap_manager_execute_debug_trap() {
    if (!trap_manager_has_active_debug_trap()) {
        return 0;
    }
    auto& state = trap_manager_state();
    auto it = state.traps.find(-3);
    if (it == state.traps.end() || state.shell == nullptr) {
        return 0;
    }
    const int entry_status = read_current_shell_status();
    const pipeline_status_utils::ScopedStatus saved_status;
    const size_t active_line = ActiveLineScope::current_line();
    const size_t trap_first_line = active_line > 0 ? active_line - 1 : 0;
    const RunningTrap running(state.executing_debug_trap);
    const auto dialect_it = state.trap_dialects.find(-3);
    const auto trap_dialect =
        dialect_it == state.trap_dialects.end() ? nullptr : dialect_it->second;
    return execute_trap_body(*state.shell, it->second, entry_status, trap_first_line, trap_dialect,
                             false, find_trap_function(-3), -3);
}

void trap_manager_execute_return_trap(int status, bool from_source, size_t finished_func_depth) {
    if (!trap_manager_has_active_return_trap()) {
        return;
    }
    auto& state = trap_manager_state();
    const bool functrace =
        state.shell != nullptr && state.shell->get_shell_option(ShellOption::Functrace);
    if (!from_source && !functrace &&
        (state.return_trap_func_depth == 0 ||
         state.return_trap_func_depth != finished_func_depth)) {
        return;
    }
    auto it = state.traps.find(-4);
    if (it == state.traps.end() || state.shell == nullptr ||
        state.shell->get_interpreter()->input_abandoned()) {
        return;
    }
    const size_t active_line = ActiveLineScope::current_line();
    const size_t trap_first_line = active_line > 0 ? active_line - 1 : 0;
    const pipeline_status_utils::ScopedStatus saved_status;
    const RunningTrap running(state.executing_return_trap);
    const auto dialect_it = state.trap_dialects.find(-4);
    const auto trap_dialect =
        dialect_it == state.trap_dialects.end() ? nullptr : dialect_it->second;
    pipeline_status_utils::set_last_status_env(status);
    execute_trap_body(*state.shell, it->second, status, trap_first_line, trap_dialect);
    if (!from_source && state.return_trap_func_depth == finished_func_depth &&
        finished_func_depth > 0) {
        // The caller of the function that set the trap also runs it, but later functions do not.
        state.return_trap_func_depth = finished_func_depth - 1;
    }
}

bool trap_manager_execute_err_trap(int status) {
    if (!trap_manager_has_active_err_trap()) {
        return false;
    }
    auto& state = trap_manager_state();
    auto it = state.traps.find(-2);
    const size_t active_line = ActiveLineScope::current_line();
    const size_t trap_first_line = active_line > 0 ? active_line - 1 : 0;
    const RunningTrap running(state.executing_err_trap);
    const auto dialect_it = state.trap_dialects.find(-2);
    const auto trap_dialect =
        dialect_it == state.trap_dialects.end() ? nullptr : dialect_it->second;
    pipeline_status_utils::set_last_status_env(status);
    execute_trap_body(*state.shell, it->second, status, trap_first_line, trap_dialect, false,
                      find_trap_function(-2), -2);
    if (!state.interrupted) {
        pipeline_status_utils::set_last_status_env(status);
    }
    return true;
}

namespace {
int signal_name_to_number(const std::string& signal_name) {
    if (config::dialect_policy().execution.scoped_traps) {
        if (signal_name == "ZERR") {
            return -2;
        }
        if (std::any_of(signal_name.begin(), signal_name.end(),
                        [](unsigned char c) { return std::islower(c) != 0; })) {
            return -1;
        }
    }

    const int signal = SignalHandler::parse_trap_signal_token(signal_name);
    if ((signal < 0 && config::is_posix_mode()) ||
        (signal == -4 && config::dialect_policy().execution.scoped_traps)) {
        return -1;
    }
    return signal;
}

std::string signal_number_to_name(int signal_number) {
    switch (signal_number) {
        case 0:
            return "EXIT";
        case -2:
            return config::dialect_policy().execution.scoped_traps && trap_manager_state().zerr_name
                       ? "ZERR"
                       : "ERR";
        case -3:
            return "DEBUG";
        case -4:
            return "RETURN";
        default:
            break;
    }

    std::string name = SignalHandler::signal_to_name(signal_number, true);
    if (config::dialect_policy().execution.prefix_signal_names && signal_number > 0 &&
        !name.empty() && name.rfind("SIG", 0) != 0) {
        return "SIG" + name;
    }
    return name;
}

void print_trap_list(const std::vector<std::pair<int, std::string>>& traps) {
    for (const auto& [signal, action] : traps) {
        if (const auto function = find_trap_function(signal)) {
            std::cout << shell->get_interpreter()
                             ->get_function_definition_text(function->name)
                             .value_or(function->name)
                      << '\n';
            continue;
        }
        std::string quoted;
        if (config::dialect_policy().execution.scoped_traps) {
            try {
                const auto list = syntax::parse_program(action, syntax::current_grammar_rules());
                quoted = cjsh_env::quote_reusable_value(syntax::print_list(list, action));
            } catch (const syntax::SyntaxError&) {
                // The user can switch dialects after setting a trap.
                quoted = cjsh_env::quote_reusable_value(action);
            }
        } else {
            quoted = cjsh_env::quote_shell_value(action);
        }
        std::cout << "trap -- " << quoted << " " << signal_number_to_name(signal) << '\n';
    }
}
}  // namespace

namespace {
// The condition of a name such as TRAPUSR1, or -1.
int trap_function_signal(const std::string& name) {
    constexpr std::string_view prefix = "TRAP";
    if (!config::dialect_policy().execution.scoped_traps || name.size() <= prefix.size() ||
        name.compare(0, prefix.size(), prefix) != 0) {
        return -1;
    }
    const std::string condition = name.substr(prefix.size());
    if (std::isdigit(static_cast<unsigned char>(condition.front())) != 0 ||
        condition.rfind("SIG", 0) == 0) {
        return -1;
    }
    const int signal = signal_name_to_number(condition);
    return signal == SIGKILL || signal == SIGSTOP ? -1 : signal;
}
}  // namespace

void trap_manager_function_defined(
    const std::string& name,
    const std::shared_ptr<function_evaluator::FunctionDefinition>& definition) {
    const int signal = trap_function_signal(name);
    if (signal == -1) {
        return;
    }
    if (shell->dialect_state.trap_scope) {
        shell->dialect_state.trap_scope->remember(signal);
    }
    if (signal == -2) {
        trap_manager_state().zerr_name = name == "TRAPZERR";
    }
    // A function without commands ignores the signal.
    const auto& body =
        definition->tree_list->items.front().and_or.pipelines.front().commands.front();
    const bool empty = body.kind == syntax::CommandKind::Group && body.redirections.empty() &&
                       std::all_of(body.lists.begin(), body.lists.end(),
                                   [](const auto& list) { return list.items.empty(); });
    trap_manager_set_trap(signal, empty ? std::string() : name, nullptr,
                          TrapFunction{name, definition});
}

void trap_manager_function_removed(const std::string& name) {
    const int signal = trap_function_signal(name);
    const auto function = signal == -1 ? std::nullopt : find_trap_function(signal);
    if (!function || function->name != name) {
        return;
    }
    if (shell->dialect_state.trap_scope) {
        shell->dialect_state.trap_scope->remember(signal);
    }
    trap_manager_remove_trap(signal);
}

bool trap_manager_consume_interrupt() {
    return std::exchange(trap_manager_state().interrupted, false);
}

int trap_command(const std::vector<std::string>& args) {
    static const std::vector<std::string> help_lines = {
        "Usage: trap [ARG] [SIGNAL ...]", "       trap -l", "       trap -p",
        "Set a command to execute when SIGNAL is received.",
        "With no arguments or with -p, list active traps. -l lists available signals."};
    if (builtin_handle_help(args, help_lines)) {
        return 0;
    }

    const bool zsh = config::dialect_policy().execution.scoped_traps;

    if (args.size() > 1 && args[1] == "-l" && !zsh) {
        if (args.size() != 2) {
            print_error(
                {ErrorType::INVALID_ARGUMENT, "trap", "-l accepts no operands", help_lines});
            return 2;
        }
        std::cout << kill_signal_table_text();
        return 0;
    }

    size_t operand = 1;
    const bool print = !zsh && operand < args.size() && args[operand] == "-p";
    if (print) {
        ++operand;
    }
    if (operand < args.size() && args[operand] == "--") {
        ++operand;
    } else if (!print && !zsh && operand < args.size() && args[operand].size() > 1 &&
               args[operand][0] == '-') {
        print_error(
            {ErrorType::INVALID_ARGUMENT, "trap", "invalid option: " + args[operand], help_lines});
        return posix_special_builtin_error(2);
    }

    const auto bad_signal = [](const std::string& name) {
        const bool bad_trap =
            (config::is_posix_mode() && SignalHandler::parse_trap_signal_token(name) < -1);
        print_error({ErrorType::INVALID_ARGUMENT,
                     "trap",
                     name + (bad_trap ? ": bad trap" : ": invalid signal specification"),
                     {}});
        return 1;
    };
    if (operand == args.size() && (!print || !config::is_posix_mode())) {
        print_trap_list(trap_manager_list_traps());
        return 0;
    }
    if (print) {
        const auto active = trap_manager_list_traps();
        auto print_condition = [&](int condition) {
            const auto it =
                std::find_if(active.begin(), active.end(),
                             [condition](const auto& trap) { return trap.first == condition; });
            if (it != active.end()) {
                print_trap_list({*it});
            } else if (!config::dialect_policy().execution.list_installed_traps_only) {
                std::cout << "trap -- - " << signal_number_to_name(condition) << '\n';
            }
        };
        if (operand == args.size()) {
            print_condition(0);
            for (const auto& signal : SignalHandler::trap_signal_names()) {
                if (signal.first > 0) {
                    print_condition(signal.first);
                }
            }
        }
        for (; operand < args.size(); ++operand) {
            const int condition = signal_name_to_number(args[operand]);
            if (condition == -1) {
                return bad_signal(args[operand]);
            }
            print_condition(condition);
        }
        return 0;
    }

    const std::string& first = args[operand];
    const bool single = operand + 1 == args.size();
    if (zsh && single && first == "-") {
        for (const auto& trap : trap_manager_list_traps()) {
            if (shell->dialect_state.trap_scope) {
                shell->dialect_state.trap_scope->remember(trap.first);
            }
            trap_manager_remove_trap(trap.first);
        }
        return 0;
    }
    const bool numeric =
        !first.empty() && std::all_of(first.begin(), first.end(),
                                      [](unsigned char c) { return std::isdigit(c) != 0; });
    const bool valid_signal = signal_name_to_number(first) != -1;
    const bool reset =
        zsh ? valid_signal : numeric || (!config::is_posix_mode() && single && valid_signal);
    const std::string command = reset ? "-" : args[operand++];
    if (zsh && command != "-") {
        try {
            (void)syntax::parse_program(command, syntax::current_grammar_rules());
        } catch (const syntax::SyntaxError& error) {
            print_error({ErrorType::SYNTAX_ERROR, "trap", error.what(), {}});
            return 1;
        }
    }
    if (operand == args.size()) {
        if (zsh) {
            return 0;
        }
        print_error({ErrorType::INVALID_ARGUMENT, "trap", "missing signal operand", help_lines});
        return 2;
    }

    for (; operand < args.size(); ++operand) {
        const int signal = signal_name_to_number(args[operand]);
        if (signal == -1) {
            return bad_signal(args[operand]);
        }
        if (zsh && shell->dialect_state.trap_scope) {
            shell->dialect_state.trap_scope->remember(signal);
        }
        if (signal == -2 && command != "-") {
            trap_manager_state().zerr_name = args[operand] == "ZERR";
        }
        if ((signal != SIGKILL && signal != SIGSTOP) || command == "-") {
            trap_manager_update(signal, command);
        }
    }
    return 0;
}
