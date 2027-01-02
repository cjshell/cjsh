/*
  shell.cpp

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

#include "shell.h"
#include <fcntl.h>
#include <signal.h>
#include <sys/types.h>

#include <termios.h>
#include <unistd.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "builtin.h"
#include "cjsh_filesystem.h"
#include "command_lookup.h"
#include "dialect.h"
#include "error_out.h"
#include "exec.h"
#include "flags.h"
#include "grammar_rules.h"
#include "interpreter.h"
#include "interpreter_error.h"
#include "interpreter_utils.h"
#include "isocline.h"
#include "job_control.h"
#include "parser.h"
#include "pipeline_status_utils.h"
#include "prompt.h"
#include "read_command.h"
#include "readonly_command.h"
#include "shell_dialect.h"
#include "shell_env.h"
#include "signal_handler.h"
#include "string_utils.h"
#include "syntax_parser.h"
#include "trap_command.h"

// own and connect the execution subsystems, dispatch commands, and manage the
// shell's terminal and option state. cjsh.cpp owns the process lifetime; this
// layer is shared by startup files, the interactive loop, and script evaluation.
namespace {

constexpr size_t to_index(ShellOption option) {
    return static_cast<size_t>(option);
}

constexpr std::array kSessionOptions = {
    ShellOption::Monitor, ShellOption::Vi,     ShellOption::Emacs,      ShellOption::History,
    ShellOption::Hashall, ShellOption::Noexec, ShellOption::LoginShell, ShellOption::Ignoreeof};

using OptionValues = std::array<bool, static_cast<size_t>(ShellOption::Count)>;

void replace_script_options(OptionValues& current, OptionValues next) {
    for (const auto option : kSessionOptions) {
        next[to_index(option)] = current[to_index(option)];
    }
    current = next;
}

struct ErrexitSeverityDescriptor {
    ErrorSeverity severity;
    const char* name;
};

constexpr std::array<ErrexitSeverityDescriptor, 4> kErrexitSeverityDescriptors = {
    {{ErrorSeverity::INFO, "info"},
     {ErrorSeverity::WARNING, "warning"},
     {ErrorSeverity::ERROR, "error"},
     {ErrorSeverity::CRITICAL, "critical"}}};

std::optional<ErrorSeverity> parse_errexit_severity_value(const std::string& value) {
    for (const auto& descriptor : kErrexitSeverityDescriptors) {
        if (value == descriptor.name) {
            return descriptor.severity;
        }
    }
    return std::nullopt;
}

const char* errexit_severity_name(ErrorSeverity severity) {
    switch (severity) {
        case ErrorSeverity::INFO:
            return "info";
        case ErrorSeverity::WARNING:
            return "warning";
        case ErrorSeverity::ERROR:
            return "error";
        case ErrorSeverity::CRITICAL:
            return "critical";
    }
    return "error";
}

}  // namespace

// Build the subsystems before installing signal handlers that need terminal ownership.
Shell::Shell() : shell_pid(getpid()) {
    trap_manager_initialize();

    // the shell owns these objects; their cross-references below are non-owning.
    executor = std::make_unique<Exec>();
    signal_handler = std::make_unique<SignalHandler>();
    parser = std::make_unique<Parser>();
    builtins = std::make_unique<Built_ins>();
    interpreter = std::make_unique<ShellScriptInterpreter>();

    if (interpreter && parser) {
        interpreter->set_parser(parser.get());
        parser->set_shell(this);
    }
    builtins->set_shell(this);
    builtins->set_current_directory();

    // start with stdin; job-control setup prefers a private terminal descriptor
    // so later command redirections do not change the terminal used for handoff.
    shell_terminal = STDIN_FILENO;

    // job and trap managers need every subsystem initialized before they attach to the shell
    JobManager::instance().set_shell(this);
    trap_manager_set_shell(this);

    // a nested interactive shell must let the kernel stop it with SIGTTIN until
    // its parent foregrounds it. install ignored job-control dispositions only
    // after this handshake, or the shell could spin instead of stopping.
    setup_job_control();

    // signal dispatch depends on the prior wiring so register handlers after setup completes
    setup_signal_handlers();
}

Shell::~Shell() {
    // exit hooks run before destruction. now either signal remaining children
    // or detach them according to the shutdown cause and huponexit setting.
    if (executor) {
        const int terminating_signal = SignalHandler::termination_signal();
        const bool hang_up_on_exit =
            !config::uses_job_slots() && get_shell_option(ShellOption::Huponexit);
        if ((terminating_signal != 0 &&
             (!config::uses_job_slots() || terminating_signal != SIGHUP)) ||
            hang_up_on_exit) {
            executor->terminate_all_child_process(terminating_signal == SIGTERM ? SIGTERM : SIGHUP);
        } else {
            executor->abandon_all_child_processes();
        }
    }

    // discard job records only after execution-side child cleanup has used them.
    JobManager::instance().clear_all_jobs();

    // restore the terminal modes captured at startup, then close only a descriptor
    // owned by this shell. inherited stdin must remain open for other cleanup.
    restore_terminal_state();

    // -i alone does not imply a prompt session. suppress the farewell unless
    // interactive input actually began and startup has ended. Write it while this
    // shell still owns the terminal.
    if (interactive_input_started && !cjsh_env::startup_active() && !config::is_posix_mode()) {
        if (config::login_mode) {
            std::cout << "cjsh logout";
        } else {
            std::cout << "cjsh exit";
        }
        (void)std::cout.flush();
    }

    // Give the terminal back to the process group that owned it at startup, as bash
    // does. Otherwise a later shell on this terminal finds a dead foreground group,
    // cannot take the terminal, and runs without job control.
    (void)return_terminal_to_original_group(false);
    if (owns_shell_terminal) {
        (void)close(shell_terminal);
    }
}

namespace {

// Run `action` with SIGTTOU blocked: a terminal handoff can raise it.
template <typename Action>
void with_sigttou_blocked(Action action) {
    sigset_t sigttou_mask{};
    sigset_t previous_mask{};
    sigemptyset(&sigttou_mask);
    sigaddset(&sigttou_mask, SIGTTOU);
    const bool blocked = sigprocmask(SIG_BLOCK, &sigttou_mask, &previous_mask) == 0;
    action();
    if (blocked) {
        (void)sigprocmask(SIG_SETMASK, &previous_mask, nullptr);
    }
}

}  // namespace

bool Shell::return_terminal_to_original_group(bool rejoin) const {
    if (!manages_terminal() || original_pgid <= 0 || original_pgid == shell_pgid ||
        tcgetpgrp(shell_terminal) != shell_pgid) {
        return false;
    }
    bool returned = false;
    with_sigttou_blocked([&] {
        if (rejoin && setpgid(0, original_pgid) < 0) {
            return;  // keep the terminal: the exec'd program then runs in our group
        }
        int result;
        while ((result = tcsetpgrp(shell_terminal, original_pgid)) < 0 && errno == EINTR) {
        }
        returned = (result == 0);
    });
    return returned;
}

void Shell::retake_terminal_after_failed_exec() const {
    with_sigttou_blocked([&] {
        (void)setpgid(0, shell_pgid);
        while (tcsetpgrp(shell_terminal, shell_pgid) < 0 && errno == EINTR) {
        }
    });
}

// run shutdown code while the interpreter and terminal are still available.
// preserve the order: native exit function, EXIT trap, then login logout file.
bool Shell::has_active_exit_handlers() const {
    if (exit_handlers_pid != 0) {
        return false;
    }
    if (interpreter != nullptr && !config::minimal_mode && !config::secure_mode &&
        !config::is_posix_mode() && interpreter->has_function("cjshexit")) {
        return true;
    }
    if (trap_manager_has_active_exit_trap_for_current_pid()) {
        return true;
    }
    const auto& events = config::active_profile().hooks;
    if (events.exit && interpreter &&
        (interpreter->has_function(events.exit) ||
         (events.array_suffix && interpreter->get_variable_manager().is_indexed_array(
                                     std::string(events.exit) + events.array_suffix)))) {
        return true;
    }
    return config::login_mode;
}

void Shell::run_exit_handlers(int status) {
    // an exit hook can launch a subshell. its inherited guard must prevent that
    // subshell from recursively invoking the same shutdown sequence.
    const pid_t pid = getpid();
    if (exit_handlers_pid == pid) {
        return;
    }
    // A subshell that an exit hook started runs only its own EXIT trap.
    const bool inside_exit_hook = std::exchange(exit_handlers_pid, pid) != 0;
    exit_handlers_status = status;
    main_exit_handlers_started |= getpid() == shell_pid;
    if (!inside_exit_hook && config::uses_job_slots() && !SignalHandler::is_forked_child() &&
        SignalHandler::termination_signal() != SIGTERM) {
        JobManager::instance().hangup_running_jobs();
    }
    read_command_flush_buffer();

    // each stage sees the original status, not the previous hook's return value.
    // clear the exit request so one stage cannot prevent the next from executing.
    const auto prepare_handler = [this, status] {
        cjsh_env::clear_exit_request();
        if (interpreter) {
            (void)interpreter->resume_input();
        }
        pipeline_status_utils::set_last_status_env(status);
    };
    prepare_handler();
    if (interpreter && config::dialect_policy().builtin.catch_script_errors) {
        interpreter->clear_line_error();
    }
    trap_manager_set_shell(this);

    if (!inside_exit_hook && interpreter != nullptr && !config::minimal_mode &&
        !config::secure_mode && !config::is_posix_mode() && interpreter->has_function("cjshexit")) {
        (void)interpreter->invoke_function({"cjshexit"});
    }

    prepare_handler();
    execute_exit_trap_and_hooks(status, !inside_exit_hook);
    if (!inside_exit_hook && config::login_mode) {
        prepare_handler();
        cjsh_filesystem::process_logout_file();
    }
}

void Shell::execute_exit_trap_and_hooks(int status, bool allow_hooks) {
    const bool explicit_exit = std::exchange(dialect_state.explicit_exit, false);
    if (config::dialect_policy().execution.exit_trap_on_signal ||
        !SignalHandler::termination_signal()) {
        trap_manager_execute_exit_trap();
    }
    if (!allow_hooks || !config::active_profile().hooks.exit) {
        return;
    }
    // A child runs exit hooks only for an explicit exit, including one in its EXIT trap.
    const bool trap_exit = std::exchange(dialect_state.explicit_exit, false);
    if (getpid() != shell_pid && !explicit_exit && !trap_exit) {
        return;
    }
    const auto override_status = cjsh_env::get_exit_code();
    cjsh_env::clear_exit_request();
    pipeline_status_utils::set_last_status_env(explicit_exit ? status
                                                             : override_status.value_or(status));
    (void)execute_dialect_hooks(config::active_profile().hooks.exit);
    if (override_status && !cjsh_env::exit_requested()) {
        cjsh_env::set_exit_code(*override_status);
    }
}

bool Shell::running_exit_handlers() const {
    return exit_handlers_pid == getpid();
}

std::optional<int> Shell::exit_trap_child_status() const {
    if (exit_handlers_pid == 0 || running_exit_handlers() ||
        (config::execute_command && !main_exit_handlers_started)) {
        return std::nullopt;
    }
    return exit_handlers_status;
}

int Shell::run_exit_trap(int status) {
    if (!dialect_state.explicit_exit && !trap_manager_has_active_exit_trap_for_current_pid()) {
        return status;
    }
    read_command_flush_buffer();
    cjsh_env::clear_exit_request();
    pipeline_status_utils::set_last_status_env(status);
    trap_manager_set_shell(this);
    const bool allow_hooks = std::exchange(exit_handlers_pid, getpid()) == 0;
    exit_handlers_status = status;
    main_exit_handlers_started |= getpid() == shell_pid;
    execute_exit_trap_and_hooks(status, allow_hooks);
    return read_exit_code_or(status);
}

// evaluate shell text in the current shell. the interpreter owns control flow
// and expansion; only commands that need simple dispatch come back through the
// command entry points below.
int Shell::execute(const std::string& script, bool skip_validation, size_t first_line,
                   bool input_text) {
    mark_terminal_dirty();
    if (script.empty()) {
        return 0;
    }
    // With set -v, Bash also writes the text of a trap action. Zsh does not.
    const bool echo_input = input_text || config::dialect_policy().builtin.verbose_eval;
    if (get_shell_option(ShellOption::Noexec)) {
        const bool verbatim = config::dialect_policy().execution.verbose_input_verbatim;
        if (echo_input && get_shell_option(ShellOption::Verbose) &&
            !(verbatim && config::execute_command)) {
            std::cerr << script;
            if (!verbatim && script.back() != '\n') {
                std::cerr << '\n';
            }
        }
        return skip_validation ? 0 : check_syntax(script, first_line);
    }

    if (!interpreter) {
        print_error(ErrorInfo{ErrorType::FATAL_ERROR, "", "shell not initialized properly", {}});
        return 1;
    }
    return interpreter->execute_source(script, first_line, false, skip_validation, false,
                                       echo_input);
}

int Shell::execute_commands(const std::string& script, size_t first_line) {
    return execute(script, false, first_line, true);
}

// noexec reads the text with the syntax tree parser and runs nothing. A pending
// terminating signal stops a long parse.
int Shell::check_syntax(const std::string& script, size_t first_line) {
    int signal_status = -1;
    syntax::Parser parser(script, syntax::current_grammar_rules(), [this, &signal_status] {
        if (!SignalHandler::has_pending_signals()) {
            return false;
        }
        signal_status =
            shell_script_interpreter::detail::pending_signal_exit_code(process_pending_signals());
        return signal_status >= 0 || cjsh_env::exit_requested();
    });
    try {
        while (parser.next_complete_command()) {
        }
    } catch (const syntax::SyntaxError& error) {
        if (!print_dialect_syntax_error(error, script, 0, first_line)) {
            print_error(
                {ErrorType::SYNTAX_ERROR,
                 "",
                 "line " + std::to_string(parser.line_of(error.offset())) + ": " + error.what(),
                 {}});
        }
        return cjsh_env::script_error_exit(config::syntax_error_status());
    } catch (const syntax::ParseInterrupted&) {
        return std::max(signal_status, 0);
    }
    return 0;
}

void Shell::trace_command(const Command& command) const {
    if (!command.command_trace) {
        trace_command(command.args, command.assignment_word_count);
        return;
    }
    const auto& trace = *command.command_trace;
    std::string line = trace.prefix;
    if (!trace.declaration.empty()) {
        line += trace.declaration;
    } else {
        const size_t start = command.assignment_word_count + trace.program;
        for (size_t i = start; i < command.args.size(); ++i) {
            if (i > start) {
                line.push_back(' ');
            }
            line += cjsh_env::quote_trace_value(command.args[i]);
        }
    }
    prompt::write_trace_line(line);
}

// write the xtrace line for one simple command: the expanded words, with the first
// assignment_count words printed as NAME=value.
void Shell::trace_command(const std::vector<std::string>& args, size_t assignment_count) const {
    if (!get_shell_option(ShellOption::Xtrace) || args.empty()) {
        return;
    }
    auto format_trace_token = [](const std::string& token, bool assignment_word) {
        const size_t eq = assignment_word ? token.find('=') : std::string::npos;
        if (eq == std::string::npos) {
            return cjsh_env::quote_trace_value(token);
        }
        // An empty value prints nothing after the equals sign.
        return token.substr(0, eq + 1) +
               (eq + 1 == token.size()
                    ? std::string()
                    : cjsh_env::quote_trace_value(std::string_view(token).substr(eq + 1)));
    };
    std::string trace_line;
    for (size_t i = 0; i < args.size(); ++i) {
        if (i > 0) {
            trace_line.push_back(' ');
        }
        trace_line += format_trace_token(args[i], i < assignment_count);
    }
    if (assignment_count > 0 && config::dialect_policy().execution.trace_after_assignments) {
        // The trace prompt sees the command's prefixes before dispatch installs them.
        std::vector<std::pair<std::string, std::string>> assignments;
        (void)cjsh_env::collect_env_assignments(args, assignments);
        cjsh_env::TemporaryEnvAssignmentScope visible(shell.get(), assignments);
        prompt::write_trace_line(trace_line);
        return;
    }
    prompt::write_trace_line(trace_line);
}

int Shell::execute_command(std::vector<std::string> args) {
    return execute_prepared_command(cjsh_env::prepare_command(std::move(args)));
}

int Shell::execute_prepared_command(cjsh_env::PreparedCommand command) {
    const auto& args = command.original_args();
    // reject readonly assignment prefixes before executing any part of the command,
    // as Bash does. The POSIX error helper also requests exit for
    // non-interactive POSIX shells.
    for (const auto& [name, value] : command.assignments) {
        (void)value;
        if (!readonly_manager_can_assign(name, "assignment")) {
            return cjsh_env::readonly_assignment_exit(command.args);
        }
    }
    if (!executor || !builtins) {
        print_error({ErrorType::FATAL_ERROR, "", "shell not initialized properly", {}});
    }

    mark_terminal_dirty();
    if (args.empty()) {
        return 0;
    }

    // trace the original words, including assignment prefixes, before noexec can
    // suppress dispatch. the trace prompt is expanded at execution time.
    if (!command.traced) {
        trace_command(args, command.assignments.size());
    }

    if (get_shell_option(ShellOption::Noexec)) {
        return 0;
    }

    // prepared arguments exclude assignment prefixes. foreground POSIX special
    // builtins retain those assignments; other direct commands restore them on return.
    const auto& env_assignments = command.assignments;
    const auto& command_args = command.args;
    const auto* search = config::active_profile().search;
    const bool allow_builtins =
        command.is_builtin.value_or(true) &&
        (command.default_path || !search || !search->prefer_external || command_args.empty() ||
         !search->prefer_external(command_args[0],
                                  cjsh_env::find_path_assignment_override(env_assignments)));
    if (allow_builtins && env_assignments.empty()) {
        if (auto status = builtins->try_builtin_or_runtime_command(command_args)) {
            return *status;
        }
    } else if (allow_builtins && !command_args.empty() &&
               builtins->is_builtin_or_runtime_command(command_args[0])) {
        const bool assignments_persist = builtin_retains_assignments(command_args);
        const bool mirror_process_env = assignments_persist || command_args[0] != "read";
        cjsh_env::TemporaryEnvAssignmentScope assignments(this, env_assignments,
                                                          assignments_persist, mirror_process_env);
        assignments.runs_builtin(command_args);
        return builtins->builtin_or_runtime_command(command_args);
    }
    command.is_builtin = false;

    // implicit cd is only considered for a lone foreground interactive token
    // after builtin lookup; the lookup helper enforces autocd and dialect policy.
    if (allow_builtins && interactive_mode && command_args.size() == 1 && builtins) {
        const std::string& candidate = command_args[0];

        if (command_lookup::should_auto_cd_token(candidate, this)) {
            std::vector<std::string> cd_args = {"cd", candidate};
            int code = builtins->builtin_command(cd_args);
            return code;
        }
    }

    int exit_code = executor->execute_prepared_command_sync(std::move(command));
    executor->print_error_if_needed(exit_code);
    return exit_code;
}

// read a source file into the current shell rather than starting a new process.
// optional files suppress open failures, but still report errors in loaded code.
int Shell::execute_script_file(const std::filesystem::path& path, bool optional) {
    if (!interpreter) {
        print_error({ErrorType::FATAL_ERROR, "", "shell not initialized properly", {}});
    }
    if (cjsh_env::stack_nearly_exhausted()) {
        throw InterpreterError("source: maximum nesting depth exceeded",
                               InterpreterError::Kind::Nesting);
    }

    // Keep symlink and parent components together so the OS resolves them in order.
    std::error_code abs_ec;
    const auto absolute_path = std::filesystem::absolute(path, abs_ec);
    const std::string display_path = (abs_ec ? path : absolute_path).string();

    cjsh_filesystem::ScriptInput input;
    auto file = input.prepare(path.string());
    if (file.is_error()) {
        if (SignalHandler::input_must_stop()) {
            return SignalHandler::interrupt_pending() ? 128 + SIGINT : 1;
        }
        if (optional) {
            return 0;
        }
        if (const auto diagnose = config::active_profile().diagnostics.script_open) {
            return diagnose(path.string(), input.error, input.failed_descriptor, true);
        }
        std::error_code status_ec;
        bool exists = std::filesystem::exists(path, status_ec);
        bool is_dir = !status_ec && std::filesystem::is_directory(path, status_ec);
        if (is_dir) {
            print_error(
                {ErrorType::RUNTIME_ERROR, "source", "is a directory: '" + display_path + "'", {}});
            return 1;
        }
        if (exists) {
            if (access(display_path.c_str(), R_OK) != 0 && errno == EACCES) {
                print_error({ErrorType::PERMISSION_DENIED,
                             "source",
                             "cannot open file '" + display_path + "'",
                             {}});
                return 1;
            }
        }
        print_error(
            {ErrorType::FILE_NOT_FOUND, "source", "cannot open file '" + display_path + "'", {}});
        return 1;
    }

    std::string content = std::move(file.value());
    remove_null_bytes(content);
    return execute_script_content(content, display_path, path.string(), &input);
}

int Shell::execute_script_content(const std::string& content, const std::string& source_path,
                                  const std::string& sourced_as,
                                  const cjsh_filesystem::ScriptInput* input) {
    if (!interpreter) {
        print_error({ErrorType::FATAL_ERROR, "", "shell not initialized properly", {}});
    }
    // nested source calls temporarily replace diagnostic context and establish a
    // return boundary without discarding the surrounding shell's state.
    const bool sourced_file = !sourced_as.empty();
    const DialectEvaluation evaluation(sourced_file ? "file" : "", sourced_as);
    const std::string previous_error_source = interpreter->get_error_source();
    interpreter->set_error_source(source_path);
    interpreter->push_source_scope();
    interpreter->push_call_frame(sourced_file ? "source" : "main",
                                 sourced_file ? sourced_as : source_path,
                                 ActiveLineScope::current_line());
    struct SourceScope {
        ShellScriptInterpreter& interpreter;
        const std::string& previous_error_source;
        ~SourceScope() {
            if (!cjsh_env::exit_keeps_function_context() || !interpreter.in_function_scope()) {
                interpreter.pop_call_frame();
            }
            interpreter.pop_source_scope();
            interpreter.set_error_source(previous_error_source);
        }
    } scope{*interpreter, previous_error_source};
    int exit_code = input && input->streaming()
                        ? input->execute(sourced_file, false, 0)
                        : interpreter->execute_source(content, 0, false, false, sourced_file, true);

    // A source boundary consumes only an explicit return request.
    if (auto returned = interpreter->control_flow_state().consume_return()) {
        exit_code = *returned;
        pipeline_status_utils::set_last_status_env(exit_code);
    }
    return exit_code;
}

// consume an explicit exit status once. callers use their execution
// result when no override is present.
int read_exit_code_or(int fallback) {
    const std::optional<int> code = cjsh_env::get_exit_code();
    if (!code.has_value()) {
        return fallback;
    }

    cjsh_env::clear_exit_code();
    return *code;
}

// dispatch recorded signals from normal execution, not from a signal handler.
// traps and child notifications may disturb the terminal, so invalidate recovery
// before handing control to the signal subsystem.
SignalProcessingResult Shell::process_pending_signals(bool reap_children) {
    SignalHandler::prepare_nested_substitution_child();
    exec_utils::exit_if_capture_parent_gone();
    if (!signal_handler) {
        return {};
    }

    if (!SignalHandler::has_pending_signals()) {
        return {};
    }

    mark_terminal_dirty();
    return signal_handler->process_pending_signals(executor.get(), reap_children);
}

void Shell::setup_signal_handlers() {
    signal_handler->setup_signal_handlers();
}

void Shell::setup_interactive_handlers() {
    signal_handler->setup_interactive_handlers();
}

void Shell::save_terminal_state() {
    if (interactive_job_control_available && (tcgetattr(shell_terminal, &shell_tmodes) == 0)) {
        terminal_state_saved = true;
    }
}

void Shell::restore_terminal_state() {
    if (terminal_state_saved && reclaim_terminal()) {
        if (tcsetattr(shell_terminal, TCSANOW, &shell_tmodes) != 0) {
            (void)tcsetattr(shell_terminal, TCSADRAIN, &shell_tmodes);
        }
        terminal_state_saved = false;
    }

    (void)fflush(stdout);
    (void)fflush(stderr);
}

// separate process-group policy from terminal capability. monitor mode can be
// useful without a tty, but foreground handoff requires a successful handshake.
void Shell::setup_job_control() {
    const bool requested_interactive = config::interactive_mode || config::force_interactive;
    if (!requested_interactive) {
        job_control_enabled = false;
        shell_options[to_index(ShellOption::Monitor)] = false;
        interactive_job_control_available = false;
        return;
    }
    // stdio may point at a different pty from /dev/tty. prefer that terminal and
    // keep a private close-on-exec descriptor across builtin redirections.
    int tty_fd = -1;
    for (const int fd : {STDIN_FILENO, STDOUT_FILENO}) {
        if (isatty(fd) == 0) {
            continue;
        }
        // keep the copy above 0-9, which scripts use for their own redirections.
        tty_fd = cjsh_filesystem::dup_cloexec(fd, 10);
        if (tty_fd >= 0) {
            break;
        }
    }
    if (tty_fd < 0) {
        tty_fd = open("/dev/tty", O_RDWR | O_NOCTTY | O_CLOEXEC);
        if (tty_fd >= 0 && tty_fd < 10) {
            const int high = cjsh_filesystem::dup_cloexec(tty_fd, 10);
            if (high >= 0) {
                (void)close(tty_fd);
                tty_fd = high;
            }
        }
    }
    if (tty_fd >= 0) {
        shell_terminal = tty_fd;
        owns_shell_terminal = true;
    }
    if (isatty(shell_terminal) == 0) {
        // forced interactive execution without a terminal still has job groups.
        job_control_enabled = true;
        shell_options[to_index(ShellOption::Monitor)] = true;
        interactive_job_control_available = false;
        return;
    }

    shell_pgid = getpgrp();

    // a background shell waits for its parent to foreground the process group.
    // restore SIGTTIN first because ignored dispositions survive exec. login
    // launchers may instead expect this shell to claim the terminal itself;
    // stopping in that case could deadlock with a launcher waiting for shell exit.
    (void)signal(SIGTTIN, SIG_DFL);
    constexpr unsigned kMaxForegroundAttempts = 16;
    unsigned foreground_attempts = 0;
    pid_t foreground_owner = shell_pgid;
    for (;;) {
        const pid_t foreground_pgid = tcgetpgrp(shell_terminal);
        if (foreground_pgid < 0) {
            job_control_enabled = false;
            shell_options[to_index(ShellOption::Monitor)] = false;
            interactive_job_control_available = false;
            return;
        }
        if (foreground_pgid == shell_pgid) {
            break;
        }
        if (flags::is_login_shell_invocation()) {
            foreground_owner = foreground_pgid;  // the launcher's group holds the terminal
            break;
        }
        // orphaned process groups discard SIGTTIN. bound repeated attempts without
        // imposing a timeout on a shell stopped normally until fg.
        if (foreground_attempts++ == kMaxForegroundAttempts) {
            print_error({ErrorType::RUNTIME_ERROR,
                         ErrorSeverity::WARNING,
                         "startup",
                         "unable to acquire foreground terminal after repeated attempts",
                         {"Job control will remain disabled."}});
            job_control_enabled = false;
            shell_options[to_index(ShellOption::Monitor)] = false;
            interactive_job_control_available = false;
            return;
        }
        if (kill(-shell_pgid, SIGTTIN) < 0 && errno != EINTR) {
            job_control_enabled = false;
            shell_options[to_index(ShellOption::Monitor)] = false;
            interactive_job_control_available = false;
            return;
        }
        shell_pgid = getpgrp();
    }

    original_pgid = (foreground_owner > 0 ? foreground_owner : shell_pgid);
    shell_pgid = getpid();

    // a session leader already leads its process group and setpgid reports EPERM.
    // accept that failure only when the desired group is actually in place.
    if (setpgid(shell_pgid, shell_pgid) < 0 && getpgrp() != shell_pgid) {
        const auto error_text = std::system_category().message(errno);
        print_error({ErrorType::RUNTIME_ERROR,
                     ErrorSeverity::WARNING,
                     "setpgid",
                     "couldn't put the shell in its own process group: " + error_text,
                     {"Job control will remain disabled."}});
        job_control_enabled = false;
        shell_options[to_index(ShellOption::Monitor)] = false;
        interactive_job_control_available = false;
        return;
    }

    // claiming the terminal can itself raise SIGTTOU while we are in the background.
    // block it during the handoff and preserve the caller's signal mask afterward.
    sigset_t sigttou_mask{};
    sigset_t previous_mask{};
    sigemptyset(&sigttou_mask);
    sigaddset(&sigttou_mask, SIGTTOU);
    const bool sigttou_blocked = sigprocmask(SIG_BLOCK, &sigttou_mask, &previous_mask) == 0;

    int foreground_result;
    do {
        foreground_result = tcsetpgrp(shell_terminal, shell_pgid);
    } while (foreground_result < 0 && errno == EINTR);
    const int foreground_error = errno;

    if (sigttou_blocked) {
        (void)sigprocmask(SIG_SETMASK, &previous_mask, nullptr);
    }

    if (foreground_result < 0) {
        errno = foreground_error;
        const auto error_text = std::system_category().message(errno);
        print_error({ErrorType::RUNTIME_ERROR,
                     ErrorSeverity::WARNING,
                     "tcsetpgrp",
                     "couldn't grab terminal control: " + error_text,
                     {"Job control will remain disabled."}});
        job_control_enabled = false;
        shell_options[to_index(ShellOption::Monitor)] = false;
        interactive_job_control_available = false;
        return;
    }

    interactive_job_control_available = true;
    job_control_enabled = true;
    shell_options[to_index(ShellOption::Monitor)] = true;
    save_terminal_state();
}

// terminal ownership belongs to the original foreground shell, not to forked
// copies of this object or to any process that merely has monitor mode enabled.
bool Shell::manages_terminal() const {
    if (script_terminal_owner != 0) {
        // A script gives away only a terminal that its own process group holds.
        return getpid() == script_terminal_owner && tcgetpgrp(shell_terminal) == getpgrp();
    }
    return interactive_job_control_available && shell_pgid > 0 && getpid() == shell_pgid &&
           getpgrp() == shell_pgid;
}

// avoid repeated editor recovery when nothing ran between prompt operations.
// clear first so a concurrent invalidation remains visible; retry failed handoff
// on the next call rather than treating an unrecovered terminal as clean.
void Shell::recover_prompt_terminal() {
    if (!prompt_terminal_dirty.exchange(false, std::memory_order_relaxed)) {
        return;
    }
    if (!reclaim_terminal()) {
        mark_terminal_dirty();
        return;
    }
    ic_recover_terminal_ex(!config::dialect_policy().startup.preserve_terminal_echo);
}

bool Shell::reclaim_terminal() const {
    // forked subshells must not take the terminal from their parent. conversely,
    // the original shell still needs recovery after the user disables monitor mode.
    if (!manages_terminal()) {
        return false;
    }

    pid_t foreground_pgid;
    do {
        foreground_pgid = tcgetpgrp(shell_terminal);
    } while (foreground_pgid < 0 && errno == EINTR);
    if (foreground_pgid < 0) {
        return false;
    }
    if (foreground_pgid == shell_pgid) {
        return true;
    }

    sigset_t sigttou_mask{};
    sigset_t previous_mask{};
    sigemptyset(&sigttou_mask);
    sigaddset(&sigttou_mask, SIGTTOU);
    if (sigprocmask(SIG_BLOCK, &sigttou_mask, &previous_mask) != 0) {
        return false;
    }

    int result;
    do {
        result = tcsetpgrp(shell_terminal, shell_pgid);
    } while (result < 0 && errno == EINTR);
    const int foreground_error = errno;
    (void)sigprocmask(SIG_SETMASK, &previous_mask, nullptr);
    errno = foreground_error;
    return result == 0;
}

// A subshell keeps the monitor option in $- while its parent controls the job.
void Shell::inherit_job_process_group() {
    job_control_enabled = false;
}

// A substitution child runs without job control. The monitor option keeps its value, so
// $- and `set +o` report the setting of the shell.
void Shell::suspend_job_control() {
    const bool monitor = shell_options[to_index(ShellOption::Monitor)];
    (void)set_job_control_enabled(false);
    shell_options[to_index(ShellOption::Monitor)] = monitor;
    job_control_suspended = true;
}

bool Shell::suspend() const {
    if (!manages_terminal() || script_terminal_owner != 0) {
        return false;
    }

    // a widget can suspend the shell from inside readline. expose ordinary terminal
    // modes while the parent shell handles the stop notification.
    const bool editor_active = ic_suspend_readline_terminal();
    ic_prepare_terminal_for_command();
    (void)fflush(stdout);
    (void)fflush(stderr);
    const bool stopped = kill(getpid(), SIGSTOP) == 0;

    // a background continuation must wait for fg instead of stealing the tty.
    struct sigaction previous{};
    struct sigaction action{};
    action.sa_handler = SIG_DFL;
    sigemptyset(&action.sa_mask);
    (void)sigaction(SIGTTIN, &action, &previous);
    sigset_t mask, old_mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGTTIN);
    (void)sigprocmask(SIG_UNBLOCK, &mask, &old_mask);
    // the kernel discards SIGTTIN in an orphaned process group, so the shell would
    // never stop and this loop would spin. each real stop waits for the user, so a
    // bounded count of attempts only ends that spin.
    for (int attempt = 0;
         attempt < 100 && tcgetpgrp(shell_terminal) >= 0 && tcgetpgrp(shell_terminal) != getpgrp();
         ++attempt) {
        if (kill(getpid(), SIGTTIN) != 0) {
            break;
        }
    }
    (void)sigprocmask(SIG_SETMASK, &old_mask, nullptr);
    (void)sigaction(SIGTTIN, &previous, nullptr);
    if (editor_active) {
        (void)ic_resume_readline_terminal();
    }
    return stopped;
}

bool Shell::set_job_control_enabled(bool enabled) {
    // monitor mode controls process-group creation even without terminal handoff.
    // an interactive shell with a tty may enable it only after startup established
    // that the shell can manage that terminal.
    const bool requested_interactive = config::interactive_mode || config::force_interactive;
    if (enabled && requested_interactive && isatty(shell_terminal) != 0 &&
        !interactive_job_control_available) {
        return false;
    }
    job_control_enabled = enabled;
    job_control_suspended = false;
    shell_options[to_index(ShellOption::Monitor)] = enabled;
    SignalHandler::monitor_changed(enabled);
    if (!requested_interactive) {
        // A script with monitor mode gives the terminal to each foreground job, as Bash does.
        // It keeps a private descriptor, because the script can redirect its input.
        script_terminal_owner = 0;
        if (enabled && !owns_shell_terminal) {
            const int tty_fd = open("/dev/tty", O_RDWR | O_NOCTTY | O_CLOEXEC);
            const int high = tty_fd >= 0 ? cjsh_filesystem::dup_cloexec(tty_fd, 10) : -1;
            if (tty_fd >= 0) {
                (void)close(tty_fd);
            }
            if (high >= 0) {
                shell_terminal = high;
                owns_shell_terminal = true;
            }
        }
        if (enabled && owns_shell_terminal) {
            shell_pgid = getpgrp();
            script_terminal_owner = getpid();
        }
    }
    return true;
}

void Shell::set_interactive_mode(bool flag) {
    if (interactive_mode == flag) {
        return;
    }

    interactive_mode = flag;

    if (interactive_mode) {
        apply_abbreviations_to_line_editor();
    } else {
        ic_clear_abbreviations();
    }
}

void Shell::set_abbreviations(
    const std::unordered_map<std::string, std::string>& new_abbreviations) {
    abbreviations = new_abbreviations;
    apply_abbreviations_to_line_editor();
}

std::unordered_map<std::string, std::string>& Shell::get_abbreviations() {
    return abbreviations;
}

const DialectState::AliasMap::value_type* DialectState::suffix_alias(
    const std::string& name) const {
    const auto dot = name.rfind('.');
    if (dot == std::string::npos || dot == 0 || suffix_aliases.empty()) {
        return nullptr;
    }
    const auto alias = suffix_aliases.find(name.substr(dot + 1));
    return alias == suffix_aliases.end() ? nullptr : &*alias;
}

void Shell::set_aliases(const std::unordered_map<std::string, std::string>& new_aliases) {
    parser->set_aliases(new_aliases);
}

std::vector<std::string>& Shell::get_directory_stack() {
    return directory_stack;
}

void Shell::apply_abbreviations_to_line_editor() {
    if (!interactive_mode || config::is_posix_mode()) {
        ic_clear_abbreviations();
        return;
    }

    ic_clear_abbreviations();
    for (const auto& [name, expansion] : abbreviations) {
        (void)ic_add_abbreviation(name.c_str(), expansion.c_str());
    }
}

bool Shell::is_session_interactive_option(ShellOption option) {
    return std::find(kSessionOptions.begin(), kSessionOptions.end(), option) !=
           kSessionOptions.end();
}

Shell::OptionSnapshot Shell::capture_option_snapshot() const {
    OptionSnapshot snapshot;
    snapshot.values = shell_options;
    snapshot.explicit_flags = explicit_shell_options;
    snapshot.emulation_options = dialect_state.options;
    snapshot.extglob_override = extglob_override;
    snapshot.extglob = config::extglob_enabled;
    snapshot.history_expansion = config::history_expansion_enabled;
    return snapshot;
}

void Shell::apply_scoped_dialect_options(config::ShellDialect target,
                                         const config::StickyDialectPtr& context) {
    dialect_state.options = context ? context->emulation_options : config::DialectOptionState{};
    replace_script_options(shell_options, {});
    replace_script_options(explicit_shell_options, {});
    if (context) {
        for (const auto& [option, value] : context->option_overrides) {
            if (!is_session_interactive_option(option)) {
                change_shell_option(option, value);
            }
        }
    }
    extglob_override = context ? context->extglob_override : std::nullopt;
    const auto& policy = config::dialect_policy(target);
    config::extglob_enabled = !config::uses_posix_grammar(target) &&
                              dialect_option(policy.expansion.extended_glob_option, target);
}

void Shell::capture_scoped_dialect_options(config::StickyDialectContext& context) const {
    context.emulation_options = dialect_state.options;
    context.extglob_override = extglob_override;
    context.option_overrides.clear();
    for (size_t i = 0; i < static_cast<size_t>(ShellOption::Count); ++i) {
        const auto option = static_cast<ShellOption>(i);
        if (!explicit_shell_options[i] || is_session_interactive_option(option)) {
            continue;
        }
        const bool value = option == ShellOption::HistExpand ? config::history_expansion_enabled
                                                             : shell_options[i];
        context.option_overrides.emplace_back(option, value);
    }
}

// local - saves set options, including explicit values that the current profile hides.
void Shell::restore_local_options(const OptionSnapshot& snapshot) {
    for (const auto& option : get_shell_option_descriptors()) {
        if (option.shopt) {
            continue;
        }
        const size_t i = to_index(option.option);
        if (shell_options[i] != snapshot.values[i]) {
            change_shell_option(option.option, snapshot.values[i]);
        }
        explicit_shell_options[i] = snapshot.explicit_flags[i];
    }
    dialect_state.options.local_flags = snapshot.emulation_options.local_flags;
    config::history_expansion_enabled = snapshot.history_expansion;
    sync_exported_options();
}

void Shell::restore_option_snapshot(const OptionSnapshot& snapshot) {
    replace_script_options(shell_options, snapshot.values);
    replace_script_options(explicit_shell_options, snapshot.explicit_flags);
    dialect_state.options = snapshot.emulation_options;
    extglob_override = snapshot.extglob_override;
    config::extglob_enabled = snapshot.extglob;
    config::history_expansion_enabled = snapshot.history_expansion;
}

// apply options in invocation order so repeated settings have last-option-wins
// behavior and use the same side effects as later set or shopt commands.
void Shell::apply_startup_options(const std::vector<std::pair<std::string, bool>>& options) {
    for (const auto& [name, enabled] : options) {
        if (const auto* mapping = config::active_profile().options) {
            if (const auto entry = mapping->by_name(name);
                entry && entry->option == ShellOption::Count) {
                entry->set(*this, enabled);
                continue;
            }
        }
        auto option = parse_shell_option(name);
        if (!option) {
            option = parse_shopt_option(name);
        }
        if (option) {
            set_shell_option(*option, enabled);
        }
    }
}

// remember explicit choices separately from defaults. some options also live in
// shared configuration or require terminal checks instead of a plain flag update.
void Shell::set_shell_option(ShellOption option, bool value) {
    change_shell_option(option, value);
    sync_exported_options();
}

void Shell::sync_exported_options() {
    if (interpreter && config::dialect_policy().variables.shell_option_variables) {
        auto& variables = interpreter->get_variable_manager();
        variables.sync_computed_export("SHELLOPTS");
        variables.sync_computed_export("BASHOPTS");
    }
}

// A pattern in GLOBIGNORE changes the Bash default without changing other dialects.
void Shell::set_globignore_dotglob(bool enabled) {
    const auto index = to_index(ShellOption::Dotglob);
    if (config::dialect_policy().expansion.globignore || !explicit_shell_options[index]) {
        shell_options[index] = enabled;
        explicit_shell_options[index] = false;
        sync_exported_options();
    }
}

void Shell::change_shell_option(ShellOption option, bool value) {
    explicit_shell_options[to_index(option)] = true;
    if (option == ShellOption::Noexec && config::interactive_mode) {
        if (value) {
            print_error({ErrorType::UNKNOWN_ERROR,
                         ErrorSeverity::WARNING,
                         "warning",
                         "noexec is ignored in interactive mode",
                         {"Use cjsh -n script to check syntax without executing commands."}});
        }
        value = false;
        // An ignored startup -n must not suppress startup files or PATH setup.
        config::no_exec = false;
    }
    const auto& policy = config::dialect_policy();
    if (option == policy.expansion.extended_glob_option) {
        // A single Zsh set command can select POSIX before it applies extendedglob.
        if (option == ShellOption::Extglob && !config::is_posix_mode()) {
            extglob_override = value;
        }
        config::extglob_enabled = value && !config::is_posix_mode();
    } else if (option == ShellOption::HistExpand) {
        config::history_expansion_enabled = value;
    } else if (option == ShellOption::Vi) {
        if (value && policy.startup.exclusive_editor_options) {
            shell_options[to_index(ShellOption::Emacs)] = false;
            explicit_shell_options[to_index(ShellOption::Emacs)] = true;
        }
        (void)ic_enable_vi_mode(value);
    } else if (option == ShellOption::Emacs && value) {
        if (policy.startup.exclusive_editor_options) {
            shell_options[to_index(ShellOption::Vi)] = false;
            explicit_shell_options[to_index(ShellOption::Vi)] = true;
        }
        (void)ic_enable_vi_mode(false);
    }
    if (option == ShellOption::Monitor) {
        if (const auto* jobs = config::active_profile().jobs;
            value && jobs && jobs->terminal_warning && !cjsh_env::startup_active() &&
            !SignalHandler::has_controlling_terminal()) {
            print_error({ErrorType::UNKNOWN_ERROR,
                         ErrorSeverity::WARNING,
                         "set",
                         jobs->terminal_warning,
                         {}});
            value = false;
        }
        (void)set_job_control_enabled(value);
        return;
    }
    if (option == ShellOption::LoginShell) {
        return;  // Only the invocation decides this.
    }
    if (option == ShellOption::Extdebug) {
        // As in Bash, functions then inherit the DEBUG, RETURN, and ERR traps.
        change_shell_option(ShellOption::Functrace, value);
        change_shell_option(ShellOption::Errtrace, value);
    }
    shell_options[to_index(option)] = value;
}

// resolve effective values at lookup time: dialect restrictions take precedence,
// and untouched options can depend on the current dialect or invocation mode.
bool Shell::get_dynamic_shell_option(ShellOption option) const {
    if (option == ShellOption::Interactive) {
        return interactive_mode;
    }
    if (option == ShellOption::Extglob) {
        return config::dialect_policy().expansion.extended_glob_option == ShellOption::Extglob
                   ? config::extglob_enabled
                   : dialect_option(option, config::shell_dialect());
    }
    if (option == ShellOption::HistExpand) {
        return config::history_expansion_enabled;
    }
    if (option == ShellOption::LoginShell) {
        return config::login_mode;
    }
    const auto index = to_index(option);
    const auto& profile = config::active_profile();
    if (profile.fixed_options[index]) {
        return profile.option_defaults[index];
    }
    if (explicit_shell_options[index]) {
        return shell_options[index];
    }
    switch (option) {
        case ShellOption::Dotglob:
            return profile.option_default(option) ||
                   (profile.policy.expansion.globignore && shell_options[index]);
        case ShellOption::Rcs:
            return profile.option_default(option) && !config::no_config;
        case ShellOption::Failglob:
            return profile.policy.expansion.nomatch_errors;
        case ShellOption::Emacs:
        case ShellOption::History:
            return profile.policy.startup.interactive_editor_defaults && config::interactive_mode;
        case ShellOption::Zle:
            return interactive_mode;
        case ShellOption::ExpandAliases:
            return !profile.policy.startup.interactive_aliases_only || config::interactive_mode;
        case ShellOption::Huponexit:
            return profile.option_default(option) ||
                   (profile.policy.startup.interactive_huponexit && config::interactive_mode);
        case ShellOption::BraceExpand:
            return profile.policy.expansion.brace_expansion;
        default:
            return profile.option_default(option);
    }
}

bool Shell::is_errexit_enabled() const {
    return get_shell_option(ShellOption::Errexit);
}

void Shell::set_errexit_severity(const std::string& severity) {
    std::string lower_severity = string_utils::to_lower_copy(severity);

    auto parsed = parse_errexit_severity_value(lower_severity);
    errexit_severity_level = parsed.value_or(ErrorSeverity::ERROR);
}

std::string Shell::get_errexit_severity() const {
    return errexit_severity_name(errexit_severity_level);
}

// conditional evaluation can temporarily suppress errexit without changing the
// user's option. without a specific status, treat failure as ordinary error severity.
// callers supply a failing status. map conventional launch and syntax failures
// to their diagnostic severity before applying the configured errexit threshold.
bool Shell::should_abort_on_nonzero_exit(int exit_code) const {
    if (!is_errexit_enabled() || errexit_suppression_depth != 0) {
        return false;
    }
    if (config::is_posix_mode() || config::dialect_policy().builtin.reject_errexit_severity) {
        return true;
    }

    ErrorSeverity error_severity = ErrorSeverity::ERROR;  // default

    if (exit_code == 127) {
        error_severity = ErrorInfo::get_default_severity(ErrorType::COMMAND_NOT_FOUND);
    } else if (exit_code == 126) {
        error_severity = ErrorInfo::get_default_severity(ErrorType::PERMISSION_DENIED);
    } else if (exit_code == 2) {
        error_severity = ErrorInfo::get_default_severity(ErrorType::SYNTAX_ERROR);
    }

    return error_severity >= errexit_severity_level;
}

// collect shell-defined command names only. external executables require PATH
// lookup and are intentionally outside this inventory.
std::unordered_set<std::string> Shell::get_available_commands() const {
    std::unordered_set<std::string> cmds;
    if (builtins) {
        auto b = builtins->get_builtin_commands();
        cmds.insert(b.begin(), b.end());
    }
    for (const auto& alias : parser->get_aliases()) {
        (void)cmds.insert(alias.first);
    }

    if (interpreter) {
        auto function_names = interpreter->get_function_names();
        cmds.insert(function_names.begin(), function_names.end());
    }
    return cmds;
}

std::string Shell::get_previous_directory() const {
    return builtins->get_previous_directory();
}
