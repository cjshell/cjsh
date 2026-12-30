/*
  test_executor.cpp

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

#include <sys/resource.h>
#include <sysexits.h>
#include <unistd.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "arithmetic_evaluator.h"
#include "builtin.h"
#include "cjsh_filesystem.h"
#include "exec.h"
#include "flags.h"
#include "grammar_rules.h"
#include "interpreter.h"
#include "interpreter_error.h"
#include "parser.h"
#include "pipeline_status_utils.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"
#include "test_support.h"
#include "variable_manager.h"

std::unique_ptr<Shell> shell;

int main() {
    test_support::initialize_shell(shell);
    test_support::Counts counts;
    auto check = [&](bool condition, const char* message) {
        if (!counts.check(condition)) {
            (void)std::fprintf(stderr, "[FAIL] %s\n", message);
        }
    };
    for (const auto& profile : config::dialects) {
        check(config::parse_shell_dialect(profile.name) == profile.id, profile.name);
        check(config::dialect_for_invocation(profile.invocation()) == profile.id, profile.name);
        const config::ScopedDialect scope(profile.id);
        check(std::string_view(config::shell_dialect_name()) == profile.name, profile.name);
        check(syntax::current_grammar_rules().dialect == profile.id, profile.name);
    }
    check(config::parse_shell_dialect("sh") == config::ShellDialect::Posix, "Parse the sh alias");
    check(config::dialect_for_invocation("posix") == config::ShellDialect::Cjsh,
          "Only the sh invocation selects POSIX mode");
    check(!config::parse_shell_dialect(""), "Reject an empty dialect name");
    {
        const config::ScopedDialect bash(config::ShellDialect::Bash);
        check(shell->get_builtins()->has_builtin_entry("shopt") &&
                  !shell->get_builtins()->has_builtin_entry("setopt") &&
                  shell->get_shell_option(ShellOption::Progcomp),
              "Bash provides shopt and enables programmable completion");
        shell->set_shell_option(ShellOption::Progcomp, false);
        {
            const config::ScopedDialect zsh(config::ShellDialect::Zsh);
            check(!shell->get_builtins()->has_builtin_entry("shopt") &&
                      shell->get_builtins()->has_builtin_entry("setopt") &&
                      config::uses_one_based_arrays() &&
                      syntax::current_grammar_rules().short_loops,
                  "Zsh provides setopt and uses its own grammar and defaults");
            shell->set_shell_option(ShellOption::KshArrays, true);
            shell->set_shell_option(ShellOption::ShortLoops, false);
            check(!config::uses_one_based_arrays() && !syntax::current_grammar_rules().short_loops,
                  "Explicit options override Zsh defaults");
        }
        check(config::shell_dialect() == config::ShellDialect::Bash &&
                  !shell->get_shell_option(ShellOption::Progcomp) &&
                  !shell->get_shell_option(ShellOption::KshArrays),
              "A nested dialect preserves its caller's explicit options");
    }
    {
        constexpr std::array session_options = {ShellOption::Monitor,    ShellOption::Vi,
                                                ShellOption::Emacs,      ShellOption::History,
                                                ShellOption::Hashall,    ShellOption::Noexec,
                                                ShellOption::LoginShell, ShellOption::Ignoreeof};
        const auto saved = shell->capture_option_snapshot();
        for (bool value : {false, true}) {
            for (bool specified : {false, true}) {
                auto requested = saved;
                requested.values.fill(value);
                requested.explicit_flags.fill(specified);
                shell->restore_option_snapshot(requested);
                const auto restored = shell->capture_option_snapshot();
                shell->apply_scoped_dialect_options(config::ShellDialect::Bash, nullptr);
                const auto scoped = shell->capture_option_snapshot();
                for (const auto& descriptor : get_shell_option_descriptors()) {
                    const auto option = descriptor.option;
                    const auto i = static_cast<size_t>(option);
                    const bool keep = std::find(session_options.begin(), session_options.end(),
                                                option) != session_options.end();
                    const auto& expected = keep ? saved : requested;
                    check(restored.values[i] == expected.values[i] &&
                              restored.explicit_flags[i] == expected.explicit_flags[i] &&
                              scoped.values[i] == (keep && saved.values[i]) &&
                              scoped.explicit_flags[i] == (keep && saved.explicit_flags[i]),
                          (std::string("check scoped option ") + descriptor.name).c_str());
                }
            }
        }
        shell->restore_option_snapshot(saved);
    }
    Exec& executor = *shell->executor;
    (void)cjsh_env::set_shell_variable_value("PIPESTATUS", "stale");
    pipeline_status_utils::apply_execution_status_env(17, nullptr);
    check(pipeline_status_utils::last_status() == 17 &&
              !cjsh_env::shell_variable_is_set("PIPESTATUS"),
          "publishing a status without an executor clears stale PIPESTATUS");
    pipeline_status_utils::apply_execution_status_env(0, &executor);
    check(!cjsh_env::shell_variable_is_set("PIPESTATUS"), "a new executor has no pipeline status");
    executor.set_last_single_pipeline_status(1);
    pipeline_status_utils::apply_execution_status_env(1, &executor);
    check(cjsh_env::get_shell_variable_value("PIPESTATUS") == "1",
          "single-status transition updates cached PIPESTATUS slot");
    executor.set_last_single_pipeline_status(1);
    pipeline_status_utils::apply_execution_status_env(1, &executor);
    check(cjsh_env::get_shell_variable_value("PIPESTATUS") == "1",
          "unchanged single-status skips redundant updates");
    (void)cjsh_env::set_shell_variable_value("PIPESTATUS", "overwritten");
    pipeline_status_utils::apply_execution_status_env(1, &executor);
    check(cjsh_env::get_shell_variable_value("PIPESTATUS") == "1",
          "external overwrite invalidates PIPESTATUS cache");
    (void)cjsh_env::unset_shell_variable_value("PIPESTATUS");
    executor.set_last_single_pipeline_status(0);
    pipeline_status_utils::apply_execution_status_env(0, &executor);
    check(cjsh_env::get_shell_variable_value("PIPESTATUS") == "0",
          "unset invalidates PIPESTATUS cache and recreates the variable");
    executor.set_last_pipeline_statuses({7, 0});
    pipeline_status_utils::apply_execution_status_env(0, &executor);
    config::set_shell_dialect(config::ShellDialect::Bash);
    check(cjsh_env::get_shell_variable_value("PIPESTATUS[1]") == "0",
          "Bash exposes each pipeline status by index");
    shell->register_hook(HookType::Precmd, "false");
    shell->execute_hooks(HookType::Precmd);
    shell->clear_hooks(HookType::Precmd);
    check(pipeline_status_utils::last_status() == 0 &&
              cjsh_env::get_shell_variable_value("PIPESTATUS[0]") == "7" &&
              cjsh_env::get_shell_variable_value("PIPESTATUS[1]") == "0",
          "hooks preserve the pipeline status array");
    config::set_shell_dialect(config::ShellDialect::Cjsh);
    check(cjsh_env::get_shell_variable_value("PIPESTATUS") == "7 0" &&
              !cjsh_env::shell_variable_is_set("PIPESTATUS[1]"),
          "native mode restores scalar PIPESTATUS after a hook");
    {
        const config::ScopedDialect bash(config::ShellDialect::Bash);
        auto& variables = shell->get_interpreter()->get_variable_manager();
        variables.set_pipeline_status_array({5});
        variables.set_pipeline_status_array({3});
        check(variables.get_variable_value("PIPESTATUS[0]") == "3" &&
                  !variables.variable_is_set("PIPESTATUS[1]"),
              "A single status replaces the previous pipeline");
        check(variables.assign_variable("PIPESTATUS[3]", "extra"),
              "A script can change the status array");
        variables.set_pipeline_status_array({0});
        check(variables.get_variable_value("PIPESTATUS[0]") == "0" &&
                  !variables.variable_is_set("PIPESTATUS[3]"),
              "The next command removes extra status entries");
    }
    check(executor.execute_pipeline({}) == EX_USAGE, "an empty pipeline reports a usage error");
    check(executor.get_last_pipeline_statuses() == std::vector<int>{EX_USAGE},
          "the empty pipeline records its error status");
    check(executor.execute_prepared_command_sync({}) == EX_DATAERR &&
              executor.get_last_pipeline_statuses() == std::vector<int>{EX_DATAERR},
          "an empty prepared command records a data error");
    check(executor.execute_prepared_command_sync(
              cjsh_env::prepare_command({"CJSH_EXECUTOR_ASSIGNMENT=prepared"})) == 0 &&
              cjsh_env::get_shell_variable_value("CJSH_EXECUTOR_ASSIGNMENT") == "prepared",
          "an assignment-only prepared command updates the shell");
    Command assignment;
    assignment.args = {"CJSH_EXECUTOR_ASSIGNMENT=pipeline"};
    assignment.assignment_word_count = 1;
    check(executor.execute_pipeline({assignment}) == 0 &&
              cjsh_env::get_shell_variable_value("CJSH_EXECUTOR_ASSIGNMENT") == "pipeline",
          "an assignment-only pipeline updates the shell");
    assignment.args = {"CJSH_EXECUTOR_ASSIGNMENT=persistent", ":"};
    check(executor.execute_pipeline({assignment}) == 0 &&
              cjsh_env::get_shell_variable_value("CJSH_EXECUTOR_ASSIGNMENT") == "persistent",
          "assignments before the colon builtin persist in the shell");
    const auto empty_capture = exec_utils::execute_with_stdout_capture({});
    check(!empty_capture.success && empty_capture.exit_code == -1 && empty_capture.output.empty(),
          "capture without a callback reports that it could not start a child");

    int calls = 0;
    Command stage;
    stage.tree_action = [&](Command&) {
        ++calls;
        return 23;
    };
    stage.negate_pipeline = true;
    check(executor.execute_pipeline({stage}) == 0 && calls == 1,
          "negation inverts the action status");
    check(executor.get_last_pipeline_statuses() == std::vector<int>{23},
          "negation preserves the original stage status");

    shell->set_shell_option(ShellOption::Noexec, true);
    Command background = stage;
    background.background = true;
    check(executor.execute_pipeline({background}) == 1 && calls == 1,
          "noexec skips a negated background action");
    check(executor.get_last_pipeline_statuses() == std::vector<int>{23},
          "noexec preserves foreground statuses for a background pipeline");
    check(executor.execute_pipeline({stage, stage}) == 1 && calls == 1,
          "noexec skips both foreground stages before applying negation");
    check(executor.get_last_pipeline_statuses() == std::vector<int>({0, 0}),
          "noexec records a zero status for each foreground stage");
    pipeline_status_utils::apply_execution_status_env(1, &executor);
    check(cjsh_env::get_shell_variable_value("PIPESTATUS") == "0 0",
          "publishing a negated pipeline retains both stage statuses");
    shell->set_shell_option(ShellOption::Noexec, false);
    stage.negate_pipeline = false;
    Command empty;
    empty.empty_command_status = 5;
    check(executor.execute_pipeline({stage, empty}) == 5,
          "a final command without words gives the status of its expansion");
    check(executor.get_last_pipeline_statuses() == std::vector<int>({23, 5}),
          "a final command without words preserves the preceding stage status");

    cjsh_env::request_exit();
    for (const auto dialect : {config::ShellDialect::Cjsh, config::ShellDialect::Posix}) {
        config::set_shell_dialect(dialect);
        const int fallback = dialect == config::ShellDialect::Posix ? 2 : 1;
        cjsh_env::clear_exit_code();
        check(exec_utils::exception_exit_status() == fallback,
              "an unset requested exit status uses the dialect default");
        for (const int invalid : {0, -1, 256}) {
            cjsh_env::set_exit_code(invalid);
            check(exec_utils::exception_exit_status() == fallback,
                  "an invalid requested exit status uses the dialect default");
        }
        cjsh_env::set_exit_code(255);
        check(exec_utils::exception_exit_status() == 255, "the child keeps a valid exit status");
    }
    cjsh_env::clear_exit_request();

    const char* sanitizer_env = std::getenv("CJSH_TEST_SANITIZERS");
    if (sanitizer_env != nullptr && std::string_view(sanitizer_env) == "1") {
        counts.skipped += 7;
        (void)std::printf(
            "[SKIP] Linux sanitizers need file descriptors during exhaustion checks\n");
    } else {
        struct rlimit saved_limit{};
        int probe[2];
        if (getrlimit(RLIMIT_NOFILE, &saved_limit) != 0 || pipe(probe) != 0) {
            std::perror("file descriptor limit");
            return 1;
        }
        const auto two_free = static_cast<rlim_t>(std::max(probe[0], probe[1]) + 1);
        close(probe[0]);
        close(probe[1]);
        for (const auto limit : {rlim_t{0}, two_free}) {
            const struct rlimit reduced{limit, saved_limit.rlim_max};
            if (setrlimit(RLIMIT_NOFILE, &reduced) != 0) {
                std::perror("setrlimit");
                return 1;
            }
            const auto result = exec_utils::execute_command_vector_for_output_with_progress(
                {"/bin/echo", "captured"}, {});
            check(!result.success && result.exit_code == -1 && result.output.empty(),
                  "capture reports failure when it cannot open both pipes");
            if (limit == 0) {
                check(shell->execute(R"sh(x=$(echo 'one\ttwo'); y=$(printf '%s-%03d' "$x" 7))sh") ==
                              0 &&
                          cjsh_env::get_shell_variable_value("y") == "one\ttwo-007",
                      "POSIX echo and printf capture output without file descriptors");
                const auto spawned =
                    exec_utils::capture_spawned_output({"/bin/echo", "captured"}, {});
                check(!spawned.success && spawned.exit_code == -1 && spawned.output.empty(),
                      "spawn reports failure when it cannot open the capture pipe");
            }
            check(executor.execute_pipeline({stage, stage, stage}) == EX_OSERR &&
                      executor.get_last_pipeline_statuses() == std::vector<int>{EX_OSERR},
                  "a pipeline records the pipe allocation error");
            if (limit == two_free) {
                const bool released = pipe(probe) == 0;
                check(released, "capture releases the first pipe when the second pipe fails");
                if (released) {
                    close(probe[0]);
                    close(probe[1]);
                }
            }
        }
        if (setrlimit(RLIMIT_NOFILE, &saved_limit) != 0) {
            std::perror("restore file descriptor limit");
            return 1;
        }
    }
    const auto result =
        exec_utils::execute_command_vector_for_output_with_progress({"/bin/echo", "captured"}, {});
    check(result.success && result.output == "captured\n", "capture succeeds after recovery");

    {
        config::set_shell_dialect(config::ShellDialect::Cjsh);
        const auto spawned_ok = exec_utils::spawn_external_with_stdout_capture(
            {"/bin/echo", "spawned_ok"}, "/bin/echo");
        check(spawned_ok.has_value() && spawned_ok->success && spawned_ok->exit_code == 0 &&
                  spawned_ok->output == "spawned_ok\n",
              "direct posix_spawn capture collects stdout and zero status");

        const auto spawned_fail =
            exec_utils::spawn_external_with_stdout_capture({"/bin/sh", "-c", "exit 1"}, "/bin/sh");
        check(spawned_fail.has_value() && !spawned_fail->success && spawned_fail->exit_code == 1 &&
                  spawned_fail->output.empty(),
              "direct posix_spawn capture preserves nonzero exit status");

        Command redir_cmd;
        redir_cmd.add_redirection(CommandRedirectionType::Output, "/dev/null", STDOUT_FILENO);
        const auto spawned_silenced = exec_utils::spawn_external_with_stdout_capture(
            {"/bin/echo", "hidden"}, "/bin/echo", redir_cmd.redirection_order);
        check(spawned_silenced.has_value() && spawned_silenced->success &&
                  spawned_silenced->output.empty(),
              "direct posix_spawn capture applies explicit stdout redirection over capture pipe");

        shell->set_shell_option(ShellOption::Noclobber, true);
        const auto spawned_noclobber = exec_utils::spawn_external_with_stdout_capture(
            {"/bin/echo", "blocked"}, "/bin/echo", redir_cmd.redirection_order);
        shell->set_shell_option(ShellOption::Noclobber, false);
        check(!spawned_noclobber.has_value(),
              "direct posix_spawn capture defers clobbering redirections under noclobber");

        Command herestring_cmd;
        herestring_cmd.add_redirection(CommandRedirectionType::HereString, "hi", STDIN_FILENO);
        const auto spawned_herestring = exec_utils::spawn_external_with_stdout_capture(
            {"/bin/cat"}, "/bin/cat", herestring_cmd.redirection_order);
        check(!spawned_herestring.has_value(),
              "direct posix_spawn capture defers here-strings to the fork path");

        cjsh_filesystem::reset_path_hash();
        const std::string readonly_true = cjsh_filesystem::resolve_executable_readonly("true");
        check(!readonly_true.empty() && cjsh_filesystem::get_path_hash_entries().empty(),
              "readonly executable lookup does not populate the command hash table");
        const std::string hashed_true = cjsh_filesystem::resolve_executable_for_execution("true");
        const auto before_entries = cjsh_filesystem::get_path_hash_entries();
        const std::string readonly_again = cjsh_filesystem::resolve_executable_readonly("true");
        const auto after_entries = cjsh_filesystem::get_path_hash_entries();
        check(!hashed_true.empty() && readonly_again == hashed_true && before_entries.size() == 1 &&
                  after_entries.size() == 1 && before_entries[0].hits == after_entries[0].hits,
              "readonly executable lookup reuses cached path without incrementing hit counts");

        Command echo_stage;
        echo_stage.args = {"echo", "inline_pipe"};
        Command cat_stage;
        cat_stage.args = {"/bin/cat"};
        cat_stage.add_redirection(CommandRedirectionType::Output, "/dev/null", STDOUT_FILENO);
        check(executor.execute_pipeline({echo_stage, cat_stage}) == 0 &&
                  executor.get_last_pipeline_statuses() == std::vector<int>({0, 0}),
              "non-monitor pipeline with inline echo and redirected stage reports zero statuses");

        Command false_stage;
        false_stage.args = {"/bin/sh", "-c", "exit 1"};
        false_stage.add_redirection(CommandRedirectionType::Output, "/dev/null", STDOUT_FILENO);
        shell->set_shell_option(ShellOption::Pipefail, true);
        const int pipefail_status = executor.execute_pipeline({echo_stage, false_stage});
        shell->set_shell_option(ShellOption::Pipefail, false);
        check(pipefail_status == 1 &&
                  executor.get_last_pipeline_statuses() == std::vector<int>({0, 1}),
              "non-monitor pipeline preserves stage statuses and pipefail exit code");
    }

    {
        ShellScriptInterpreter* interpreter = shell->get_interpreter();
        auto reset_interpreter = [&] {
            cjsh_env::clear_exit_request();
            cjsh_env::clear_exit_code();
            shell->set_shell_option(ShellOption::Nounset, false);
            config::set_shell_dialect(config::ShellDialect::Cjsh);
            (void)shell->execute(":");
        };
        auto handle_capturing_stderr = [&](const std::runtime_error& error, std::string& diag) {
            std::ostringstream captured;
            std::streambuf* const saved_buf = std::cerr.rdbuf(captured.rdbuf());
            const int status = interpreter->handle_runtime_exception(error);
            std::cerr.rdbuf(saved_buf);
            diag = captured.str();
            return status;
        };

        reset_interpreter();
        std::string diag;
        (void)cjsh_env::set_shell_variable_value("?", "0");
        const int signal_status = handle_capturing_stderr(InterpreterError(143), diag);
        check(signal_status == 143 && diag.empty() && !interpreter->line_stopped() &&
                  pipeline_status_utils::last_status() == 0,
              "structured signal exit unwinds silently with its exit status");

        reset_interpreter();
        shell->set_shell_option(ShellOption::Nounset, true);
        for (const char* spoofed :
             {"__CJSH_SIGNAL_EXIT__:42", "parameter expansion error: fake",
              "x: maximum nesting depth exceeded", "x: parameter not set", "x: ambiguous redirect",
              "x: bad substitution", "no match: *"}) {
            const int status = handle_capturing_stderr(std::runtime_error(spoofed), diag);
            check(status == 2 && !diag.empty() && !interpreter->line_stopped() &&
                      !cjsh_env::exit_requested(),
                  "plain runtime_error text cannot select a non-runtime exit policy");
            reset_interpreter();
            shell->set_shell_option(ShellOption::Nounset, true);
        }

        for (const auto kind : {InterpreterError::Kind::Nounset, InterpreterError::Kind::Parameter,
                                InterpreterError::Kind::Nesting}) {
            reset_interpreter();
            const int status = handle_capturing_stderr(InterpreterError("fatal", kind), diag);
            check(status == 1 && interpreter->line_stopped() && cjsh_env::exit_requested(),
                  "structured fatal error kinds request script exit and stop the line");
        }

        reset_interpreter();
        check(handle_capturing_stderr(InterpreterError("redirect", InterpreterError::Kind::Command),
                                      diag) == 1 &&
                  !interpreter->line_stopped() && !cjsh_env::exit_requested(),
              "structured redirect error returns status 1 without stopping the line");

        reset_interpreter();
        check(handle_capturing_stderr(InterpreterError("list", InterpreterError::Kind::ListAbort),
                                      diag) == 1 &&
                  interpreter->line_stopped() && !cjsh_env::exit_requested(),
              "structured list-abort error returns status 1 and stops the line");

        reset_interpreter();
        config::set_shell_dialect(config::ShellDialect::Posix);
        check(handle_capturing_stderr(InterpreterError("list", InterpreterError::Kind::ListAbort),
                                      diag) == 2 &&
                  cjsh_env::exit_requested(),
              "structured list-abort error requests POSIX exit with status 2");

        reset_interpreter();
        check(
            handle_capturing_stderr(
                InterpreterError("no match: *", InterpreterError::Kind::GlobNoMatch), diag) == 1 &&
                !interpreter->line_stopped(),
            "structured failglob error keeps the line running in native mode");

        reset_interpreter();
        config::set_shell_dialect(config::ShellDialect::Bash);
        check(
            handle_capturing_stderr(
                InterpreterError("no match: *", InterpreterError::Kind::GlobNoMatch), diag) == 1 &&
                interpreter->line_stopped(),
            "structured failglob error stops the line in Bash mode");

        reset_interpreter();
        check(handle_capturing_stderr(ArithmeticError("arith"), diag) == 1 &&
                  interpreter->line_stopped() && !cjsh_env::exit_requested(),
              "ArithmeticError returns status 1 and stops the line in native mode");

        reset_interpreter();
        check(handle_capturing_stderr(SubscriptError("sub"), diag) == 1 &&
                  interpreter->line_stopped() && !cjsh_env::exit_requested(),
              "SubscriptError returns status 1 and stops the line in native mode");

        reset_interpreter();
    }

    {
        const auto measure = [&](const char* workload, const std::string& script,
                                 const char* expected) {
            const auto correct = [&] {
                return cjsh_env::get_shell_variable_value("result") == expected;
            };
            check(shell->execute(script) == 0 && correct(), workload);
            int status = 0;
            test_support::report_function_time("Shell::execute", workload,
                                               [&] { status |= shell->execute(script); });
            check(status == 0 && correct(), workload);
        };
        measure("arithmetic", R"sh(
            result=0
            i=1
            while [ "$i" -le 32 ]; do
                result=$((result+i))
                i=$((i+1))
            done
        )sh",
                "528");
        measure("branching", R"sh(
            result=0
            i=1
            while [ "$i" -le 30 ]; do
                if [ $((i%3)) -eq 0 ]; then result=$((result+10))
                elif [ $((i%2)) -eq 0 ]; then result=$((result+1))
                fi
                i=$((i+1))
            done
        )sh",
                "110");
        measure("function_calls", R"sh(
            add_pair() { local first="$1" second="$2"; result=$((result+first+second)); }
            result=0
            i=1
            while [ "$i" -le 16 ]; do
                add_pair "$i" 3
                i=$((i+1))
            done
        )sh",
                "184");
        measure("indexed_array", R"sh(
            arr=(4 7 11 13 17)
            result=0
            i=0
            while [ "$i" -lt 16 ]; do
                offset=$((i%4))
                value=${arr[offset]}
                result=$((result+value))
                for part in "${arr[@]:offset:2}"; do result=$((result+part)); done
                i=$((i+1))
            done
        )sh",
                "472");
        measure("parameter_expansion", R"sh(
            result=
            suffix=
            i=1
            while [ "$i" -le 16 ]; do
                file=/src/lib/item$i.ext
                base=${file##*/}
                stem=${base%.ext}
                result=${stem/item/file}-${suffix:-ok}
                i=$((i+1))
            done
        )sh",
                "file16-ok");
        measure("printf_v", R"sh(
            result=
            i=1
            while [ "$i" -le 16 ]; do
                printf -v result '%s-%04d' row "$i"
                i=$((i+1))
            done
        )sh",
                "row-0016");
    }
    {
        // Select one element near the end. Copying every element costs 32 times as much.
        auto& variables = shell->get_interpreter()->get_variable_manager();
        const auto prepare = [&](const std::string& name, size_t size) {
            std::vector<std::string> values(size, "other");
            values[size - 2] = name;
            check(variables.set_indexed_array_elements(name, values), "create the slice input");
        };
        prepare("medium", 1024);
        prepare("large", 32768);
        const std::string medium = R"(result="${medium[@]:1022:1}")";
        const std::string large = R"(result="${large[@]:32766:1}")";
        check(shell->execute(medium) == 0 && variables.get_variable_value("result") == "medium" &&
                  shell->execute(large) == 0 && variables.get_variable_value("result") == "large",
              "each indexed slice selects only the requested element");
        const double growth = test_support::paired_growth(
            medium, large,
            [](std::string_view script) { (void)shell->execute(std::string(script)); });
        check(growth < 4, "a single indexed slice avoids a copy of the entire array");

        const auto positional_time = [&](size_t size) {
            std::vector<std::string> values(size, "other");
            values[size - 2] = "selected";
            const flags::ScopedPositionalParameters parameters(std::move(values));
            const std::string script = R"(result="${@: -2:1}")";
            check(
                shell->execute(script) == 0 && variables.get_variable_value("result") == "selected",
                "a positional slice selects only the requested argument");
            return test_support::fastest_run([&] { (void)shell->execute(script); });
        };
        const double baseline = positional_time(1024);
        check(positional_time(32768) < 4 * baseline,
              "a single positional slice avoids a copy of all arguments");
    }

    shell.reset();
    counts.report();
    return counts.failed == 0 ? 0 : 1;
}
