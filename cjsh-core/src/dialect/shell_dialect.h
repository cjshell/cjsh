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

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "dialect.h"  // IWYU pragma: export
#include "dialect_jobs.h"
#include "dialect_profile.h"   // IWYU pragma: export
#include "dialect_registry.h"  // IWYU pragma: export
#include "shell_option.h"      // IWYU pragma: export

struct DialectEmulation;

namespace config {

struct DialectOptionState {
    // The option snapshots also own flags that have no shared ShellOption.
    using LocalFlags = std::map<std::pair<ShellDialect, std::string>, bool>;
    LocalFlags local_flags;
    std::string_view emulation;
    std::shared_ptr<const ::DialectEmulation> sticky;
};

struct OptionSnapshot {
    std::array<bool, static_cast<size_t>(ShellOption::Count)> values{};
    std::array<bool, static_cast<size_t>(ShellOption::Count)> explicit_flags{};
    DialectOptionState emulation_options;
    std::optional<bool> extglob_override;
    bool extglob = false;
    bool history_expansion = false;
};

// Definitions from one sticky switch or scope share the dialect and script options.
struct StickyDialectContext {
    ShellDialect dialect = default_dialect;
    std::vector<std::pair<::ShellOption, bool>> option_overrides;
    std::optional<bool> extglob_override;
    DialectOptionState emulation_options;
    // Earlier selections in a scope share this flag until the scope returns.
    std::shared_ptr<const bool> keep_options;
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

// Call once after the interpreter imports the initial environment.
void initialize_dialect_bindings();
void set_shell_dialect(ShellDialect dialect, bool sticky = false);
void set_posix_mode(bool enabled);
constexpr std::optional<ShellDialect> parse_shell_dialect(std::string_view name) {
    for (const auto& profile : dialects) {
        if (name == profile.name || (profile.alias && name == profile.alias)) {
            return profile.id;
        }
    }
    return std::nullopt;
}

inline constexpr auto posix_selector = parse_shell_dialect("posix");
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

size_t dialect_scope_depth();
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

inline const DialectProfile& active_profile() {
    return dialect_profile(shell_dialect());
}

constexpr const DialectPolicy& dialect_policy(ShellDialect dialect = shell_dialect()) {
    return dialect_profile(dialect).policy;
}

inline bool supports(DialectFeature feature) {
    return feature == DialectFeature::Shared ||
           dialect_profile(shell_dialect()).features[static_cast<size_t>(feature)];
}

inline bool uses_job_slots() {
    const auto* jobs = active_profile().jobs;
    return jobs && jobs->use_slots;
}

bool uses_one_based_arrays();

constexpr bool uses_posix_grammar(ShellDialect dialect) {
    return dialect_profile(dialect).grammar.posix;
}
inline bool is_session_posix_mode() {
    return uses_posix_grammar(session_dialect());
}
constexpr bool supplies_pipestatus(ShellDialect dialect) {
    return dialect_policy(dialect).variables.supplies_pipestatus;
}
inline bool is_posix_mode() {
    return uses_posix_grammar(shell_dialect());
}

inline bool is_numeric_positional(std::string_view name) {
    return !name.empty() && name.front() >= '0' && name.front() <= '9' &&
           dialect_policy().variables.positional_parameters &&
           name.find_first_not_of("0123456789") == std::string_view::npos;
}

inline bool is_terminal_dimension(std::string_view name) {
    return (name == "LINES" || name == "COLUMNS") && dialect_policy().variables.terminal_parameters;
}
inline bool is_identity_parameter(std::string_view name) {
    return (name == "UID" || name == "EUID" || name == "GID" || name == "EGID") &&
           dialect_policy().variables.group_parameters;
}

inline bool is_readonly_dialect_variable(std::string_view name) {
    const auto& profile = active_profile();
    return ((name == "UID" || name == "EUID") && profile.policy.variables.extended_dynamic_vars) ||
           (name == "PPID" && profile.policy.variables.readonly_ppid) ||
           (profile.readonly_parameter && profile.readonly_parameter(name));
}

}  // namespace config

#endif
