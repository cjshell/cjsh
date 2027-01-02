/*
  interpreter_utils.cpp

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

#include "interpreter_utils.h"

#include <csignal>
#include <optional>
#include <string>

#include "exec.h"
#include "interpreter.h"
#include "shell.h"
#include "shell_env.h"
#include "signal_handler.h"
#include "string_utils.h"
#include "trap_command.h"

namespace shell_script_interpreter::detail {

std::string trim(const std::string& s) {
    return string_utils::trim_ascii_whitespace_copy(s);
}

namespace {
// Each interactive command starts with a fresh interrupt state.
bool g_shell_interrupted = false;
}  // namespace

void clear_shell_interrupt() {
    g_shell_interrupted = false;
    if (shell && shell->executor) {
        shell->executor->clear_foreground_interrupt();
    }
}

int pending_signal_exit_code(const SignalProcessingResult& result) {
#ifdef SIGTERM
    if (result.sigterm) {
        return 128 + SIGTERM;
    }
#endif
#ifdef SIGHUP
    if (result.sighup) {
        return 128 + SIGHUP;
    }
#endif
#ifdef SIGINT
    if (result.sigint ||
        (SignalHandler::startup_interrupted() && !SignalHandler::executing_trap())) {
        g_shell_interrupted = true;
        return 128 + SIGINT;
    }
#endif
    return -1;
}

// dispatch pending signals at evaluation boundaries and preserve an explicit exit
// override. no value means evaluation may continue, not a successful command result.
std::optional<int> collect_pending_signal_exit_code_slow() {
    if (!shell) {
        return std::nullopt;
    }

    // After a command abandoned the input, the signals wait for the next line.
    if (ShellScriptInterpreter::input_abandoned()) {
        return 2;
    }
    SignalProcessingResult pending = shell->process_pending_signals();
    int exit_code = pending_signal_exit_code(pending);
    if (ShellScriptInterpreter::input_abandoned()) {
        return 2;
    }
    if (cjsh_env::exit_requested()) {
        return cjsh_env::get_exit_code().value_or(exit_code < 0 ? 0 : exit_code);
    }
    if (exit_code < 0) {
        // A Zsh trap function can stop the evaluation.
        const auto* interpreter = shell->get_interpreter();
        return interpreter ? interpreter->interrupt_status() : std::nullopt;
    }
    return exit_code;
}

bool is_terminating_signal_exit_code(int exit_code) {
    if (exit_code != 128 + SIGINT && exit_code != 256 + SIGINT) {
        return false;
    }
    if (g_shell_interrupted) {
        return true;
    }
    // After a trapped or ignored SIGINT, the commands continue.
    if (trap_manager_has_trap(SIGINT)) {
        return false;
    }
    return SignalHandler::interrupt_pending() ||
           (config::interactive_mode && shell && shell->is_job_control_enabled() &&
            shell->executor && shell->executor->foreground_job_interrupted());
}

bool should_skip_line(const std::string& line) {
    return line == "fi" || line == "then" || line == "else" || line == "done" || line == "esac" ||
           line == "}" || line == ";;";
}

}  // namespace shell_script_interpreter::detail
