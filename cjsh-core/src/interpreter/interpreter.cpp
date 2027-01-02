/*
  interpreter.cpp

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

#include "interpreter.h"
#include "dialect_options.h"

#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cmath>
#include <csignal>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <functional>
#include <iomanip>
#include <iostream>
#include <locale>
#include <memory>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "arithmetic_evaluator.h"
#include "builtin.h"
#include "error_out.h"
#include "exec.h"
#include "exec_internal.h"
#include "flags.h"
#include "function_evaluator.h"
#include "function_export.h"
#include "function_ref.h"
#include "grammar_rules.h"
#include "interpreter_error.h"
#include "interpreter_utils.h"
#include "parameter_expansion_evaluator.h"
#include "parameter_utils.h"
#include "parser.h"
#include "parser_utils.h"
#include "pipeline_status_utils.h"
#include "read_command.h"
#include "readonly_command.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"
#include "signal_handler.h"
#include "string_utils.h"
#include "syntax_parser.h"
#include "syntax_printer.h"
#include "syntax_tree.h"
#include "trap_command.h"
#include "variable_manager.h"
#include "wait_status_utils.h"

using shell_script_interpreter::detail::collect_pending_signal_exit_code;
using shell_script_interpreter::detail::is_terminating_signal_exit_code;

// coordinate evaluation rather than treating parsing as a single up-front pass.
// structured evaluators choose which bodies run; command expansion and dispatch
// happen in that execution context, with Shell and Exec owning command launch.
// internal control-flow results must reach their enclosing function or loop.
namespace {

// distinguish fatal parameter expansion from an ordinary nonzero command result.
// The interpreter runs only on the main thread, so plain statics avoid thread_local overhead.
bool g_parameter_expansion_fatal_error = false;
bool g_input_abandoned = false;
// Level one runs a command from a script, a command string, or standard input.
int g_block_depth = 0;

struct ParsedAssignmentToken {
    std::string lhs;
    std::string rhs;
    bool append = false;
};

bool is_identifier_or_indexed_target(const std::string& lhs) {
    if (is_valid_identifier(lhs) || config::is_numeric_positional(lhs)) {
        return true;
    }

    size_t left_bracket = lhs.find('[');
    if (left_bracket == std::string::npos || lhs.back() != ']') {
        return false;
    }

    std::string name = lhs.substr(0, left_bracket);
    if (!is_valid_identifier(name)) {
        return false;
    }

    return (left_bracket + 2) < lhs.size();
}

bool parse_assignment_token(const std::string& token, ParsedAssignmentToken& parsed) {
    size_t equals_pos = std::string::npos;
    if (!token.empty() && is_valid_identifier_start(token[0])) {
        size_t i = 1;
        while (i < token.size() && is_valid_identifier_char(token[i])) {
            ++i;
        }
        if (i < token.size() && token[i] == '[') {
            int depth = 0;
            char quote = '\0';
            while (i < token.size()) {
                const char ch = token[i];
                if (ch == '\\' && quote != '\'' && i + 1 < token.size()) {
                    i += 2;
                    continue;
                }
                if (quote != '\0') {
                    if (ch == quote) {
                        quote = '\0';
                    }
                    ++i;
                    continue;
                }
                if (ch == '\'' || ch == '"') {
                    quote = ch;
                    ++i;
                    continue;
                }
                if (ch == '[') {
                    ++depth;
                } else if (ch == ']') {
                    --depth;
                    if (depth == 0) {
                        ++i;
                        break;
                    }
                }
                ++i;
            }
        }
        if (i < token.size() && token[i] == '+') {
            ++i;
        }
        if (i < token.size() && token[i] == '=') {
            equals_pos = i;
        }
    }
    std::string lhs;
    std::string rhs;
    if (equals_pos != std::string::npos) {
        lhs = token.substr(0, equals_pos);
        rhs = token.substr(equals_pos + 1);
    } else if (!split_on_first_equals(token, lhs, rhs, true)) {
        return false;
    }

    lhs = trim_whitespace(lhs);
    if (lhs.empty()) {
        return false;
    }

    bool append = false;
    if (!lhs.empty() && lhs.back() == '+') {
        append = true;
        lhs.pop_back();
    }

    if (!is_identifier_or_indexed_target(lhs)) {
        return false;
    }

    parsed.lhs = std::move(lhs);
    parsed.rhs = std::move(rhs);
    parsed.append = append;
    return true;
}

std::string strip_cjsh_prefix(std::string message) {
    const std::string prefix = "cjsh:";
    if (message.rfind(prefix, 0) == 0) {
        (void)message.erase(0, prefix.size());
        message = string_utils::trim_left_ascii_whitespace_copy(message);
    }
    if (message.rfind("cjsh ", 0) == 0) {
        (void)message.erase(0, 5);
        message = string_utils::trim_left_ascii_whitespace_copy(message);
    }
    return message;
}

}  // namespace

void ShellScriptInterpreter::check_expansion_signals() {
    if (auto signal = shell_script_interpreter::detail::collect_expansion_signal_exit_code()) {
        throw InterpreterError(*signal);
    }
    if (SignalHandler::startup_interrupted() && !SignalHandler::executing_trap()) {
        throw InterpreterError(128 + SIGINT);
    }
}

int ShellScriptInterpreter::recover_script_error(int status) {
    if (cjsh_env::script_error_requested()) {
        status = cjsh_env::get_exit_code().value_or(status);
        cjsh_env::clear_exit_request();
    } else if (cjsh_env::exit_requested() || !line_stopped()) {
        return status;
    }
    clear_line_error();
    return status;
}

void ShellScriptInterpreter::clear_line_error() {
    g_parameter_expansion_fatal_error = false;
    list_abort_ = false;
    arithmetic_abort_ = false;
    g_input_abandoned = false;
    interrupt_status_.reset();
    clear_input_stop();
}

int ShellScriptInterpreter::stop_failed_expansion(int status) {
    // An eval or a sourced file inside the try list handles its own error.
    if (zsh_try_error_.has_value() &&
        try_input_depth_ == eval_execution_depth + sourced_file_depth) {
        zsh_try_error_ = true;
        list_abort_ = true;
        return std::max(status, 1);
    }
    if (eval_execution_depth || sourced_file_depth) {
        // An assignment alone can bypass with_tree_command. Use the input's own depth.
        list_abort_ = true;
        input_stop_depth = active_input_depth_;
        // In Zsh, eval and source report their own status only in the process that read the input.
        if (config::dialect_policy().errors.source_error_context && input_pid_ == getpid()) {
            return input_from_file_ ? 126 : std::max(status, 1);
        }
        return status;
    }
    abandon_line();
    return cjsh_env::script_error_exit(status);
}

void ShellScriptInterpreter::interrupt_evaluation(int status) {
    (void)set_last_status(status);
    if (evaluation_depth_ == 0) {
        return;
    }
    interrupt_status_ = status;
    g_parameter_expansion_fatal_error = true;
    if (zsh_try_error_.has_value()) {
        zsh_try_error_ = true;  // the always construct clears the interrupt
        return;
    }
    (void)cjsh_env::script_error_exit(status);
}

// Run the ERR trap after a command that returned status. As in Bash, a command that sets the first
// ERR trap does not run that trap for its own status. True when errexit ends the shell.
bool ShellScriptInterpreter::failure_stops_shell(int status, bool had_err_trap) {
    if (status == 0 || interrupt_status_ || g_input_abandoned) {
        return false;
    }
    // Bash skips the trap after an expansion error. After an arithmetic error it also
    // ignores errexit and continues at the next line.
    const bool line_dropped = list_abort_;
    if (!line_dropped || !config::dialect_policy().execution.assignment_failure_aborts_list) {
        // Zsh runs ERR once for a failure that propagates through function calls.
        if (had_err_trap && !zsh_err_handled_ && !shell->errexit_suppressed()) {
            zsh_err_handled_ = trap_manager_execute_err_trap(status) &&
                               config::dialect_policy().execution.scoped_traps;
            if (trap_manager_consume_interrupt() || g_input_abandoned) {
                return false;
            }
        }
        list_abort_ = line_dropped;
    } else if (arithmetic_abort_) {
        return false;
    }
    return shell->should_abort_on_nonzero_exit(status);
}

bool ShellScriptInterpreter::run_debug_trap() {
    if (!trap_manager_has_active_debug_trap()) {
        return true;
    }
    if (g_input_abandoned) {
        return false;
    }
    const int status = trap_manager_execute_debug_trap();
    return !trap_manager_consume_interrupt() && !g_input_abandoned &&
           (status == 0 || !shell->get_shell_option(ShellOption::Extdebug));
}

// Translate expansion and evaluation failures into shell diagnostics and statuses.
int ShellScriptInterpreter::handle_runtime_exception(const std::runtime_error& error) {
    const auto* failure = dynamic_cast<const InterpreterError*>(&error);
    const auto kind = failure != nullptr ? failure->kind : InterpreterError::Kind::Runtime;
    int status = 2;
    bool is_arithmetic = false;
    switch (kind) {
        case InterpreterError::Kind::SignalExit:
            return failure->exit_status;
        case InterpreterError::Kind::InputAbort:
            status = stop_failed_expansion(failure->exit_status);
            break;
        case InterpreterError::Kind::Nounset:
        case InterpreterError::Kind::Parameter:
            if (config::dialect_policy().execution.stop_failed_expansion &&
                kind == InterpreterError::Kind::Nounset) {
                status = stop_failed_expansion();
                break;
            }
            [[fallthrough]];
        case InterpreterError::Kind::Nesting:
            status = cjsh_env::parameter_error_exit();
            abandon_line();
            break;
        case InterpreterError::Kind::Command:
            status = 1;
            break;
        case InterpreterError::Kind::ShellExit:
            status = cjsh_env::script_error_exit(1);
            break;
        case InterpreterError::Kind::Arithmetic:
            is_arithmetic = true;
            if (config::dialect_policy().execution.stop_failed_expansion) {
                status = stop_failed_expansion();
                break;
            }
            [[fallthrough]];
        case InterpreterError::Kind::ListAbort:
            if (!config::is_posix_mode()) {
                status = 1;
                list_abort_ = true;
            } else {
                status = cjsh_env::posix_line_error_exit(2);
            }
            break;
        case InterpreterError::Kind::GlobNoMatch:
            status = 1;
            if (config::dialect_policy().execution.assignment_failure_aborts_list) {
                list_abort_ = true;
            } else if (config::dialect_policy().execution.stop_failed_expansion) {
                status = stop_failed_expansion();
            }
            break;
        case InterpreterError::Kind::Runtime:
            status = cjsh_env::posix_line_error_exit(2);
            break;
    }
    arithmetic_abort_ = is_arithmetic;

    print_error(
        {ErrorType::RUNTIME_ERROR, ErrorSeverity::ERROR, "", strip_cjsh_prefix(error.what()), {}});
    pipeline_status_utils::set_last_status_env(status);
    return status;
}

ShellScriptInterpreter::ShellScriptInterpreter() : parser(nullptr) {
    if (config::active_profile().initialize_environment) {
        variable_manager.set_variable_attribute("KEYTIMEOUT", VariableManager::AttrInteger, true,
                                                false, true);
    }
    variable_manager.initialize_optind();
}

ShellScriptInterpreter::~ShellScriptInterpreter() = default;

void ShellScriptInterpreter::set_parser(Parser* parser) {
    this->parser = parser;
}

void ShellScriptInterpreter::set_error_source(const std::string& source) {
    error_source = source;
}

const std::string& ShellScriptInterpreter::get_error_source() const {
    return error_source;
}

void ShellScriptInterpreter::abandon_line() {
    if (config::interactive_mode && config::execute_command &&
        !config::dialect_policy().startup.recover_interactive_input) {
        list_abort_ = true;  // -i -c continues at the next line, as an interactive shell does
    } else {
        g_parameter_expansion_fatal_error = true;
    }
}

int ShellScriptInterpreter::abandon_input() const {
    // A startup file ends, but the shell still runs the command of -c. An exit handler ends, but
    // the shell keeps its exit status. As in Bash, a subshell of -c takes the status of the error.
    const bool command_string = config::execute_command && !cjsh_env::startup_active();
    const bool child = SignalHandler::is_forked_child();
    const bool ends_exit_trap = child && command_string && trap_manager_in_exit_trap() &&
                                !shell->main_exit_handlers_active();
    if ((child || command_string) && (!shell->running_exit_handlers() || ends_exit_trap)) {
        const bool ends_with_one =
            command_string || SignalHandler::in_substitution() || runs_one_builtin_;
        // As in Bash, a child of an EXIT trap ends with the status before the last trap action.
        const int status = shell->exit_trap_child_status().value_or(ends_with_one ? 1 : 2);
        cjsh_env::detail::g_exit_reason = cjsh_env::detail::ExitReason::ScriptError;
        cjsh_env::set_exit_code(status);
        return status;
    }
    // A substitution in the prompt runs outside an input, so nothing would resume it.
    g_input_abandoned = evaluation_depth_ > 0;
    return 2;
}

bool ShellScriptInterpreter::resume_input() {
    if (!g_input_abandoned) {
        return false;
    }
    clear_line_error();
    return true;
}

int ShellScriptInterpreter::stop_input(int status) {
    input_stop_depth = g_block_depth;
    return status;
}

int ShellScriptInterpreter::block_depth() {
    return g_block_depth;
}

bool ShellScriptInterpreter::parameter_expansion_failed() {
    return g_parameter_expansion_fatal_error || g_input_abandoned;
}

bool ShellScriptInterpreter::input_abandoned() {
    return g_input_abandoned;
}

ShellScriptInterpreter::SyntaxError::SyntaxError(size_t line_num, const std::string& msg)
    : position({line_num, 0, 0}),
      severity(ErrorSeverity::ERROR),
      error_code("SYN001"),
      message(msg) {
}

ShellScriptInterpreter::SyntaxError::SyntaxError(ErrorPosition pos, ErrorSeverity sev,
                                                 const std::string& code, const std::string& msg,
                                                 const std::string& suggestion)
    : position(pos), severity(sev), error_code(code), message(msg), suggestion(suggestion) {
}

VariableManager& ShellScriptInterpreter::get_variable_manager() {
    return variable_manager;
}

int ShellScriptInterpreter::execute_subshell_body(cjsh::FunctionRef<int()> body, bool job_child,
                                                  std::string_view text) {
    // Read the request also for a job child. If it stays set, the first subshell in the body
    // runs in this process, and its exit ends the body.
    const bool in_place = std::exchange(run_next_subshell_in_place_, false);
    if (job_child || in_place) {
        shell->inherit_job_process_group();
    } else {
        const pid_t pid = SignalHandler::fork_substitution_member();
        if (pid < 0) {
            print_error({ErrorType::RUNTIME_ERROR,
                         ErrorSeverity::ERROR,
                         "subshell",
                         "failed to fork for subshell execution",
                         {"Check system process limits."}});
            return 1;
        }
        if (pid > 0) {
            int status = 0;
            if (exec_utils::wait_for_child(pid, &status) < 0) {
                return set_last_status(1);
            }
            // The executor prints the same message for each other foreground command.
            if (const std::string message = wait_status_utils::signal_message(status);
                !message.empty()) {
                print_error({ErrorType::UNKNOWN_ERROR, std::string(text), message, {}});
            }
            return set_last_status(exec_internal::extract_exit_code(status));
        }
    }
    SignalHandler::enter_subshell();
    trap_manager_enter_subshell();
    if (!config::is_posix_mode()) {
        // Bash ignores break here.
        loop_depth = 0;
    }
    int exit_code = 0;
    tail_context_ = TailContext::Subshell;
    try {
        exit_code = body();
    } catch (...) {
        // Run the EXIT trap below, as Bash does after an error.
        exit_code = exec_utils::exception_exit_status();
    }
    tail_context_ = TailContext::None;
    // A signal that ended the body is the status, also when the body ran in a capture child.
    // An EXIT trap cannot replace that status.
    const auto signal_status = [](int status) {
        const int signum = SignalHandler::termination_signal();
        return signum != 0 ? 128 + signum : status;
    };
    exit_code = signal_status(read_exit_code_or(exit_code));

    pid_t reaped;
    do {
        reaped = waitpid(-1, nullptr, WNOHANG);
    } while (reaped > 0 || (reaped < 0 && errno == EINTR));

    // exit() destroys function-local statics (including JobManager) before
    // the inherited shell cleanup callback, which then accesses freed state.
    // run shell hooks explicitly and leave C++ teardown to the parent.
    try {
        shell->run_exit_handlers(exit_code);
    } catch (...) {
        exec_utils::exit_child_after_exception();
    }
    exit_code = signal_status(read_exit_code_or(exit_code));
    (void)std::cout.flush();
    (void)std::cerr.flush();
    (void)std::clog.flush();
    (void)std::fflush(nullptr);
    read_command_flush_buffer();
    exec_utils::exit_child_with_status(exit_code);
}

// invoke already expanded arguments with temporary positional parameters and a
// function-local variable scope. return is consumed here rather than escaping as
// an unwind request to the function's caller.
int ShellScriptInterpreter::execute_function_call(
    const function_evaluator::FunctionMap::value_type& function,
    std::vector<std::string> parameters, bool* explicit_return) {
    // stop runaway recursion before it overflows the stack, as zsh's FUNCNEST does.
    if (cjsh_env::stack_nearly_exhausted()) {
        throw InterpreterError(function.first + ": maximum nesting depth exceeded",
                               InterpreterError::Kind::Nesting);
    }

    // A hook, a widget, a completion function, or a trap at the prompt runs outside an input.
    // An interrupt or an abandoned input there ends with that function.
    struct FunctionEvaluationScope {
        ShellScriptInterpreter& self;
        ~FunctionEvaluationScope() {
            if (--self.evaluation_depth_ == 0 && (self.interrupt_status_ || g_input_abandoned)) {
                self.clear_line_error();
            }
        }
    } evaluation_scope{*this};
    begin_evaluation();

    if (function.second->loader) {
        const std::string name = function.first;
        if (!load_function(name, parameters)) {
            return set_last_status(1);
        }
        return execute_function_call(*functions.find(name), std::move(parameters), explicit_return);
    }

    // keep the active definition alive if the body unsets or redefines itself.
    const auto function_definition = function.second;
    std::optional<config::ScopedDialect> sticky_dialect_scope;
    if (function_definition->sticky_dialect) {
        sticky_dialect_scope.emplace(function_definition->sticky_dialect, true);
    }
    std::optional<DialectState::TraceScope> trace;
    std::optional<Shell::EmulationScope> emulation;
    std::optional<LocalTrapScope> traps;
    std::optional<FunctionErrTrapScope> err_trap;
    const auto& profile = config::active_profile();
    if (profile.policy.execution.trace_redirections) {
        trace.emplace(shell->dialect_state.trace, DialectState::Trace{});
    }
    if (profile.options && profile.options->apply) {
        emulation.emplace(*shell, function_definition->emulation);
        if (profile.policy.variables.typeset_attributes && function_definition->traced) {
            shell->set_shell_option(ShellOption::Xtrace, true);
        }
    }
    if (profile.policy.execution.scoped_traps) {
        traps.emplace();
    } else {
        err_trap.emplace();
    }
    const auto saved_tail_exec = std::exchange(tail_context_, TailContext::None);
    // A loop of the caller does not enclose the body.
    struct RestoreLoopDepth {
        int& depth;
        int saved;
        ~RestoreLoopDepth() {
            depth = saved;
        }
    } restore_loop_depth{loop_depth, std::exchange(loop_depth, 0)};

    const LocalScope locals(*this, LocalScope::Kind::Function);
    const size_t active_func_depth = variable_manager.function_scope_depth();
    const std::string call_source =
        !function_definition->defined_source.empty()
            ? function_definition->defined_source
            : (!error_source.empty() ? error_source : variable_manager.get_variable_value("0"));
    push_call_frame(function.first, call_source, ActiveLineScope::current_line());
    const DialectEvaluation evaluation(
        "shfunc", function.first, function_definition->defined_source,
        function_definition->tree_line + 1 - function_definition->header_lines);
    struct PopCallFrame {
        ShellScriptInterpreter& interp;
        TailContext tail_exec;
        ~PopCallFrame() {
            interp.tail_context_ = tail_exec;
            if (!cjsh_env::exit_keeps_function_context()) {
                interp.pop_call_frame();
            }
        }
    } pop_call_frame_guard{*this, saved_tail_exec};

    int exit_code;
    {
        const flags::ScopedParameterZero parameter_zero(
            function.first, (config::dialect_policy().execution.function_arg_zero &&
                             shell->get_shell_option(ShellOption::FunctionArgZero)));
        flags::ScopedPositionalParameters positional_params(std::move(parameters));
        if (config::dialect_policy().builtin.local_getopts) {
            variable_manager.set_local_variable("OPTIND", "1");
            (void)cjsh_env::set_shell_variable_value("GETOPTS_POS", "1");
        }
        const auto& definition = *function_definition;
        const auto& tree = *definition.tree_list;
        const auto& body = tree.items.front().and_or.pipelines.front().commands.front();
        // The braces that define a Zsh function do not run an extra DEBUG trap.
        const bool group = config::dialect_policy().execution.multiline_functions &&
                           body.kind == syntax::CommandKind::Group && body.lists.size() == 1 &&
                           body.redirections.empty();
        // As in Bash, a function that inherits the DEBUG trap runs it once before the body. The
        // action sees the call in BASH_COMMAND and the line where the body starts in LINENO.
        if (!config::dialect_policy().execution.scoped_traps &&
            shell->get_shell_option(ShellOption::Functrace) &&
            trap_manager_has_active_debug_trap()) {
            const ActiveLineScope line(definition.tree_line + 1);
            const int status = trap_manager_execute_debug_trap();
            // A return in the action ends the function, so the RETURN trap still runs.
            if (status != 0 && !control_flow.pending() &&
                shell->get_shell_option(ShellOption::Extdebug)) {
                return set_last_status(locals.finish(status));
            }
        }
        exit_code = execute_tree_list(group ? body.lists.front() : tree, *definition.tree_source, 0,
                                      config::dialect_policy().execution.function_relative_lines
                                          ? definition.header_lines
                                          : definition.tree_line);

        if (auto returned = control_flow.consume_return()) {
            exit_code = *returned;
            if (explicit_return != nullptr) {
                *explicit_return = true;
            }
        }
        (void)set_last_status(exit_code);
        if (traps) {
            exit_code = traps->execute_exit(exit_code);
        }
        // As in Bash, the action reads the parameters and local variables of the function.
        if (trap_manager_has_active_return_trap()) {
            trap_manager_execute_return_trap(exit_code, false, active_func_depth);
        }
    }

    return set_last_status(locals.finish(exit_code));
}

ShellScriptInterpreter::LocalScope::LocalScope(ShellScriptInterpreter& owner, Kind kind)
    : owner_(owner), parent_(owner.local_scope_), kind_(kind) {
    owner_.variable_manager.push_scope();
    owner_.local_scope_ = this;
    if (kind_ == Kind::Command) {
        ++owner_.command_scope_depth_;
    }
}

ShellScriptInterpreter::LocalScope::~LocalScope() {
    if (!cjsh_env::exit_keeps_function_context()) {
        owner_.variable_manager.pop_scope();
    }
    owner_.local_scope_ = parent_;
    if (kind_ == Kind::Command) {
        --owner_.command_scope_depth_;
    }
}

int ShellScriptInterpreter::LocalScope::finish(int status) const {
    if (error_.empty() || cjsh_env::exit_requested()) {
        return status;
    }
    const ActiveLineScope line(owner_.last_pipeline_line_);
    return owner_.handle_runtime_exception(InterpreterError(error_));
}

void ShellScriptInterpreter::defer_local_error(std::string message) {
    if (!local_scope_) {
        throw InterpreterError(message);
    }
    // A sourced file can add a call frame without creating a new local scope.
    local_scope_->error_ = std::move(message);
}

int ShellScriptInterpreter::invoke_function(const std::vector<std::string>& args) {
    if (args.empty()) {
        return set_last_status(0);
    }

    auto it = functions.find(args[0]);
    if (it == functions.end()) {
        return set_last_status(127);
    }

    return execute_function_call(*it, {args.begin() + 1, args.end()});
}

int ShellScriptInterpreter::assign_array_values(
    const std::string& name, const std::vector<VariableManager::ArrayElement>& elements,
    bool append, bool external_prefix) {
    const int status = pending_assignment_exit_status.value_or(0);
    pending_assignment_exit_status.reset();
    const bool subscript =
        config::dialect_policy().variables.dense_arrays && name.find('[') != std::string::npos;
    if (!readonly_manager_can_assign(name, "assignment") ||
        (subscript &&
         !readonly_manager_can_assign(variable_manager.write_target_name(name), "assignment"))) {
        list_abort_ =
            list_abort_ || config::dialect_policy().execution.assignment_failure_aborts_list;
        return external_prefix ? 1 : cjsh_env::readonly_assignment_exit();
    }
    if (!subscript && !is_valid_identifier(name) && !config::is_numeric_positional(name)) {
        throw InterpreterError(name + ": cannot assign list to array member",
                               InterpreterError::Kind::ListAbort);
    }
    if (!variable_manager.assign_array_literal(name, elements, append)) {
        print_error({ErrorType::INVALID_ARGUMENT,
                     "assignment",
                     "invalid array assignment for '" + name + "'",
                     {}});
        if (config::dialect_policy().execution.assignment_failure_aborts_list &&
            variable_manager.is_circular_nameref(name)) {
            list_abort_ = true;
        }
        return 1;
    }
    return status;
}

// Apply assignment words from the syntax tree. Return -1 for an invalid assignment word.
int ShellScriptInterpreter::handle_env_assignment(const std::vector<std::string>& expanded_args,
                                                  int default_status, bool external_prefix) {
    if (expanded_args.empty()) {
        return -1;
    }

    auto assignment_success_status = [this, default_status] {
        int status = pending_assignment_exit_status.value_or(default_status);
        pending_assignment_exit_status.reset();
        return status;
    };

    auto clear_assignment_status = [this] { pending_assignment_exit_status.reset(); };

    std::vector<ParsedAssignmentToken> assignments;
    for (const auto& arg : expanded_args) {
        ParsedAssignmentToken parsed;
        if (!parse_assignment_token(arg, parsed)) {
            return -1;
        }
        assignments.push_back(std::move(parsed));
    }
    for (const auto& parsed : assignments) {
        if (config::is_posix_mode() && parsed.lhs.find('[') != std::string::npos) {
            print_error({ErrorType::SYNTAX_ERROR,
                         "assignment",
                         "[POSIX005] Arrays are disabled in POSIX mode",
                         {}});
            return cjsh_env::posix_error_exit(2);
        }

        std::string base_name = variable_manager.write_target_name(parsed.lhs);
        if (!readonly_manager_can_assign(base_name, "assignment")) {
            clear_assignment_status();
            return external_prefix ? 1 : cjsh_env::readonly_assignment_exit();
        }

        if (!variable_manager.assign_variable(parsed.lhs, parsed.rhs, parsed.append)) {
            print_error({ErrorType::INVALID_ARGUMENT,
                         "assignment",
                         "invalid assignment target: " + parsed.lhs,
                         {}});
            clear_assignment_status();
            return 1;
        }
    }
    return assignment_success_status();
}

int ShellScriptInterpreter::dispatch_arguments(Command command) {
    if (command.login_name) {
        return run_pipeline({std::move(command)});
    }
    if (command.command_trace && !command.traced) {
        shell->trace_command(command);
        command.traced = true;
    }
    auto& args = command.args;
    if (args.empty()) {
        return set_last_status(command.empty_command_status);
    }
    if (command.assignment_word_count == args.size()) {
        const int status = handle_env_assignment(args, command.empty_command_status);
        if (status >= 0) {
            return set_last_status(status);
        }
    }

    cjsh_env::PreparedCommand prepared;
    const size_t first = command.collect_env_assignments(prepared.assignments);
    if (!cjsh_env::remove_readonly_assignments(prepared.assignments, first < args.size())) {
        return set_last_status(cjsh_env::readonly_assignment_exit(args, first));
    }
    if (first < args.size()) {
        const std::string& program = args[first];
        if (const auto function = resolve_function(program); function != functions.end()) {
            if (!command.traced) {
                shell->trace_command(args, first);
            }
            if (first != 0) {
                return run_pipeline({std::move(command)});
            }
            args.erase(args.begin());
            return execute_function_call(*function, std::move(args));
        }
    }

    prepared.set_args(std::move(args), first);
    prepared.traced = command.traced;
    prepared.tail_exec = command.tail_exec;
    prepared.job_text = std::move(command.job_text);
    return set_last_status(shell->execute_prepared_command(std::move(prepared)));
}

int ShellScriptInterpreter::with_tree_command(size_t line, cjsh::FunctionRef<int()> action) {
    if (control_flow.pending()) {
        return control_flow.status();
    }
    if (g_input_abandoned) {
        return 2;
    }
    struct DepthScope {
        DepthScope() {
            ++g_block_depth;
        }
        ~DepthScope() {
            --g_block_depth;
        }
        DepthScope(const DepthScope&) = delete;
        DepthScope& operator=(const DepthScope&) = delete;
    } depth_scope;
    if (shell) {
        shell->mark_terminal_dirty();
    }
    if (!skip_validation_mode) {
        g_parameter_expansion_fatal_error = false;
    }

    if (shell == nullptr) {
        print_error({ErrorType::FATAL_ERROR, "", "shell not initialized properly", {}});
    }

    if (parser == nullptr) {
        std::vector<std::string> empty_suggestions;
        ErrorInfo error(ErrorType::FATAL_ERROR, ErrorSeverity::CRITICAL, "",
                        "shell not initialized properly", empty_suggestions);
        print_error(error);
        return 1;
    }

    const int status = action();
    control_flow.finish_command(status);
    return status;
}

// wire arithmetic reads and writes to live variable scope. assignments update an
// existing local binding first; POSIX readonly failures become expansion errors.
std::string ShellScriptInterpreter::format_decimal(double value, bool fixed, int precision) {
    const bool zsh = config::dialect_policy().expansion.floating_arithmetic;
    if (std::isnan(value)) {
        return zsh ? "NaN" : "nan";
    }
    if (std::isinf(value)) {
        return std::string(std::signbit(value) ? "-" : "") + (zsh ? "Inf" : "inf");
    }
    std::ostringstream stream;
    stream.imbue(std::locale::classic());
    if (fixed) {
        stream << std::fixed << std::setprecision(precision >= 0 ? precision : 10);
    } else if (zsh && precision >= 0) {
        stream << std::scientific << std::setprecision(precision > 0 ? precision - 1 : 9);
    } else {
        stream << std::setprecision(precision >= 0 ? precision : (zsh ? 17 : 15));
    }
    stream << value;
    auto text = stream.str();
    if (zsh && text.find_first_of(".eE") == std::string::npos) {
        text += '.';
    }
    return text;
}

long long ShellScriptInterpreter::evaluate_arithmetic_expression(std::string_view expr,
                                                                 std::optional<double>* real,
                                                                 int* literal_base) {
    static const auto read_value = [](void* context, std::string_view name_view,
                                      std::optional<double>* decimal) -> long long {
        auto* self = static_cast<ShellScriptInterpreter*>(context);
        const std::string name(name_view);
        if (!config::dialect_policy().expansion.extended_arithmetic) {
            return ArithmeticEvaluator::integer_operand(
                self->variable_manager.get_variable_value(name));
        }
        // The extended grammar treats variable values as expressions.
        std::string_view var_value;
        bool known_set = false;
        const bool require_value = shell && shell->get_shell_option(ShellOption::Nounset);
        // ArithmeticEvaluator only forwards identifiers or ident[subscript].
        const auto& variables = self->variable_manager;
        const bool bare = !name_view.empty() && name_view.back() != ']';
        if (bare) {
            if (decimal) {
                if (const auto number = variables.get_float_value(name)) {
                    *decimal = *number;
                    return 0;
                }
            }
            const auto lookup = self->variable_manager.find_plain_scalar_ptr(name);
            if (lookup.resolved) {
                if (lookup.value == nullptr) {
                    if (require_value) {
                        throw InterpreterError(name + ": parameter not set",
                                               InterpreterError::Kind::Nounset);
                    }
                    return 0;
                }
                var_value = *lookup.value;
                known_set = true;
            }
        }
        if (known_set) {
            if (var_value.empty()) {
                return 0;
            }
            const size_t len = var_value.size();
            const char first = var_value[0];
            if (len == 1 && first >= '0' && first <= '9') {
                return first - '0';
            }
            if (len <= 18 && first >= '1' && first <= '9') {
                long long value = first - '0';
                bool all_digits = true;
                for (size_t i = 1; i < len; ++i) {
                    const char ch = var_value[i];
                    if (ch < '0' || ch > '9') {
                        all_digits = false;
                        break;
                    }
                    value = value * 10 + (ch - '0');
                }
                if (all_digits) {
                    return value;
                }
            } else if (len >= 2 && len <= 19 && first == '-' && var_value[1] >= '1' &&
                       var_value[1] <= '9') {
                long long value = var_value[1] - '0';
                bool all_digits = true;
                for (size_t i = 2; i < len; ++i) {
                    const char ch = var_value[i];
                    if (ch < '0' || ch > '9') {
                        all_digits = false;
                        break;
                    }
                    value = value * 10 + (ch - '0');
                }
                if (all_digits) {
                    return -value;
                }
            }
        }
        std::string value_storage;
        if (!known_set) {
            value_storage = bare && decimal ? variables.get_declared_value(name)
                                            : variables.get_variable_value(name);
            var_value = value_storage;
            if (var_value.empty()) {
                // Bash accepts a missing element of an array that has a value.
                const std::string base = name.substr(0, name.find('['));
                if (require_value && !self->variable_manager.variable_is_set(name) &&
                    (base == name || !self->variable_manager.variable_is_set(base + "[@]"))) {
                    throw InterpreterError(base + ": parameter not set",
                                           InterpreterError::Kind::Nounset);
                }
                return 0;
            }
            if (var_value.size() == 1 && var_value[0] == '0') {
                return 0;
            }
        }
        if (var_value[0] >= '1' && var_value[0] <= '9') {
            long long value = 0;
            const char* begin = var_value.data();
            const char* end = begin + var_value.size();
            const auto parsed = std::from_chars(begin, end, value);
            if (parsed.ec == std::errc{} && parsed.ptr == end) {
                return value;
            }
        }
        // The expression syntax accepts blanks and newlines.
        const std::string_view spaces = config::is_posix_mode() ? " \t\n\v\f\r" : " \t\n";
        const size_t value_begin = var_value.find_first_not_of(spaces);
        if (value_begin == std::string_view::npos) {
            return 0;
        }
        var_value =
            var_value.substr(value_begin, var_value.find_last_not_of(spaces) + 1 - value_begin);

        if (self->arithmetic_recursion_depth_ >= 1024) {
            throw ArithmeticError(name + ": expression recursion level exceeded");
        }
        struct DepthScope {
            int& value;
            ~DepthScope() {
                --value;
            }
        } scope{++self->arithmetic_recursion_depth_};
        // The expression can assign to the variable that holds its own text.
        if (known_set) {
            value_storage.assign(var_value);
            var_value = value_storage;
        }
        return self->evaluate_arithmetic_expression(var_value, decimal);
    };
    auto read_var = [](void* context, std::string_view name) {
        return read_value(context, name, nullptr);
    };

    auto write_var = [](void* context, std::string_view name_view, long long value) {
        auto* self = static_cast<ShellScriptInterpreter*>(context);
        const std::string name(name_view);
        if (readonly_manager_is(name)) {
            if (config::is_posix_mode()) {
                throw InterpreterError("parameter expansion error: " + name + ": readonly variable",
                                       InterpreterError::Kind::Parameter);
            }
            throw ArithmeticError(name + ": readonly variable");
        }
        if (!self->variable_manager.assign_numeric_variable(name, value)) {
            // As in Bash, the expression keeps its result.
            (void)self->variable_manager.report_element_of_nameref(name, false);
        }
        using Prefix = cjsh_env::TemporaryEnvAssignmentScope;
        if (Prefix::HiddenGlobal::any_prefix()) {
            Prefix::record_result(name, std::to_string(value));
        }
    };

    auto resolve_target = [](void* context, std::string_view name_view) -> std::string {
        const size_t bracket = name_view.find('[');
        if (bracket == std::string_view::npos || name_view.back() != ']' ||
            bracket + 2 >= name_view.size()) {
            return {};
        }
        auto* self = static_cast<ShellScriptInterpreter*>(context);
        const std::string_view subscript_expr =
            name_view.substr(bracket + 1, name_view.size() - bracket - 2);
        // A name reference can evaluate another subscript.
        if (VariableManager::parse_decimal_index(subscript_expr) &&
            !self->variable_manager.has_any_nameref()) {
            return {};
        }
        const std::string base(name_view.substr(0, bracket));
        const std::string resolved_base = self->variable_manager.write_target_name(base);
        if (self->variable_manager.is_associative_array(resolved_base)) {
            return {};
        }
        if (subscript_expr == "@" || subscript_expr == "*") {
            return {};
        }
        const long long index = self->evaluate_value_subscript(subscript_expr);
        return base + "[" + std::to_string(index) + "]";
    };

    ArithmeticEvaluator evaluator(this, read_var, write_var, resolve_target);
    const auto& expansion = config::dialect_policy().expansion;
    if (!expansion.floating_arithmetic) {
        return evaluator.evaluate(expr, nullptr, expansion.extended_arithmetic);
    }
    ArithmeticEvaluator::FloatingPoint floating;
    if (shell && config::active_profile().modules) {
        floating.modules = &shell->dialect_modules();
        floating.variables = &variable_manager;
    }
    floating.read = [this](std::string_view name, std::optional<double>& number) {
        return read_value(this, name, &number);
    };
    floating.write = [this](std::string_view name, double value) {
        const std::string target(name);
        if (readonly_manager_is(target)) {
            throw ArithmeticError(target + ": readonly variable");
        }
        if (config::dialect_policy().expansion.floating_arithmetic && is_valid_identifier(target) &&
            !variable_manager.variable_is_set(target)) {
            variable_manager.set_variable_attribute(target, VariableManager::AttrFloat, true,
                                                    variable_manager.is_local_variable(target),
                                                    false);
        }
        if (!variable_manager.assign_variable(target, format_decimal(value, false))) {
            throw ArithmeticError(target + ": cannot assign a value");
        }
    };
    const auto result = evaluator.evaluate(expr, &floating);
    if (literal_base) {
        *literal_base = floating.literal_base;
    }
    if (real) {
        *real = floating.result;
    } else if (floating.result) {
        return ArithmeticEvaluator::integer(*floating.result);
    }
    return result;
}

long long ShellScriptInterpreter::evaluate_subscript(std::string_view expr) {
    try {
        // Double quotes in a subscript only group text. Single quotes stay, as in Bash.
        if (expr.find('"') != std::string_view::npos) {
            std::string text(expr);
            (void)text.erase(std::remove(text.begin(), text.end(), '"'), text.end());
            return evaluate_arithmetic_expression(text);
        }
        return evaluate_arithmetic_expression(expr);
    } catch (const ArithmeticError& error) {
        throw SubscriptError(error.what());
    }
}

// A subscript such as $x or ${!x} can expand to a[$x] or a[${!x}] without an arithmetic read.
void ShellScriptInterpreter::check_subscript_recursion(std::string_view expr) {
    if (cjsh_env::stack_nearly_exhausted()) {
        throw InterpreterError(std::string(expr) + ": expression recursion level exceeded",
                               InterpreterError::Kind::ListAbort);
    }
}

// The executor expands the subscripts of a command. A subscript that a value holds, as in
// printf -v 'a[$((i))]' or let 'x=a[$i]', still needs its expansions.
long long ShellScriptInterpreter::evaluate_value_subscript(std::string_view expr) {
    check_subscript_recursion(expr);
    return evaluate_subscript(expr.find_first_of("$`") == std::string_view::npos
                                  ? std::string(expr)
                                  : expand_subscript(expr, true));
}

config::SubscriptRange ShellScriptInterpreter::subscript_range(
    std::string_view expr, long long size, std::string_view target,
    std::optional<std::string_view> scalar) {
    if (const auto resolve = config::active_profile().subscript) {
        return resolve(*this, pattern_matcher, expr, size, target, scalar);
    }
    if (!target.empty() && (expr == "@" || expr == "*")) {
        return {{0, size - 1}};
    }
    const auto start = target.empty() ? evaluate_subscript(expr) : evaluate_value_subscript(expr);
    const bool one_based = config::uses_one_based_arrays();
    const auto index = start < 0 ? size + start : start - (one_based ? 1 : 0);
    return {{index, index}, start, !one_based || start != 0};
}

bool ShellScriptInterpreter::match_pattern(const std::string& text, const std::string& pattern,
                                           bool top_level_alternatives) {
    if (!config::dialect_policy().expansion.extended_patterns ||
        pattern.find("(#") == std::string::npos) {
        return pattern_matcher.matches_pattern(text, pattern, top_level_alternatives);
    }
    PatternMatcher::Captures captures;
    if (!pattern_matcher.matches_pattern(text, pattern, top_level_alternatives, &captures)) {
        return false;
    }
    store_pattern_match(captures, text, 0, text.size());
    return true;
}

void ShellScriptInterpreter::store_pattern_match(const PatternMatcher::Captures& captures,
                                                 std::string_view text, size_t begin, size_t end) {
    const auto offset = [&](size_t byte, size_t extra) {
        return std::to_string(string_utils::character_count(text.substr(0, byte)) + extra);
    };
    if (captures.whole) {
        variable_manager.assign_variable("MATCH", std::string(text.substr(begin, end - begin)));
        variable_manager.assign_variable("MBEGIN", offset(begin, 1));
        variable_manager.assign_variable("MEND", offset(end, 0));
    }
    if (!captures.groups.empty()) {
        std::vector<std::string> values;
        std::vector<std::string> starts;
        std::vector<std::string> ends;
        for (const auto& [group_begin, group_end] : captures.groups) {
            const bool missing = group_begin == std::string::npos;
            values.emplace_back(missing ? "" : text.substr(group_begin, group_end - group_begin));
            starts.push_back(missing ? "-1" : offset(group_begin, 1));
            ends.push_back(missing ? "-1" : offset(group_end, 0));
        }
        variable_manager.set_indexed_array_elements("match", values);
        variable_manager.set_indexed_array_elements("mbegin", starts);
        variable_manager.set_indexed_array_elements("mend", ends);
    }
}

// publish scalar status together with the executor's most recent pipeline vector.
// Control requests are carried separately from the published numeric status.
int ShellScriptInterpreter::set_last_status(int code) {
    Exec* executor = (shell && shell->executor) ? shell->executor.get() : nullptr;
    pipeline_status_utils::apply_execution_status_env(code, executor);

    return code;
}

// parsed commands cross into process/redirection ownership here. report executor
// diagnostics before exposing its result to subsequent expansions and conditions.
int ShellScriptInterpreter::run_pipeline(const std::vector<Command>& cmds) {
    if (!shell || !shell->executor) {
        return set_last_status(1);
    }

    int exit_code = shell->executor->execute_pipeline(cmds);
    shell->executor->print_error_if_needed(exit_code);
    return set_last_status(exit_code);
}

ParameterExpansionEvaluator& ShellScriptInterpreter::parameter_evaluator() {
    if (!param_evaluator_) {
        auto var_reader = [this](const std::string& name) -> std::string {
            if (active_param_context_ != nullptr && active_param_context_->element != nullptr) {
                return *active_param_context_->element;
            }
            return variable_manager.get_variable_value(name);
        };
        auto var_writer = [this](const std::string& name, const std::string& value) {
            if (config::dialect_policy().expansion.identifier_assignments_only &&
                !is_valid_identifier(name)) {
                throw InterpreterError("invalid name: " + name, InterpreterError::Kind::ListAbort);
            }
            if (readonly_manager_is(name)) {
                throw InterpreterError(name + ": readonly variable",
                                       InterpreterError::Kind::ListAbort);
            }

            if (!variable_manager.assign_variable(name, value, false)) {
                (void)variable_manager.report_element_of_nameref(name, true);
                if (variable_manager.is_circular_nameref(name)) {
                    throw InterpreterError(name + ": invalid assignment target",
                                           InterpreterError::Kind::ListAbort);
                }
            }
        };
        auto var_checker = [this](const std::string& name) -> bool {
            if (active_param_context_ != nullptr && active_param_context_->element != nullptr) {
                return true;
            }
            return !name.empty() && variable_manager.variable_is_set(name);
        };
        auto pattern_match_fn = [this](const std::string& text,
                                       const std::string& pattern) -> bool {
            return match_pattern(text, pattern);
        };
        auto array_length_reader = [this](const std::string& name) -> std::optional<size_t> {
            if (name == "@" || name == "*") {
                if (config::dialect_policy().expansion.joined_positional_length) {
                    return parameter_utils::get_special_parameter_value(name).size();
                }
                return flags::get_positional_parameter_count();
            }
            return variable_manager.get_array_length(name);
        };
        auto array_keys_reader = [this](const std::string& name) -> std::string {
            return variable_manager.get_array_keys(name);
        };
        auto value_word_expander = [this](const std::string& word) -> std::string {
            auto* ctx = active_param_context_;
            if (ctx == nullptr || ctx->operand_expander == nullptr || !(*ctx->operand_expander)) {
                return word;
            }
            if (!ctx->cache_operands) {
                return (*ctx->operand_expander)(word);
            }
            if (!(*ctx->operand_cache)) {
                *ctx->operand_cache = (*ctx->operand_expander)(word);
            }
            return **ctx->operand_cache;
        };
        auto pattern_word_expander = [this](const std::string& word) -> std::string {
            auto* ctx = active_param_context_;
            if (ctx == nullptr || ctx->pattern_expander == nullptr || !(*ctx->pattern_expander)) {
                return word;
            }
            if (!ctx->cache_operands) {
                return (*ctx->pattern_expander)(word);
            }
            if (!(*ctx->pattern_cache)) {
                *ctx->pattern_cache = (*ctx->pattern_expander)(word);
            }
            return **ctx->pattern_cache;
        };
        auto indirect_reader = [this](const std::string& name) -> std::string {
            return variable_manager.get_indirect_value(name);
        };
        param_evaluator_ = std::make_unique<ParameterExpansionEvaluator>(
            std::move(var_reader), std::move(var_writer), std::move(var_checker),
            std::move(pattern_match_fn), std::move(array_length_reader),
            std::move(array_keys_reader), std::move(value_word_expander),
            std::move(indirect_reader),
            [this](const std::string& text, const std::string& pattern, bool longest) {
                return pattern_matcher.match_end_positions(text, pattern, longest);
            },
            std::move(pattern_word_expander),
            [this](const std::string& text, size_t begin, size_t end, const std::string& pattern) {
                store_pattern_match(PatternMatcher::match_captures(text, begin, end, pattern), text,
                                    begin, end);
                // The next replacement reads this match, so its text is not reusable.
                if (auto* ctx = active_param_context_; ctx != nullptr && ctx->operand_cache) {
                    ctx->operand_cache->reset();
                }
            });
    }
    return *param_evaluator_;
}

// supply parameter evaluation with live scope, assignment checks, array access,
// and context-sensitive word expansion. default words and patterns do not share
// ordinary argv splitting rules, especially inside a quoted POSIX expansion.
std::string ShellScriptInterpreter::expand_parameter_expression(
    const std::string& param_expr,
    const std::function<std::string(const std::string&)>& operand_expander, size_t name_end,
    const std::function<std::string(const std::string&)>& pattern_expander,
    std::vector<std::string>* elements, const ZshMatchOptions* options) {
    if (elements == nullptr && is_valid_identifier(param_expr) &&
        (!shell || !shell->get_shell_option(ShellOption::Nounset))) {
        return variable_manager.get_variable_value(param_expr);
    }
    auto& evaluator = parameter_evaluator();
    std::optional<std::string> operand_cache;
    std::optional<std::string> pattern_cache;
    ParamExpandContext context{nullptr,        &operand_expander, &pattern_expander,
                               &operand_cache, &pattern_cache,    elements != nullptr};
    struct ContextScope {
        ParamExpandContext*& slot;
        ParamExpandContext* previous;
        ContextScope(ParamExpandContext*& target, ParamExpandContext* next)
            : slot(target), previous(target) {
            slot = next;
        }
        ~ContextScope() {
            slot = previous;
        }
        ContextScope(const ContextScope&) = delete;
        ContextScope& operator=(const ContextScope&) = delete;
    } scope(active_param_context_, &context);

    if (elements != nullptr) {
        const std::string_view parameter_name = std::string_view(param_expr).substr(0, name_end);
        const std::string_view operation = std::string_view(param_expr).substr(name_end);
        const size_t subscript = parameter_name.rfind('[');
        const bool zsh_star_transform =
            config::active_profile().expansion && subscript != std::string_view::npos &&
            parameter_name.substr(subscript) == "[*]" &&
            is_valid_identifier(parameter_name.substr(0, subscript)) && !operation.empty() &&
            std::string_view("#%/").find(operation.front()) != std::string_view::npos;
        if (zsh_star_transform && !elements->empty()) {
            std::string ifs_storage;
            const auto separator =
                string_utils::first_character(cjsh_env::get_ifs_delimiters_view(ifs_storage));
            elements->assign(1, string_utils::join_strings(*elements, separator));
            context.element = &elements->front();
            elements->front() = evaluator.expand(param_expr, name_end, options);
            return {};
        }
        if (elements->empty() && config::active_profile().expansion && !operation.empty() &&
            std::string_view("#%/").find(operation.front()) != std::string_view::npos) {
            // Zsh expands the operands of an empty array once, and it reports their errors.
            std::string empty;
            context.element = &empty;
            (void)evaluator.expand(param_expr, name_end, options);
            return {};
        }
        for (auto& value : *elements) {
            context.element = &value;
            value = evaluator.expand(param_expr, name_end, options);
        }
        return {};
    }
    return evaluator.expand(param_expr, name_end);
}

std::string ShellScriptInterpreter::get_variable_value(const std::string& var_name) {
    return variable_manager.get_variable_value(var_name);
}

bool ShellScriptInterpreter::variable_is_set(const std::string& var_name) {
    return variable_manager.variable_is_set(var_name);
}

std::string ShellScriptInterpreter::function_location(const std::string& name) const {
    const auto it = functions.find(name);
    return it == functions.end()
               ? std::string()
               : std::to_string(it->second->tree_line + 1) + ' ' + it->second->defined_source;
}

bool ShellScriptInterpreter::set_function_body(const std::string& name, const std::string& body) {
    // Parse a definition without evaluating text outside the function body.
    const std::string source = "fn() {\n" + body + "\n}";
    try {
        auto list = syntax::parse_program(source, syntax::current_grammar_rules());
        if (list.items.size() == 1 && list.items.front().and_or.pipelines.size() == 1 &&
            list.items.front().and_or.pipelines.front().commands.size() == 1) {
            auto& definition = list.items.front().and_or.pipelines.front().commands.front();
            if (!name.empty() && definition.kind == syntax::CommandKind::Function &&
                definition.children.size() == 1 && definition.children.front().lists.size() == 1 &&
                definition.children.front().redirections.empty()) {
                definition.name = name;
                definition.words.clear();
                if (execute_compound(definition, source, 0) != 0) {
                    return false;
                }
                functions.at(name)->defined_source.clear();
                return true;
            }
        }
    } catch (const syntax::SyntaxError& error) {
        print_error({ErrorType::SYNTAX_ERROR, name, error.what(), {}});
        return false;
    }
    print_error({ErrorType::SYNTAX_ERROR, name, "invalid function body", {}});
    return false;
}

std::string ShellScriptInterpreter::function_source(const std::string& name) const {
    const auto it = functions.find(name);
    return it == functions.end() ? std::string{} : it->second->defined_source;
}

bool ShellScriptInterpreter::has_function(const std::string& name) const {
    return function_evaluator::has_function(functions, name);
}

bool ShellScriptInterpreter::has_sticky_function_dialect(const std::string& name) const {
    const auto it = functions.find(name);
    return it != functions.end() && it->second != nullptr && it->second->sticky_dialect != nullptr;
}

std::vector<std::pair<std::string, config::ShellDialect>>
ShellScriptInterpreter::get_sticky_function_dialects() const {
    std::vector<std::pair<std::string, config::ShellDialect>> result;
    for (const auto& [name, def] : functions) {
        if (def != nullptr && def->sticky_dialect != nullptr) {
            result.emplace_back(name, def->sticky_dialect->dialect);
        }
    }
    std::sort(result.begin(), result.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });
    return result;
}

function_evaluator::FunctionMap::const_iterator ShellScriptInterpreter::resolve_function(
    const std::string& name) const {
    const auto it = functions.find(name);
    if (it != functions.end() && config::is_posix_mode() && is_posix_special_builtin(name)) {
        return functions.end();
    }
    return it;
}

bool ShellScriptInterpreter::resolves_to_function(const std::string& name) const {
    return resolve_function(name) != functions.end();
}

bool ShellScriptInterpreter::unset_function(const std::string& name) {
    if (readonly_function_manager_is(name)) {
        print_error({ErrorType::INVALID_ARGUMENT, "unset", name + ": readonly function", {}});
        return false;
    }
    exported_function_manager_clear(name);
    trap_manager_function_removed(name);
    functions.erase(name);
    return true;
}

void ShellScriptInterpreter::replace_function(
    const std::string& name, std::shared_ptr<function_evaluator::FunctionDefinition> definition) {
    if (definition) {
        functions[name] = std::move(definition);
    } else {
        (void)functions.erase(name);
    }
}

std::vector<std::string> ShellScriptInterpreter::get_function_names() const {
    return function_evaluator::get_function_names(functions);
}

bool ShellScriptInterpreter::function_traced(const std::string& name) const {
    const auto it = functions.find(name);
    return it != functions.end() && it->second && it->second->traced;
}

void ShellScriptInterpreter::set_function_trace(const std::string& name, bool enabled) {
    if (const auto it = functions.find(name); it != functions.end() && it->second) {
        it->second->traced = enabled;
    }
}

std::optional<std::string> ShellScriptInterpreter::get_function_definition_text(
    const std::string& name) const {
    const auto it = functions.find(name);
    if (it == functions.end() || !it->second || !it->second->tree_source) {
        return std::nullopt;
    }
    if (!it->second->autoload_flags.empty()) {
        return name + " () {\n\t# undefined\n\tbuiltin autoload -" + it->second->autoload_flags +
               "\n}";
    }
    const auto& body = it->second->tree_list->items.front().and_or.pipelines.front().commands;
    return syntax::print_function(config::dialect_policy().execution.quote_function_names
                                      ? cjsh_env::quote_reusable_value(name)
                                      : name,
                                  body.front(), *it->second->tree_source, it->second->traced);
}

std::optional<std::string> ShellScriptInterpreter::function_body(const std::string& name) const {
    const auto it = functions.find(name);
    if (it == functions.end() || !it->second || !it->second->tree_source) {
        return std::nullopt;
    }
    if (!it->second->autoload_flags.empty()) {
        return it->second->autoload_flags.find('U') == std::string::npos ? "builtin autoload -X"
                                                                         : "builtin autoload -XU";
    }
    const auto& body =
        it->second->tree_list->items.front().and_or.pipelines.front().commands.front();
    return syntax::print_function_body(body, *it->second->tree_source);
}

bool ShellScriptInterpreter::is_local_variable(const std::string& name) const {
    return variable_manager.is_local_variable(name);
}

bool ShellScriptInterpreter::unset_local_variable(const std::string& name) {
    return variable_manager.unset_local_variable(name);
}

void ShellScriptInterpreter::mark_local_as_exported(const std::string& name) {
    variable_manager.mark_local_as_exported(name);
}

bool ShellScriptInterpreter::in_function_scope() const {
    return variable_manager.in_function_scope();
}

void ShellScriptInterpreter::push_source_scope() {
    ++source_depth;
}

void ShellScriptInterpreter::pop_source_scope() {
    if (source_depth > 0) {
        --source_depth;
    }
}

bool ShellScriptInterpreter::in_source_scope() const {
    return source_depth > 0;
}
