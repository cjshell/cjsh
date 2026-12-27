/*
  shell_dialect.cpp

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

#include "shell_dialect.h"

#include <array>
#include <atomic>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>

#include "interpreter.h"
#include "pipeline_status_utils.h"
#include "shell.h"
#include "shell_env.h"

namespace config {
namespace {
// The SIGTERM handler reads the active dialect.
static_assert(std::atomic<ShellDialect>::is_always_lock_free);
std::atomic<ShellDialect> current_dialect{ShellDialect::Cjsh};
std::atomic<ShellDialect> pre_posix_dialect{ShellDialect::Cjsh};
std::array<bool, 6> saved_native_settings{};
bool saved_extglob = false;
std::optional<std::string> saved_posixly_correct;
std::optional<std::string> saved_posixly_correct_variable;

std::array<bool*, 6> posix_settings() {
    return {&extglob_enabled,
            &script_extension_interpreter_enabled,
            &source_enabled,
            &show_title_line,
            &error_suggestions_enabled,
            &history_expansion_enabled};
}
}  // namespace

ShellDialect shell_dialect() {
    return current_dialect.load(std::memory_order_relaxed);
}
bool is_posix_mode() {
    return uses_posix_grammar(shell_dialect());
}

bool is_dash_mode() {
    return shell_dialect() == ShellDialect::Dash;
}

bool is_ksh_mode() {
    return shell_dialect() == ShellDialect::Ksh93;
}

bool is_zsh_mode() {
    return shell_dialect() == ShellDialect::Zsh;
}

int syntax_error_status(bool sourced_file) {
    if (is_zsh_mode()) {
        return sourced_file ? 126 : 1;
    }
    return is_ksh_mode() ? 3 : 2;
}

bool uses_bash_variables() {
    const auto dialect = shell_dialect();
    return dialect == ShellDialect::Cjsh || dialect == ShellDialect::Bash;
}

bool is_bash_mode() {
    return shell_dialect() == ShellDialect::Bash;
}

void set_posix_mode(bool enabled) {
    if (enabled) {
        set_shell_dialect(ShellDialect::Posix);
    } else if (shell_dialect() == ShellDialect::Posix) {
        const ShellDialect target = pre_posix_dialect.load(std::memory_order_relaxed);
        set_shell_dialect(target == ShellDialect::Posix ? ShellDialect::Cjsh : target);
    }
}

std::optional<ShellDialect> parse_shell_dialect(std::string_view name) {
    if (name == "cjsh") {
        return ShellDialect::Cjsh;
    }
    if (name == "posix" || name == "sh") {
        return ShellDialect::Posix;
    }
    if (name == "bash") {
        return ShellDialect::Bash;
    }
    if (name == "dash") {
        return ShellDialect::Dash;
    }
    if (name == "ksh93") {
        return ShellDialect::Ksh93;
    }
    if (name == "zsh") {
        return ShellDialect::Zsh;
    }
    return std::nullopt;
}

const char* shell_dialect_name() {
    switch (shell_dialect()) {
        case ShellDialect::Cjsh:
            return "cjsh";
        case ShellDialect::Posix:
            return "posix";
        case ShellDialect::Bash:
            return "bash";
        case ShellDialect::Dash:
            return "dash";
        case ShellDialect::Ksh93:
            return "ksh93";
        case ShellDialect::Zsh:
            return "zsh";
    }
    return "cjsh";
}

void set_shell_dialect(ShellDialect dialect) {
    if (dialect == shell_dialect()) {
        return;
    }
    if (dialect == ShellDialect::Posix) {
        pre_posix_dialect.store(shell_dialect(), std::memory_order_relaxed);
    }
    const auto settings = posix_settings();
    if (is_ksh_mode() || is_zsh_mode()) {
        extglob_enabled = saved_extglob;
    }
    if (is_posix_mode()) {
        for (size_t i = 0; i < settings.size(); ++i) {
            *settings[i] = saved_native_settings[i];
        }
        // Keep security, minimal-mode, and non-interactive invariants intact after leaving POSIX.
        if (config::secure_mode) {
            config::smart_cd_override = false;
            config::history_expansion_enabled = false;
            config::script_extension_interpreter_enabled = false;
        }
        if (config::minimal_mode) {
            config::source_enabled = false;
            config::smart_cd_override = false;
            config::show_title_line = false;
            config::history_expansion_enabled = false;
            config::error_suggestions_enabled = false;
        }
        if (!config::interactive_mode || !config::history_enabled) {
            config::history_expansion_enabled = false;
        }
    }
    if (shell_dialect() == ShellDialect::Posix) {
        // Startup imports POSIXLY_CORRECT into the shell's variable table. Keep
        // that table in sync when a running shell leaves the dialect, too.
        (void)cjsh_env::unset_shell_variable_value("POSIXLY_CORRECT");
        if (saved_posixly_correct_variable) {
            (void)cjsh_env::set_shell_variable_value("POSIXLY_CORRECT",
                                                     *saved_posixly_correct_variable);
        }
        if (saved_posixly_correct) {
            (void)cjsh_env::set_process_env("POSIXLY_CORRECT", saved_posixly_correct->c_str(), 1);
        } else {
            (void)unsetenv("POSIXLY_CORRECT");
        }
    }
    if (dialect == ShellDialect::Ksh93 || dialect == ShellDialect::Zsh) {
        saved_extglob = extglob_enabled;
        extglob_enabled = dialect == ShellDialect::Ksh93 ||
                          (shell && shell->get_shell_option(ShellOption::KshGlob));
    } else if (uses_posix_grammar(dialect)) {
        for (size_t i = 0; i < settings.size(); ++i) {
            saved_native_settings[i] = *settings[i];
            *settings[i] = false;
        }
    }
    if (dialect == ShellDialect::Posix) {
        const char* value = std::getenv("POSIXLY_CORRECT");
        saved_posixly_correct = value ? std::optional<std::string>(value) : std::nullopt;
        saved_posixly_correct_variable =
            cjsh_env::shell_variable_is_set("POSIXLY_CORRECT")
                ? std::optional<std::string>(cjsh_env::get_shell_variable_value("POSIXLY_CORRECT"))
                : std::nullopt;
        if (saved_posixly_correct) {
            (void)cjsh_env::set_process_env("POSIXLY_CORRECT", "1", 1);
        }
        (void)cjsh_env::set_shell_variable_value("POSIXLY_CORRECT", "1");
    }
    const bool array_changed = is_bash_mode() != (dialect == ShellDialect::Bash);
    if (supplies_pipestatus(shell_dialect()) && !supplies_pipestatus(dialect) && shell &&
        shell->get_interpreter()) {
        shell->get_interpreter()->get_variable_manager().set_pipeline_status_array({});
    }
    current_dialect.store(dialect, std::memory_order_relaxed);
    if (shell != nullptr) {
        shell->apply_abbreviations_to_line_editor();
    }
    if (array_changed && shell) {
        pipeline_status_utils::apply_execution_status_env(pipeline_status_utils::last_status(),
                                                          shell->executor.get());
    }
}

}  // namespace config
