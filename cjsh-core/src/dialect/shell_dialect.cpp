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
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "dialect_registry.h"
#include "interpreter.h"
#include "pipeline_status_utils.h"
#include "shell.h"
#include "shell_env.h"
#include "variable_manager.h"

namespace config {
namespace detail {
// The SIGTERM handler reads the active and session dialects.
static_assert(std::atomic<ShellDialect>::is_always_lock_free);
std::atomic<ShellDialect> current_dialect{default_dialect};
std::atomic<ShellDialect> session_dialect{default_dialect};
}  // namespace detail

namespace {
std::atomic<ShellDialect> pre_posix_dialect{default_dialect};
std::array<bool, 5> saved_native_settings{};

using SavedBinding = std::shared_ptr<VariableManager::DialectBinding>;
SavedBinding saved_posixly_correct;

struct DialectSelection {
    StickyDialectPtr context;
    std::shared_ptr<StickyDialectContext> pending_options;
    bool stamp_definitions = false;

    void capture_options() const {
        if (pending_options && shell) {
            shell->capture_scoped_dialect_options(*pending_options);
        }
    }
};

DialectSelection new_selection(ShellDialect dialect, bool stamp, bool capture) {
    auto context = std::make_shared<StickyDialectContext>();
    context->dialect = dialect;
    return {context, capture ? context : nullptr, stamp};
}

struct DialectFrame {
    ShellDialect previous_dialect = default_dialect;
    ShellDialect previous_pre_posix = default_dialect;
    std::array<bool, 5> previous_posix_settings{};
    std::array<bool, 5> previous_saved_native_settings{};
    SavedBinding previous_saved_posixly_correct;
    std::optional<Shell::OptionSnapshot> previous_options;
    SavedBinding previous_posixly_correct;
    std::optional<VariableManager::DialectBinding> saved_pipestatus;
    DialectSelection selection;
    bool is_session_restore = false;
};

std::vector<DialectFrame>& dialect_stack() {
    static std::vector<DialectFrame> stack;
    return stack;
}

std::array<bool*, 5> posix_settings() {
    return {&extglob_enabled, &source_enabled, &show_title_line, &error_suggestions_enabled,
            &history_expansion_enabled};
}

void enforce_mode_invariants() {
    if (config::secure_mode) {
        config::smart_cd_override = false;
        config::history_expansion_enabled = false;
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

void transition_variables(ShellDialect target, DialectFrame* frame) {
    if (frame && !supplies_pipestatus(frame->previous_dialect) && supplies_pipestatus(target) &&
        !frame->saved_pipestatus) {
        VariableManager::swap_dialect_binding("PIPESTATUS", frame->saved_pipestatus.emplace());
    }
    if (static_cast<bool>(saved_posixly_correct) == uses_posix_grammar(target)) {
        return;
    }
    auto state = std::make_shared<VariableManager::DialectBinding>();
    if (uses_posix_grammar(target)) {
        state->scalar = "1";
        if (std::getenv("POSIXLY_CORRECT") || cjsh_env::is_marked_exported("POSIXLY_CORRECT") ||
            (shell && shell->get_shell_option(ShellOption::Allexport))) {
            state->exported = true;
            state->process_value = "1";
        }
    } else if (saved_posixly_correct) {
        *state = *saved_posixly_correct;
    }
    VariableManager::swap_dialect_binding("POSIXLY_CORRECT", *state);
    // A script can cross the POSIX boundary several times inside one scope.
    if (frame && !frame->previous_posixly_correct) {
        frame->previous_posixly_correct = state;
        frame->previous_saved_posixly_correct = saved_posixly_correct;
    }
    saved_posixly_correct = uses_posix_grammar(target) ? std::move(state) : nullptr;
}

void sync_pipestatus_for_transition(ShellDialect previous, ShellDialect next) {
    if (!shell || !shell->get_interpreter()) {
        return;
    }
    auto& vm = shell->get_interpreter()->get_variable_manager();
    const auto& from = dialect_policy(previous);
    const auto& to = dialect_policy(next);
    if (from.variables.supplies_pipestatus && !to.variables.supplies_pipestatus &&
        vm.pipestatus_from_executor()) {
        vm.set_pipeline_status_array({});
    }
    if (to.variables.supplies_pipestatus &&
        (!from.variables.supplies_pipestatus ||
         from.variables.pipestatus_array != to.variables.pipestatus_array) &&
        vm.pipestatus_from_executor()) {
        pipeline_status_utils::apply_execution_status_env(pipeline_status_utils::last_status(),
                                                          shell->executor.get());
    }
}
DialectSelection& active_selection() {
    static DialectSelection session;
    auto& stack = dialect_stack();
    return stack.empty() ? session : stack.back().selection;
}

}  // namespace

bool uses_one_based_arrays() {
    return dialect_policy().variables.one_based_arrays &&
           (!shell || !shell->get_shell_option(ShellOption::KshArrays));
}

int syntax_error_status(bool sourced_file) {
    const auto& policy = dialect_policy();
    return sourced_file ? policy.errors.sourced_syntax_error_status
                        : policy.errors.syntax_error_status;
}

void set_posix_mode(bool enabled) {
    if (enabled) {
        if (posix_selector) {
            set_shell_dialect(*posix_selector);
        }
    } else if (is_posix_mode()) {
        const ShellDialect target = pre_posix_dialect.load(std::memory_order_relaxed);
        set_shell_dialect(uses_posix_grammar(target) ? default_dialect : target);
    }
}

ShellDialect dialect_for_invocation(std::string_view name) {
    for (const auto& profile : dialects) {
        if (name == profile.invocation()) {
            return profile.id;
        }
    }
    return default_dialect;
}

std::string dialect_names(DialectList format) {
    std::string result;
    const bool alternatives = format == DialectList::Suggestion || format == DialectList::Summary;
    size_t count = 0;
    const auto append = [&](const char* name, bool last) {
        if (last && alternatives && count) {
            result += count == 1 ? " or " : ", or ";
        } else if (count) {
            result += format == DialectList::Usage ? "|" : ", ";
        }
        result += name;
        ++count;
    };
    for (const auto& profile : dialects) {
        const bool last = profile.id == dialects.back().id;
        const bool group = format == DialectList::Summary;
        append(profile.name, last && (!profile.alias || group));
        if (profile.alias) {
            if (group) {
                result += " (";
                result += profile.alias;
                result += ')';
            } else {
                append(profile.alias, last);
            }
        }
    }
    return result;
}

const char* shell_dialect_name(ShellDialect dialect) {
    return dialect_profile(dialect).name;
}

const char* shell_dialect_name() {
    return shell_dialect_name(shell_dialect());
}

bool in_scoped_dialect() {
    const auto& stack = dialect_stack();
    return !stack.empty() && !stack.back().is_session_restore;
}

StickyDialectPtr active_sticky_dialect() {
    return active_selection().context;
}

StickyDialectPtr sticky_dialect_for_definitions() {
    const auto& selection = active_selection();
    return selection.stamp_definitions ? selection.context : nullptr;
}

void set_shell_dialect(ShellDialect dialect, bool sticky) {
    const bool scoped = !dialect_stack().empty();
    // Selecting the same dialect can start or end a set of sticky definitions.
    auto& selection = active_selection();
    selection.capture_options();
    selection = sticky ? new_selection(dialect, true, true) : DialectSelection{};
    const ShellDialect previous = shell_dialect();
    // The initial selection must also apply defaults in a single-dialect build.
    const bool initial_posix = uses_posix_grammar(previous) && !saved_posixly_correct;
    if (dialect == previous && !initial_posix) {
        if (!scoped) {
            detail::session_dialect.store(dialect, std::memory_order_relaxed);
        }
        return;
    }
    if (uses_posix_grammar(dialect) && !uses_posix_grammar(previous)) {
        pre_posix_dialect.store(previous, std::memory_order_relaxed);
    }
    const auto settings = posix_settings();
    if (is_posix_mode() && !initial_posix) {
        for (size_t i = 0; i < settings.size(); ++i) {
            *settings[i] = saved_native_settings[i];
        }
        // Keep security, minimal-mode, and non-interactive invariants intact after leaving POSIX.
        enforce_mode_invariants();
    }
    if (uses_posix_grammar(dialect)) {
        for (size_t i = 0; i < settings.size(); ++i) {
            saved_native_settings[i] = *settings[i];
            *settings[i] = false;
        }
    } else {
        const auto& target = dialect_profile(dialect);
        const auto glob_option = target.policy.expansion.extended_glob_option;
        extglob_enabled = shell ? shell->dialect_option(glob_option, dialect)
                                : target.option_default(glob_option);
    }
    transition_variables(dialect, scoped ? &dialect_stack().back() : nullptr);
    detail::current_dialect.store(dialect, std::memory_order_relaxed);
    if (!scoped) {
        detail::session_dialect.store(dialect, std::memory_order_relaxed);
        if (shell != nullptr) {
            shell->apply_abbreviations_to_line_editor();
        }
    }
    sync_pipestatus_for_transition(previous, dialect);
}

namespace {
void push_scoped_frame(ShellDialect target, DialectSelection selection, bool restore_session) {
    DialectFrame frame;
    frame.previous_dialect = shell_dialect();
    frame.previous_pre_posix = pre_posix_dialect.load(std::memory_order_relaxed);
    const auto settings = posix_settings();
    for (size_t i = 0; i < settings.size(); ++i) {
        frame.previous_posix_settings[i] = *settings[i];
    }
    frame.previous_saved_native_settings = saved_native_settings;
    if (shell != nullptr) {
        frame.previous_options = shell->capture_option_snapshot();
    }
    frame.selection = std::move(selection);
    frame.is_session_restore = restore_session;

    transition_variables(target, &frame);

    auto& stack = dialect_stack();
    stack.push_back(std::move(frame));
    const ShellDialect previous = stack.back().previous_dialect;

    detail::current_dialect.store(target, std::memory_order_relaxed);
    if (restore_session) {
        // Restore the bottom frame's saved outer-session settings and options.
        const auto& base = stack.front();
        for (size_t i = 0; i < settings.size(); ++i) {
            *settings[i] = base.previous_posix_settings[i];
        }
        enforce_mode_invariants();
        if (shell != nullptr && base.previous_options.has_value()) {
            shell->restore_option_snapshot(*base.previous_options);
        }
    } else {
        if (uses_posix_grammar(target)) {
            for (bool* setting : settings) {
                *setting = false;
            }
        } else if (uses_posix_grammar(previous)) {
            const auto& base = stack.front();
            for (size_t i = 0; i < settings.size(); ++i) {
                *settings[i] = base.previous_posix_settings[i];
            }
            enforce_mode_invariants();
        }
        if (shell != nullptr) {
            shell->apply_scoped_dialect_options(target, stack.back().selection.context);
        }
    }

    sync_pipestatus_for_transition(previous, target);
}
}  // namespace

ScopedDialect::ScopedDialect(ShellDialect target, bool stamp_definitions,
                             bool capture_option_overrides)
    : active_(true) {
    auto selection = new_selection(target, stamp_definitions, capture_option_overrides);
    context_ = selection.context;
    push_scoped_frame(target, std::move(selection), false);
}

ScopedDialect::ScopedDialect(StickyDialectPtr sticky, bool stamp_definitions)
    : context_(std::move(sticky)) {
    if (!context_) {
        return;
    }
    // Intra-script helper calls inside the same sticky context inherit live state.
    if (shell_dialect() == context_->dialect && active_sticky_dialect() == context_) {
        return;
    }
    active_ = true;
    push_scoped_frame(context_->dialect, {context_, nullptr, stamp_definitions}, false);
}

ScopedDialect::ScopedDialect(SessionTag) {
    if (!in_scoped_dialect()) {
        return;
    }
    active_ = true;
    push_scoped_frame(session_dialect(), {}, true);
}

void ScopedDialect::discard_captured_options() {
    discard_options_ = true;
}

StickyDialectPtr ScopedDialect::sticky_context() const {
    return context_;
}

ScopedDialect::~ScopedDialect() {
    if (!active_) {
        return;
    }
    auto& stack = dialect_stack();
    if (stack.empty()) {
        return;
    }
    if (!discard_options_) {
        stack.back().selection.capture_options();
    }
    DialectFrame frame = std::move(stack.back());
    stack.pop_back();

    const ShellDialect leaving = shell_dialect();
    const auto settings = posix_settings();
    for (size_t i = 0; i < settings.size(); ++i) {
        *settings[i] = frame.previous_posix_settings[i];
    }
    if (shell != nullptr && frame.previous_options.has_value()) {
        shell->restore_option_snapshot(*frame.previous_options);
    }
    if (!uses_posix_grammar(frame.previous_dialect)) {
        enforce_mode_invariants();
    }
    if (frame.previous_posixly_correct) {
        VariableManager::swap_dialect_binding("POSIXLY_CORRECT", *frame.previous_posixly_correct,
                                              true);
        saved_posixly_correct = std::move(frame.previous_saved_posixly_correct);
    }
    pre_posix_dialect.store(frame.previous_pre_posix, std::memory_order_relaxed);
    saved_native_settings = frame.previous_saved_native_settings;
    detail::current_dialect.store(frame.previous_dialect, std::memory_order_relaxed);
    if (frame.saved_pipestatus) {
        VariableManager::swap_dialect_binding("PIPESTATUS", *frame.saved_pipestatus, true);
    } else {
        sync_pipestatus_for_transition(leaving, frame.previous_dialect);
    }
}

}  // namespace config
