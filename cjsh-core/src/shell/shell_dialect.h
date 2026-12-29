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

#ifndef CJSH_CORE_SRC_SHELL_SHELL_DIALECT_H
#define CJSH_CORE_SRC_SHELL_SHELL_DIALECT_H

#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

enum class ShellOption : std::uint8_t;
struct ZshEmulation;

namespace config {

enum class ShellDialect : std::uint8_t {
    Cjsh,
    Posix,
    Bash,
    Zsh
};

struct ZshOptionState {
    std::string_view emulation = "zsh";
    std::shared_ptr<const ::ZshEmulation> sticky;
};

// Captures the target dialect and init-time explicit script-option overrides for
// functions, traps, bindings, completions, and prompt variables created in one
// scoped dialect evaluation.
struct StickyDialectContext {
    ShellDialect dialect = ShellDialect::Cjsh;
    std::vector<std::pair<::ShellOption, bool>> option_overrides;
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

void set_shell_dialect(ShellDialect dialect);
void set_posix_mode(bool enabled);
std::optional<ShellDialect> parse_shell_dialect(std::string_view name);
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
    bool capture_overrides_ = false;
    ShellDialect target_dialect_ = ShellDialect::Cjsh;
    std::shared_ptr<StickyDialectContext> mutable_context_;
    StickyDialectPtr context_;
};

// Options can override dialect defaults inside a scoped evaluation.
struct DialectPolicy {
    bool posix_grammar;
    bool extended_assignments;
    bool assignment_failure_aborts_list;
    bool brace_expansion;
    bool one_based_arrays;
    bool default_word_split;
    bool nomatch_errors;
    bool zsh_globbing;
    bool supplies_pipestatus;
    bool pipestatus_array;
    bool extended_dynamic_vars;
    bool bash_dynamic_vars;
    bool zsh_dynamic_vars;
    bool dynamic_random;
    bool dynamic_comp_wordbreaks;
    bool namerefs;
    bool reports_bad_subscripts;
    bool posix_job_notices;
    bool home_from_passwd;
};

constexpr DialectPolicy dialect_policy(ShellDialect dialect = shell_dialect()) {
    const bool posix = dialect == ShellDialect::Posix;
    const bool bash = dialect == ShellDialect::Bash;
    const bool zsh = dialect == ShellDialect::Zsh;
    DialectPolicy policy{};
    policy.posix_grammar = posix;
    policy.extended_assignments = !posix;
    policy.assignment_failure_aborts_list = bash;
    policy.brace_expansion = !posix;
    policy.one_based_arrays = zsh;
    policy.default_word_split = !zsh;
    policy.nomatch_errors = zsh;
    policy.zsh_globbing = zsh;
    policy.supplies_pipestatus = !zsh;
    policy.pipestatus_array = bash;
    policy.extended_dynamic_vars = !posix;
    policy.bash_dynamic_vars = dialect == ShellDialect::Cjsh || bash;
    policy.zsh_dynamic_vars = zsh;
    policy.dynamic_random = bash || zsh;
    policy.dynamic_comp_wordbreaks = bash;
    policy.namerefs = !posix;
    policy.reports_bad_subscripts = dialect == ShellDialect::Cjsh || bash;
    policy.posix_job_notices = posix || bash;
    policy.home_from_passwd = dialect == ShellDialect::Cjsh || zsh;
    return policy;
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

inline bool is_zsh_mode() {
    return shell_dialect() == ShellDialect::Zsh;
}

inline bool is_bash_mode() {
    return shell_dialect() == ShellDialect::Bash;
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

inline bool is_readonly_dialect_variable(std::string_view name) {
    const auto policy = dialect_policy();
    return ((name == "UID" || name == "EUID") && policy.extended_dynamic_vars) ||
           (policy.zsh_dynamic_vars &&
            (name == "GID" || name == "EGID" || name == "ZSH_SUBSHELL" || name == "status" ||
             name == "ARGC" || is_zsh_trace_array(name) || name == "zsh_eval_context" ||
             name == "ZSH_EVAL_CONTEXT")) ||
           ((name == "SHELLOPTS" || name == "BASHOPTS" || name == "BASH_VERSINFO") &&
            policy.bash_dynamic_vars) ||
           (name == "PPID" && is_bash_mode());
}

}  // namespace config

#endif
