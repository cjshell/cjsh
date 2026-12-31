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
#include "job_control.h"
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
// Save ordinary variables that a dialect temporarily replaces with a computed value.
struct MaskedVariable {
    const char* name;
    SavedBinding hidden;
    std::optional<bool> computed_export = std::nullopt;
};

struct BindingSnapshot {
    SavedBinding caller;
    SavedBinding hidden;
    std::optional<bool> computed_export = std::nullopt;
};

MaskedVariable posixly_correct{"POSIXLY_CORRECT", {}};
MaskedVariable shellopts{"SHELLOPTS", {}};
MaskedVariable bashopts{"BASHOPTS", {}};
MaskedVariable pipestatus{"PIPESTATUS", {}};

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
    std::optional<Shell::OptionSnapshot> previous_options;
    BindingSnapshot posix;
    BindingSnapshot set_options;
    BindingSnapshot shopt_options;
    BindingSnapshot pipeline;
    DialectSelection selection;
    std::shared_ptr<bool> keep_options;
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

void select_binding(MaskedVariable& variable, bool enabled, const char* value,
                    BindingSnapshot* snapshot, bool computed = false) {
    if (static_cast<bool>(variable.hidden) == enabled) {
        return;
    }
    auto state = std::make_shared<VariableManager::DialectBinding>();
    if (enabled) {
        if (value) {
            state->scalar = value;
        }
        if (variable.computed_export.value_or(VariableManager::global_exported(variable.name)) ||
            (value && shell && shell->get_shell_option(ShellOption::Allexport))) {
            state->exported = true;
            // The shell computes dynamic option strings after it selects the profile.
            state->process_value = value ? value : "";
        }
    } else {
        *state = *variable.hidden;
    }
    VariableManager::swap_dialect_binding(variable.name, *state);
    // A script can cross the same boundary several times in one block.
    if (snapshot && !snapshot->caller) {
        *snapshot = {state, variable.hidden, variable.computed_export};
    }
    if (!enabled && computed) {
        // Restore the export attribute when the shell computes the option list again.
        variable.computed_export = state->exported || state->process_value.has_value();
    }
    variable.hidden = enabled ? std::move(state) : nullptr;
}

void restore_binding(MaskedVariable& variable, BindingSnapshot& snapshot) {
    if (snapshot.caller) {
        VariableManager::swap_dialect_binding(variable.name, *snapshot.caller, true);
        variable.hidden = std::move(snapshot.hidden);
        variable.computed_export = snapshot.computed_export;
    }
}

void transition_variables(ShellDialect target, DialectFrame* frame) {
    // A scope always protects an ordinary PIPESTATUS. Session switches follow the
    // originating profile until the shell can expose the ordinary value again.
    if (pipestatus.hidden || (!supplies_pipestatus(shell_dialect()) &&
                              (frame || dialect_policy().variables.preserve_pipeline_binding))) {
        select_binding(pipestatus, supplies_pipestatus(target), nullptr,
                       frame ? &frame->pipeline : nullptr);
        if (pipestatus.hidden) {
            // A declaration such as export can set an ordinary value without a scalar write.
            pipestatus.hidden->from_executor = false;
        }
    }
    select_binding(posixly_correct, posix_selector == target, "1", frame ? &frame->posix : nullptr);
    if (shell && shell->get_interpreter()) {
        const bool computed = dialect_policy(target).variables.shell_option_variables;
        select_binding(shellopts, computed, nullptr, frame ? &frame->set_options : nullptr, true);
        select_binding(bashopts, computed, nullptr, frame ? &frame->shopt_options : nullptr, true);
    }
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
    } else if (posix_selector == shell_dialect()) {
        const ShellDialect target = pre_posix_dialect.load(std::memory_order_relaxed);
        set_shell_dialect(posix_selector == target ? default_dialect : target);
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

size_t dialect_scope_depth() {
    return dialect_stack().size();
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

VariableManager::DialectBinding* hidden_dialect_binding(std::string_view name) {
    for (const auto* variable : {&posixly_correct, &shellopts, &bashopts, &pipestatus}) {
        if (variable->hidden && variable->name == name) {
            return variable->hidden.get();
        }
    }
    return nullptr;
}

void initialize_dialect_bindings() {
    transition_variables(shell_dialect(), nullptr);
    shell->sync_exported_options();
}

void set_shell_dialect(ShellDialect dialect, bool sticky) {
    const bool scoped = !dialect_stack().empty();
    // Selecting the same dialect can start or end a set of sticky definitions.
    auto& selection = active_selection();
    if (scoped && selection.pending_options) {
        // A later failure can discard these options. Keep one flag per scope
        // so repeated switches do not retain obsolete definitions.
        auto& keep = dialect_stack().back().keep_options;
        if (!keep) {
            keep = std::make_shared<bool>(true);
        }
        selection.pending_options->keep_options = keep;
    }
    selection.capture_options();
    selection = sticky ? new_selection(dialect, true, true) : DialectSelection{};
    const ShellDialect previous = shell_dialect();
    // The initial selection must also apply defaults in a single-dialect build.
    const bool initial_posix = !shell && uses_posix_grammar(previous);
    if (dialect == previous && !initial_posix) {
        if (!scoped) {
            detail::session_dialect.store(dialect, std::memory_order_relaxed);
        }
        return;
    }
    if (posix_selector == dialect && posix_selector != previous) {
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
    JobManager::instance().select_waited_jobs(dialect);
    transition_variables(dialect, scoped ? &dialect_stack().back() : nullptr);
    detail::current_dialect.store(dialect, std::memory_order_relaxed);
    if (!scoped) {
        detail::session_dialect.store(dialect, std::memory_order_relaxed);
        if (shell != nullptr) {
            shell->apply_abbreviations_to_line_editor();
        }
    }
    if (shell) {
        shell->sync_exported_options();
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

    if (frame.previous_dialect != target) {
        JobManager::instance().select_waited_jobs(target);
    }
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
            const auto& context = stack.back().selection.context;
            const bool discard = context && context->keep_options && !*context->keep_options;
            shell->apply_scoped_dialect_options(target, discard ? nullptr : context);
        }
    }

    if (shell) {
        shell->sync_exported_options();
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
    } else if (stack.back().keep_options) {
        *stack.back().keep_options = false;
    }
    DialectFrame frame = std::move(stack.back());
    stack.pop_back();

    const ShellDialect leaving = shell_dialect();
    if (leaving != frame.previous_dialect) {
        JobManager::instance().select_waited_jobs(frame.previous_dialect);
    }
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
    restore_binding(posixly_correct, frame.posix);
    restore_binding(shellopts, frame.set_options);
    restore_binding(bashopts, frame.shopt_options);
    pre_posix_dialect.store(frame.previous_pre_posix, std::memory_order_relaxed);
    saved_native_settings = frame.previous_saved_native_settings;
    detail::current_dialect.store(frame.previous_dialect, std::memory_order_relaxed);
    if (shell) {
        shell->sync_exported_options();
    }
    if (frame.pipeline.caller) {
        restore_binding(pipestatus, frame.pipeline);
    } else {
        sync_pipestatus_for_transition(leaving, frame.previous_dialect);
    }
}

}  // namespace config
