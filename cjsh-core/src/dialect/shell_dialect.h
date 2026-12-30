/*
  shell_dialect.h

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

#ifndef CJSH_CORE_SRC_DIALECT_SHELL_DIALECT_H
#define CJSH_CORE_SRC_DIALECT_SHELL_DIALECT_H

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "dialect.h"           // IWYU pragma: export
#include "dialect_profile.h"   // IWYU pragma: export
#include "dialect_registry.h"  // IWYU pragma: export
#include "shell_option.h"      // IWYU pragma: export

struct ZshEmulation;

namespace config {

struct ZshOptionState {
    std::string_view emulation = "zsh";
    std::shared_ptr<const ::ZshEmulation> sticky;
};

// Definitions from one sticky switch or scope share the dialect and script options.
struct StickyDialectContext {
    ShellDialect dialect = ShellDialect::Cjsh;
    std::vector<std::pair<::ShellOption, bool>> option_overrides;
    std::optional<bool> extglob_override;
    ZshOptionState zsh_options;
};

using StickyDialectPtr = std::shared_ptr<const StickyDialectContext>;

namespace detail {
extern std::atomic<ShellDialect> current_dialect;
extern std::atomic<ShellDialect> session_dialect;
}  // namespace detail

inline ShellDialect shell_dialect() {
    return detail::current_dialect.load(std::memory_order_relaxed);
}

inline ShellDialect session_dialect() {
    return detail::session_dialect.load(std::memory_order_relaxed);
}

void set_shell_dialect(ShellDialect dialect, bool sticky = false);
void set_posix_mode(bool enabled);
std::optional<ShellDialect> parse_shell_dialect(std::string_view name);
ShellDialect dialect_for_invocation(std::string_view name);
enum class DialectList : std::uint8_t {
    Names,
    Usage,
    Suggestion,
    Summary
};
std::string dialect_names(DialectList format = DialectList::Names);
const char* shell_dialect_name(ShellDialect dialect);
const char* shell_dialect_name();
int syntax_error_status(bool sourced_file = false);

bool in_scoped_dialect();
StickyDialectPtr active_sticky_dialect();
StickyDialectPtr sticky_dialect_for_definitions();

// RAII boundary that pushes a temporary dialect, isolates script-behavior
// options, stamps deferred definitions when requested, and restores outer state
// on exit.
class ScopedDialect {
   public:
    explicit ScopedDialect(ShellDialect target, bool stamp_definitions = true,
                           bool capture_option_overrides = false);
    explicit ScopedDialect(StickyDialectPtr sticky, bool stamp_definitions = true);
    ~ScopedDialect();

    ScopedDialect(const ScopedDialect&) = delete;
    ScopedDialect& operator=(const ScopedDialect&) = delete;
    ScopedDialect(ScopedDialect&&) = delete;
    ScopedDialect& operator=(ScopedDialect&&) = delete;

    // Temporarily restore the outer session dialect and options (for unstamped
    // session hooks invoked while inside a scoped dialect).
    struct SessionTag {};
    static constexpr SessionTag kSession{};
    explicit ScopedDialect(SessionTag);

    // Discard captured init-time option overrides (for example, after a failed
    // scoped eval or source).
    void discard_captured_options();
    StickyDialectPtr sticky_context() const;

   private:
    bool active_ = false;
    bool discard_options_ = false;
    StickyDialectPtr context_;
};

constexpr const DialectPolicy& dialect_policy(ShellDialect dialect = shell_dialect()) {
    return dialect_profile(dialect).policy;
}

inline bool supports(DialectFeature feature) {
    return feature == DialectFeature::Shared ||
           dialect_profile(shell_dialect()).features[static_cast<size_t>(feature)];
}

bool uses_one_based_arrays();

constexpr bool uses_posix_grammar(ShellDialect dialect) {
    return dialect_policy(dialect).posix_grammar;
}
inline bool is_session_posix_mode() {
    return uses_posix_grammar(session_dialect());
}
constexpr bool supplies_pipestatus(ShellDialect dialect) {
    return dialect_policy(dialect).supplies_pipestatus;
}
constexpr bool rejects_local_option(ShellDialect dialect, std::string_view operand) {
    return uses_posix_grammar(dialect) && !operand.empty() &&
           (operand.front() == '-' || operand.front() == '+');
}
inline bool is_posix_mode() {
    return uses_posix_grammar(shell_dialect());
}

constexpr bool is_native_mode(ShellDialect dialect = shell_dialect()) {
    return dialect_policy(dialect).runtime == DialectRuntime::Native;
}

constexpr bool is_zsh_mode(ShellDialect dialect = shell_dialect()) {
    return dialect_policy(dialect).runtime == DialectRuntime::Zsh;
}

constexpr bool is_bash_mode(ShellDialect dialect = shell_dialect()) {
    return dialect_policy(dialect).runtime == DialectRuntime::Bash;
}

inline bool uses_bash_variables() {
    return dialect_policy().bash_dynamic_vars;
}

inline bool is_zsh_positional(std::string_view name) {
    return !name.empty() && name.front() >= '0' && name.front() <= '9' &&
           dialect_policy().zsh_dynamic_vars &&
           name.find_first_not_of("0123456789") == std::string_view::npos;
}

inline bool is_zsh_trace_array(std::string_view name) {
    return name == "funcstack" || name == "functrace" || name == "funcfiletrace" ||
           name == "funcsourcetrace";
}

inline bool is_zsh_dimension(std::string_view name) {
    return (name == "LINES" || name == "COLUMNS") && is_zsh_mode();
}
inline bool is_zsh_id(std::string_view name) {
    return (name == "UID" || name == "EUID" || name == "GID" || name == "EGID") && is_zsh_mode();
}

bool is_readonly_zsh_module_parameter(std::string_view name);

inline bool is_readonly_dialect_variable(std::string_view name) {
    const auto& policy = dialect_policy();
    return ((name == "UID" || name == "EUID") && policy.extended_dynamic_vars) ||
           (policy.zsh_dynamic_vars &&
            (name == "GID" || name == "EGID" || name == "ZSH_SUBSHELL" || name == "status" ||
             name == "ARGC" || name == "HISTCMD" || name == "zsh_eval_context" ||
             name == "ZSH_EVAL_CONTEXT" || is_readonly_zsh_module_parameter(name))) ||
           ((name == "SHELLOPTS" || name == "BASHOPTS" || name == "BASH_VERSINFO") &&
            policy.bash_dynamic_vars) ||
           (name == "PPID" && is_bash_mode());
}

}  // namespace config

#endif
