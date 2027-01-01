/*
  dialect_profile.h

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

#ifndef CJSH_CORE_SRC_DIALECT_DIALECT_PROFILE_H
#define CJSH_CORE_SRC_DIALECT_DIALECT_PROFILE_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <iosfwd>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "dialect.h"
#include "dialect_policy.h"  // IWYU pragma: export
#include "function_export.h"
#include "grammar_rules.h"
#include "shell_option.h"

class BuiltinTable;
struct DialectOptions;
struct DialectPrefixes;
struct DialectJobs;
struct DialectExpansion;
struct DialectArrayWriter;
class DialectEditor;
class DialectHistory;
class DialectModules;
class DialectRedirections;
struct Command;
struct ic_completion_env_s;
struct ErrorInfo;
class PatternMatcher;
class ShellScriptInterpreter;
class Shell;
class VariableManager;

namespace syntax {
class SyntaxError;
struct Command;
struct WordPart;
}  // namespace syntax

namespace config {

struct CharacterWidth {
    size_t length;
    bool printable;
};

struct ParameterTie {
    const char* scalar;
    const char* array;
};

struct SubscriptRange {
    // Both bounds use zero-based offsets. The range includes the last offset.
    std::pair<long long, long long> bounds;
    long long raw_start = 0;
    bool present = true;
};

using SubscriptHandler = SubscriptRange(ShellScriptInterpreter&, const PatternMatcher&,
                                        std::string_view expression, long long size,
                                        std::string_view target,
                                        std::optional<std::string_view> scalar);

enum class SearchKind : std::uint8_t {
    Executable,
    Source
};

struct DialectSearch {
    // An empty optional skips the component. An empty directory means the current directory.
    std::optional<std::string_view> (*directory)(std::string_view, SearchKind) = nullptr;
    bool (*prefer_external)(const std::string&, std::optional<std::string_view>) = nullptr;
    // The parent sees literal pipeline names before any child expands its words.
    int (*prepare_pipeline_name)(const std::string&) = nullptr;
    // A module can attach a tree action after expansion and before dispatch.
    void (*prepare_command)(Command&) = nullptr;
    bool reset_prefix_hash = false;
    // Preserve an empty component or a trailing slash in the path passed to exec.
    std::string (*candidate)(std::string_view directory, const std::string& name) = nullptr;
};

struct DialectParameters {
    using Predicate = bool (*)(std::string_view);
    using Lookup = bool (*)(const VariableManager&, std::string_view);

    Predicate dynamic;
    Lookup has_scalar;
    std::string (*read_scalar)(const VariableManager&, std::string_view);
    Lookup has_array;
    std::vector<std::string> (*read_array)(const VariableManager&, std::string_view);
    Predicate assignable = nullptr;
    Predicate requires_elements = nullptr;
    Predicate omit_declaration = nullptr;
    const char* command = nullptr;
    const char* writable_subshell = nullptr;
    std::initializer_list<const char*> listed;
    const DialectArrayWriter* (*array_writer)(std::string_view) = nullptr;
    bool uppercase_only = false;
};

extern const DialectParameters shell_parameters;
bool readonly_shell_parameter(std::string_view name);

struct RegexRules {
    const char* capture_array = nullptr;
    void (*store_match)(VariableManager&, const std::vector<std::string>&, const std::string&,
                        size_t, size_t) = nullptr;
    ShellOption case_option = ShellOption::Nocasematch;
    bool expand_tilde = true;
    bool literal_quotes = true;
    bool report_errors = false;
    int error_status = 2;
};

struct DialectDiagnostics {
    // Return false to use the shared header for this error.
    bool (*header)(std::ostream&, const ErrorInfo&, std::string_view, size_t) = nullptr;
    // The source and byte offset identify the error. The formatter can adjust the line number.
    std::string (*syntax)(const syntax::SyntaxError&, std::string_view, size_t, size_t&) = nullptr;
    std::string (*arithmetic)(std::string_view, std::string_view) = nullptr;
    std::string (*redirection)(std::string_view, bool, int) = nullptr;
    // The descriptor is negative unless the shell failed to move an open script.
    int (*script_open)(std::string_view path, int error, int descriptor, bool sourced) = nullptr;
    // An empty optional means the child used its own PATH. An empty PATH selects the current
    // directory.
    int (*command_failure)(const std::string& name, int error, bool replace,
                           std::optional<std::string_view> search_path) = nullptr;
    // Select the source offset for a diagnostic without moving nested substitutions.
    size_t (*command_offset)(const syntax::Command&, std::string_view) = nullptr;
    size_t (*ignored_newlines)(std::string_view) = nullptr;

    size_t lines(std::string_view text, size_t physical) const {
        if (physical && ignored_newlines) {
            const auto ignored = ignored_newlines(text);
            return ignored < physical ? physical - ignored : 0;
        }
        return physical;
    }
};

struct DialectHooks {
    const char* array_suffix = nullptr;
    const char* exit = nullptr;
    const char* add_history = nullptr;
    bool preexec_command_forms = false;
};

// The interpreter expands the pattern once, even if a dialect examines several fields.
struct PositionalPattern {
    const syntax::WordPart& parameter;
    const PatternMatcher& matcher;
    const std::string& pattern;
    bool quoted;
    bool prefix;
    bool longest;
    // An empty optional indicates a failed match. An empty string means a complete match.
    std::function<std::optional<std::string>(const std::string&)> trim;
};

struct DialectProfile {
    ShellDialect id;
    const char* name;
    const char* label;
    const char* description;
    const char* alias = nullptr;
    std::optional<std::string> (*prompt_callback)(const std::string&) = nullptr;
    std::string (*quote_value)(const std::string&) = nullptr;
    std::string (*decode_prompt)(std::string, bool) = nullptr;
    void (*complete_word)(ic_completion_env_s*, const std::string&) = nullptr;
    FunctionExport (*encode_function)(const std::string&,
                                      const std::string&) = encode_shell_function;
    const BuiltinTable* builtins = nullptr;
    // If present, --help prints the usage with status 2 wherever a builtin reads an option.
    // The result lists the options that can come first. A ':' marks a required value, and a ';'
    // marks an optional value. A leading '+' permits options that start with '+'.
    // An empty optional means that the builtin does not accept --help.
    std::optional<std::string_view> (*help_options)(std::string_view name) = nullptr;
    // If present, OPTIND assignments reposition the cursor for the current argument list.
    size_t (*parse_optind)(std::string_view, bool restoring) = nullptr;
    const DialectOptions* options = nullptr;
    const DialectPrefixes* prefixes = nullptr;
    std::unique_ptr<DialectEditor> (*editor)() = nullptr;
    std::unique_ptr<DialectHistory> (*history)() = nullptr;
    std::unique_ptr<DialectModules> (*modules)() = nullptr;
    const DialectParameters* parameters = nullptr;
    SubscriptHandler* subscript = nullptr;
    bool (*readonly_parameter)(std::string_view) = nullptr;
    const char* (*default_parameter)(std::string_view) = nullptr;
    ParameterTie (*parameter_tie)(std::string_view) = nullptr;
    std::string_view (*prompt_peer)(std::string_view) = nullptr;
    int (*validate_environment)() = nullptr;
    void (*initialize_environment)(const char* user) = nullptr;
    // Only interactive shells with matching process identities can use ENV.
    std::string (*expand_env_path)(const std::string&) = nullptr;
    std::unique_ptr<DialectRedirections> (*redirections)(const Command&) = nullptr;
    const DialectJobs* jobs = nullptr;
    const DialectSearch* search = nullptr;
    // If present, this handler reads the operands of source and dot, and runs the file.
    int (*source)(const std::vector<std::string>& args) = nullptr;
    // If present, this handler reads the answer of select into REPLY and returns its number.
    // An empty optional ends the loop.
    std::optional<long> (*select_answer)(Shell* shell) = nullptr;
    void (*trim_positional)(std::vector<std::string>&, const PositionalPattern&) = nullptr;
    const DialectExpansion* expansion = nullptr;
    CharacterWidth (*character_width)(std::string_view) = nullptr;
    DialectDiagnostics diagnostics{};
    RegexRules regex{};
    DialectHooks hooks{};
    DialectPolicy policy{};
    syntax::GrammarRules grammar{id};
    std::array<bool, static_cast<size_t>(DialectFeature::Count)> features{};
    std::array<bool, static_cast<size_t>(ShellOption::Count)> option_defaults{};

    std::array<bool, static_cast<size_t>(ShellOption::Count)> fixed_options{};

    constexpr DialectProfile(ShellDialect dialect, const char* selector, const char* display_name,
                             const char* summary, const char* alternate = nullptr)
        : id(dialect), name(selector), label(display_name), description(summary), alias(alternate) {
        enable({ShellOption::Globskipdots, ShellOption::Hashall, ShellOption::Globasciiranges,
                ShellOption::Sourcepath});
    }

    constexpr const char* invocation() const {
        return alias ? alias : name;
    }

    // Shared dynamic names start with an uppercase letter. Modules can add other names.
    constexpr bool may_be_dynamic(std::string_view name) const {
        return (parameters && !parameters->uppercase_only) ||
               (!name.empty() && name.front() >= 'A' && name.front() <= 'Z');
    }

    constexpr bool option_default(ShellOption option) const {
        return option_defaults[static_cast<size_t>(option)];
    }

    constexpr void enable(std::initializer_list<DialectFeature> groups) {
        for (const auto group : groups) {
            features[static_cast<size_t>(group)] = true;
        }
    }

    constexpr void enable(std::initializer_list<ShellOption> options) {
        for (const auto option : options) {
            option_defaults[static_cast<size_t>(option)] = true;
        }
    }

    // A fixed option keeps its profile default across session switches.
    constexpr void fix_options(std::initializer_list<ShellOption> options) {
        for (const auto option : options) {
            fixed_options[static_cast<size_t>(option)] = true;
        }
    }

    constexpr void use_posix_grammar() {
        grammar.posix = true;
        enable({ShellOption::InteractiveComments});
        fix_options({ShellOption::Globskipdots, ShellOption::Globstar, ShellOption::BraceExpand,
                     ShellOption::Autocd, ShellOption::Errtrace, ShellOption::Nullglob,
                     ShellOption::Failglob, ShellOption::Dotglob, ShellOption::Nocaseglob,
                     ShellOption::Nocasematch, ShellOption::PatsubReplacement,
                     ShellOption::Lastpipe, ShellOption::Extdebug});
        policy.execution.posix_job_notices = true;
        policy.execution.posix_signal_defaults = true;
    }

    constexpr void enable_shell_parameters() {
        parameters = &shell_parameters;
        readonly_parameter = readonly_shell_parameter;
        regex.capture_array = "BASH_REMATCH";
        policy.variables.shell_option_variables = true;
        policy.expansion.parameter_transforms = true;
        policy.expansion.globignore = true;
        policy.variables.readonly_pipestatus = true;
    }

    constexpr void enable_extensions() {
        policy.execution.allexport_functions = true;
        policy.variables.extended_assignments = true;
        policy.expansion.brace_expansion = true;
        policy.variables.extended_dynamic_vars = true;
        policy.variables.namerefs = true;
        grammar.enable_extensions();
        grammar.extended_glob = true;
        grammar.time_keyword = true;
        grammar.named_descriptor = true;
        grammar.quotes_in_double_quoted_parameter = true;
        grammar.bracket_arithmetic = true;
        grammar.control_escape_takes_quote = false;
    }
};

}  // namespace config

#endif  // CJSH_CORE_SRC_DIALECT_DIALECT_PROFILE_H
