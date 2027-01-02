/*
  zsh_dialect.h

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

#ifndef CJSH_CORE_SRC_DIALECT_MODULES_ZSH_ZSH_DIALECT_H
#define CJSH_CORE_SRC_DIALECT_MODULES_ZSH_ZSH_DIALECT_H

#include <cstddef>
#include <iosfwd>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "dialect.h"
#include "dialect_profile.h"
#include "dialect_syntax.h"
#include "shell_option.h"

class ShellScriptInterpreter;
int zsh_functions_command(ShellScriptInterpreter& interpreter,
                          const std::vector<std::string>& args);

class Built_ins;
int zsh_command(Built_ins& builtins, const std::vector<std::string>& args);
int zsh_loop_command(Built_ins& builtins, const std::vector<std::string>& args);
int zsh_read(Built_ins& builtins, const std::vector<std::string>& args);
int zsh_whence(Built_ins& builtins, const std::vector<std::string>& args);

namespace prompt {
std::string decode_zsh_prompt(std::string text, bool use_options);
}

namespace config {

bool append_zsh_message(std::ostream& out, const ErrorInfo& error, std::string_view source,
                        size_t line);
void store_zsh_match(VariableManager& variables, const std::vector<std::string>& captures,
                     const std::string& text, size_t begin, size_t end);
extern const BuiltinTable zsh_builtins;
extern const DialectOptions zsh_option_set;
extern const DialectPrefixes zsh_prefixes;
extern const DialectJobs zsh_jobs;
extern const DialectExpansion zsh_expansion;
extern const syntax::ParameterSyntax zsh_parameter_syntax;
extern const syntax::PatternSyntax zsh_pattern_syntax;
std::unique_ptr<DialectEditor> make_zsh_editor();
std::unique_ptr<DialectRedirections> make_zsh_redirections(const Command& command);
std::unique_ptr<DialectHistory> make_zsh_history();
std::unique_ptr<DialectModules> make_zsh_modules();
inline bool is_command_trace_array(std::string_view name) {
    return name == "funcstack" || name == "functrace" || name == "funcfiletrace" ||
           name == "funcsourcetrace";
}

extern const DialectParameters zsh_parameters;
SubscriptHandler zsh_subscript;
bool readonly_zsh_parameter(std::string_view name);
bool is_readonly_zsh_module_parameter(std::string_view name);
const char* zsh_default_parameter(std::string_view name);
ParameterTie zsh_parameter_tie(std::string_view name);
std::string_view prompt_peer(std::string_view name);
void initialize_zsh_environment(const char* user);
CharacterWidth zsh_character_width(std::string_view text);
int zsh_source(const std::vector<std::string>& args);
std::optional<long> zsh_select_answer(Shell* shell);
inline constexpr const char* zsh_functions_dir = "/usr/share/cjsh/functions";

constexpr DialectProfile zsh_profile(DialectProfile profile) {
    profile.enable_extensions();
    profile.grammar.quotes_in_double_quoted_parameter = false;
    profile.builtins = &zsh_builtins;
    profile.options = &zsh_option_set;
    profile.prefixes = &zsh_prefixes;
    profile.jobs = &zsh_jobs;
    profile.expansion = &zsh_expansion;
    profile.editor = make_zsh_editor;
    profile.redirections = make_zsh_redirections;
    profile.history = make_zsh_history;
    profile.hooks = {"_functions", "zshexit", "zshaddhistory", true};
    profile.modules = make_zsh_modules;
    profile.parameters = &zsh_parameters;
    profile.subscript = zsh_subscript;
    profile.readonly_parameter = readonly_zsh_parameter;
    profile.default_parameter = zsh_default_parameter;
    profile.parameter_tie = zsh_parameter_tie;
    profile.prompt_peer = prompt_peer;
    profile.initialize_environment = initialize_zsh_environment;
    profile.character_width = zsh_character_width;
    profile.source = zsh_source;
    profile.select_answer = zsh_select_answer;
    profile.decode_prompt = prompt::decode_zsh_prompt;
    profile.enable({DialectFeature::EmulationOptions, DialectFeature::CdableVars});
    auto& policy = profile.policy;
    policy.builtin.allow_empty_builtin = true;
    policy.builtin.arithmetic_exit = true;
    policy.builtin.arithmetic_shift = true;
    policy.builtin.compact_umask = true;
    policy.builtin.directory_stack_options = true;
    policy.builtin.echo_escapes = true;
    policy.builtin.extended_aliases = true;
    policy.builtin.extended_printf_formats = true;
    policy.builtin.fatal_option_errors = true;
    policy.builtin.literal_builtin_operand = true;
    policy.builtin.literal_eval_operands = true;
    policy.builtin.local_getopts = true;
    policy.builtin.login_exec = true;
    policy.builtin.loop_error_status_two = true;
    policy.builtin.multibyte_printf = true;
    policy.builtin.optional_posix_builtins = true;
    policy.builtin.strict_test_operands = true;
    policy.builtin.top_level_local = true;
    policy.builtin.unset_status_zero = true;
    policy.errors.source_error_context = true;
    policy.errors.sourced_syntax_error_status = 126;
    policy.errors.syntax_error_status = 1;
    policy.execution.allow_clobber_empty = true;
    policy.execution.argv0 = true;
    policy.execution.detach_async_input = true;
    policy.execution.evaluation_stack = true;
    policy.execution.explicit_path_errors = true;
    policy.execution.function_arg_zero = true;
    policy.execution.function_relative_lines = true;
    policy.execution.hash_paths = true;
    policy.execution.implicit_redirect_command = true;
    policy.execution.multiline_functions = true;
    policy.execution.parse_eval_as_unit = true;
    policy.execution.pipeline_words_first = true;
    policy.execution.posix_signal_defaults = true;
    policy.execution.quote_function_names = true;
    policy.execution.redirect_before_assignment = true;
    policy.execution.require_append_target = true;
    policy.execution.scoped_traps = true;
    policy.execution.stop_failed_expansion = true;
    policy.execution.stop_readonly_assignment = true;
    policy.execution.tail_exec_groups = true;
    policy.execution.trace_redirections = true;
    policy.execution.try_blocks = true;
    policy.execution.validate_descriptors = DescriptorValidation::All;
    policy.expansion.array_conditions = true;
    policy.expansion.default_word_split = false;
    policy.expansion.equals_expansion = true;
    policy.expansion.extended_brace_ranges = true;
    policy.expansion.extended_glob_option = ShellOption::KshGlob;
    policy.expansion.extended_patterns = true;
    policy.expansion.floating_arithmetic = true;
    policy.expansion.join_arrays_with_ifs = true;
    policy.expansion.late_braces = true;
    policy.expansion.implicit_condition_extglob = false;
    policy.expansion.nomatch_errors = true;
    policy.expansion.nul_ifs = true;
    policy.expansion.qualified_globs = true;
    policy.expansion.retain_empty_fields = true;
    policy.expansion.substitution_nul = SubstitutionNul::Retain;
    policy.startup.home_from_passwd = true;
    policy.variables.dense_arrays = true;
    policy.variables.dynamic_random = true;
    policy.variables.group_parameters = true;
    policy.variables.one_based_arrays = true;
    policy.variables.positional_parameters = true;
    policy.variables.short_machine_names = true;
    policy.variables.supplies_pipestatus = false;
    policy.variables.terminal_parameters = true;
    policy.variables.typeset_attributes = true;
    policy.variables.keep_local_shadow = true;
    profile.regex.store_match = store_zsh_match;
    profile.regex.case_option = ShellOption::CaseMatch;
    profile.regex.expand_tilde = false;
    profile.regex.literal_quotes = false;
    profile.regex.error_status = 1;
    profile.diagnostics.header = append_zsh_message;

    auto& grammar = profile.grammar;
    grammar.background_separator = true;
    grammar.check_zsh_substitutions = true;
    grammar.short_loops = true;
    grammar.zsh_loops = true;
    grammar.zsh_groups = true;
    grammar.zsh_background = true;
    grammar.zsh_functions = true;
    grammar.simple_function_body = true;
    grammar.parameter_syntax = &zsh_parameter_syntax;
    grammar.zsh_assignments = true;
    grammar.pattern_syntax = &zsh_pattern_syntax;
    grammar.zsh_redirections = true;
    grammar.zsh_regex = true;

    profile.enable(
        {ShellOption::Lastpipe,   ShellOption::Rcs,           ShellOption::BadPattern,
         ShellOption::ShortLoops, ShellOption::PromptPercent, ShellOption::AppendHistory,
         ShellOption::Multibyte,  ShellOption::Multios,       ShellOption::FunctionArgZero,
         ShellOption::CaseMatch,  ShellOption::Equals,        ShellOption::GlobalExport,
         ShellOption::BgNice,     ShellOption::CheckJobs,     ShellOption::CheckRunningJobs,
         ShellOption::AutoList,   ShellOption::AutoMenu,      ShellOption::ListAmbiguous,
         ShellOption::Beep,       ShellOption::ListTypes,     ShellOption::Notify,
         ShellOption::Globstar,   ShellOption::Huponexit});
    return profile;
}

inline constexpr auto zsh_dialect =
    zsh_profile({ShellDialect::Zsh, "zsh", "Zsh", "Use Zsh script semantics"});

}  // namespace config

#endif  // CJSH_CORE_SRC_DIALECT_MODULES_ZSH_ZSH_DIALECT_H
