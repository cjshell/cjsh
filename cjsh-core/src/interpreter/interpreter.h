/*
  interpreter.h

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

#ifndef CJSH_CORE_SRC_INTERPRETER_INTERPRETER_H
#define CJSH_CORE_SRC_INTERPRETER_INTERPRETER_H

#include <sys/types.h>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "control_flow.h"
#include "error_out.h"
#include "function_evaluator.h"
#include "function_ref.h"
#include "parser.h"
#include "pattern_matcher.h"
#include "shell_dialect.h"
#include "syntax_tree.h"
#include "variable_manager.h"

class ParameterExpansionEvaluator;
struct ZshMatchOptions;

class ShellScriptInterpreter {
   public:
    static constexpr int exit_command_not_found = 127;

    // A forked stage child calls this just before it runs a ( ... ) stage, so the
    // child itself becomes the subshell instead of forking again.
    void run_next_subshell_in_place() {
        run_next_subshell_in_place_ = true;
    }

    ShellScriptInterpreter();
    ~ShellScriptInterpreter();

    ShellScriptInterpreter(const ShellScriptInterpreter&) = delete;
    ShellScriptInterpreter& operator=(const ShellScriptInterpreter&) = delete;
    ShellScriptInterpreter(ShellScriptInterpreter&&) = delete;
    ShellScriptInterpreter& operator=(ShellScriptInterpreter&&) = delete;

    void set_parser(Parser* parser);
    void set_error_source(const std::string& source);
    const std::string& get_error_source() const;

    // Run each complete command of the source in turn. The syntax tree decides
    // where each one ends and which branches to execute.
    // FIRST_LINE counts the lines before source, for error line numbers. With
    // ALIASES_EXPANDED, the text of its complete commands has its aliases expanded.
    // With INPUT_TEXT, the source is shell input, and set -v writes its lines.
    int execute_source(const std::string& source, size_t first_line = 0,
                       bool aliases_expanded = false, bool skip_validation = false,
                       bool sourced_file = false, bool input_text = false);
    int execute_eval(const std::string& source);
    bool failure_stops_shell(int status, bool had_err_trap = true);
    // Expand shell substitutions without word splitting or pathname expansion.
    std::string expand_substitutions(std::string text);
    // A complete command can end at the input boundary without a final newline.
    size_t input_line() const {
        return input_line_;
    }
    bool consume_input_eof() {
        return std::exchange(input_eof_, false);
    }
    std::string expand_prompt_substitutions(std::string text, bool diagnose = false);
    std::string expand_subscript(std::string_view text, bool quoted);
    // Expand LINE as one word, as the Readline function shell-expand-line does in bash.
    // Characters outside quotes and expansions stay literal, so the commands and
    // redirections of the line do not run. Return the fields joined with spaces. After
    // an error, print the error, set $? to its status, and return nullopt. There is no
    // pathname expansion.
    std::optional<std::string> expand_line_as_word(std::string_view line);

    // Split TEXT at IFS characters and expand each word, except for pathname expansion.
    // Quotes in TEXT keep their meaning. An open quote ends with the text.
    std::vector<std::string> expand_word_list(std::string text);

    struct PromptExpansion {
        syntax::Span span;
        std::string value;
    };
    std::vector<PromptExpansion> expand_prompt(std::string_view text);

    // The values of one braced parameter, such as ${name[@]} or ${!prefix*}.
    struct ArrayFields;

    struct ErrorPosition {
        size_t line_number;
        size_t column_start;
        size_t column_end;
    };

    struct SyntaxError {
        ErrorPosition position;
        ErrorSeverity severity;
        std::string error_code;
        std::string message;
        std::string suggestion;

        SyntaxError(size_t line_num, const std::string& msg);
        SyntaxError(ErrorPosition pos, ErrorSeverity sev, const std::string& code,
                    const std::string& msg, const std::string& suggestion = "");
    };

    std::vector<SyntaxError> validate_input(const std::string& source);
    std::vector<SyntaxError> validate_script_syntax(const std::vector<std::string>& lines);

    std::vector<SyntaxError> validate_comprehensive_syntax(const std::vector<std::string>& lines,
                                                           bool check_structure = true);

    std::vector<SyntaxError> validate_variable_usage(const std::vector<std::string>& lines,
                                                     bool include_usage = true);

    std::vector<SyntaxError> validate_redirection_syntax(const std::vector<std::string>& lines);

    std::vector<SyntaxError> validate_arithmetic_expressions(const std::vector<std::string>& lines);

    std::vector<SyntaxError> validate_parameter_expansions(const std::vector<std::string>& lines);

    std::vector<SyntaxError> validate_pipeline_syntax(const std::vector<std::string>& lines);

    std::vector<SyntaxError> validate_function_syntax(const std::vector<std::string>& lines);

    std::vector<SyntaxError> validate_loop_syntax(const std::vector<std::string>& lines);

    std::vector<SyntaxError> validate_conditional_syntax(const std::vector<std::string>& lines);

    std::vector<SyntaxError> validate_array_syntax(const std::vector<std::string>& lines);

    std::vector<SyntaxError> validate_heredoc_syntax(const std::vector<std::string>& lines);

    bool has_function(const std::string& name) const;
    bool function_traced(const std::string& name) const;
    void set_function_trace(const std::string& name, bool enabled);
    bool has_sticky_function_dialect(const std::string& name) const;
    std::vector<std::pair<std::string, config::ShellDialect>> get_sticky_function_dialects() const;
    // The first line of a function and the file that defined it.
    std::string function_location(const std::string& name) const;
    std::string function_source(const std::string& name) const;
    bool resolves_to_function(const std::string& name) const;
    bool unset_function(const std::string& name);
    // Restore or remove a trap function together with its trap. A null definition removes it.
    void replace_function(const std::string& name,
                          std::shared_ptr<function_evaluator::FunctionDefinition> definition);
    // Store in explicit_return whether the function ended with the return builtin.
    int execute_function_call(const function_evaluator::FunctionMap::value_type& function,
                              std::vector<std::string> parameters, bool* explicit_return = nullptr);
    std::vector<std::string> get_function_names() const;
    std::optional<std::string> function_body(const std::string& name) const;
    bool set_function_body(const std::string& name, const std::string& body);
    std::string autoload_flags(const std::string& name) const;
    bool autoload_pending(const std::string& name) const {
        const auto it = functions.find(name);
        return it != functions.end() && it->second->loader;
    }
    bool register_autoload(const std::string& name, std::string flags, const std::string& path,
                           function_evaluator::FunctionLoader loader);
    bool load_function(const std::string& name, const std::vector<std::string>& parameters);
    std::optional<std::string> get_function_definition_text(const std::string& name) const;
    int invoke_function(const std::vector<std::string>& args);

    std::string expand_parameter_expression(
        const std::string& param_expr,
        const std::function<std::string(const std::string&)>& operand_expander = {},
        size_t name_end = 0,
        const std::function<std::string(const std::string&)>& pattern_expander = {},
        std::vector<std::string>* elements = nullptr, const ZshMatchOptions* options = nullptr);

    std::string get_variable_value(const std::string& var_name);

    long long evaluate_arithmetic_expression(std::string_view expr,
                                             std::optional<double>* real = nullptr,
                                             int* literal_base = nullptr);
    static std::string format_decimal(double value, bool fixed, int precision = -1);
    // Evaluate the subscript of an indexed array. Errors throw SubscriptError.
    long long evaluate_subscript(std::string_view expr);
    long long evaluate_value_subscript(std::string_view expr);
    static void check_subscript_recursion(std::string_view expr);
    config::SubscriptRange subscript_range(std::string_view expr, long long size,
                                           std::string_view target = {},
                                           std::optional<std::string_view> scalar = std::nullopt);
    // Report an error of a command and return its status.
    int handle_runtime_exception(const std::runtime_error& error);

    bool is_local_variable(const std::string& name) const;
    bool unset_local_variable(const std::string& name);
    void mark_local_as_exported(const std::string& name);
    bool in_function_scope() const;

    bool in_function_call() const {
        return variable_manager.function_scope_depth() > command_scope_depth_;
    }
    size_t function_scope_depth() const {
        return variable_manager.function_scope_depth();
    }
    void push_source_scope();
    void pop_source_scope();
    bool in_source_scope() const;
    size_t source_scope_depth() const {
        return source_depth;
    }
    // The count of eval, source, and command substitution levels that enclose the
    // current command. Bash repeats the first character of PS4 for each one.
    size_t trace_indirection_depth() const {
        return eval_execution_depth + sourced_file_depth + substitution_depth;
    }

    struct CallFrame {
        std::string funcname;
        std::string source;
        size_t call_line = 0;
    };
    // Commands can own local declarations without becoming return targets.
    class LocalScope {
       public:
        enum class Kind : std::uint8_t {
            Command,
            Function
        };
        LocalScope(ShellScriptInterpreter& owner, Kind kind);
        ~LocalScope();
        LocalScope(const LocalScope&) = delete;
        LocalScope& operator=(const LocalScope&) = delete;
        int finish(int status) const;

       private:
        friend class ShellScriptInterpreter;
        ShellScriptInterpreter& owner_;
        LocalScope* parent_;
        Kind kind_;
        std::string error_;
    };

    void defer_local_error(std::string message);
    void push_call_frame(std::string funcname, std::string source, size_t call_line) {
        call_stack_.push_back({std::move(funcname), std::move(source), call_line});
    }
    void pop_call_frame() {
        if (!call_stack_.empty()) {
            call_stack_.pop_back();
        }
    }
    const std::vector<CallFrame>& get_call_stack() const {
        return call_stack_;
    }

    ControlFlowState& control_flow_state() {
        return control_flow;
    }
    int enclosing_loop_count() const {
        return loop_depth;
    }
    // Skip the rest of the line that runs now, as Bash does after some usage errors.
    void drop_line() {
        list_abort_ = true;
    }
    // Assign the array literal that a declaration utility received as text.
    bool assign_array_text(const std::string& text, const std::string& name, bool append,
                           bool force_global);
    // Expand the elements of TEXT, a list such as "(a b)". The text cannot run a command.
    std::vector<VariableManager::ArrayElement> expand_array_text(const std::string& text,
                                                                 const std::string& name,
                                                                 bool associative);
    // Stop the commands of the input line after a fatal error.
    void abandon_line();
    // Stop all commands after a usage error, as Bash does. The text of -c, a substitution, and a
    // child that runs only one builtin end with status 1. Another subshell ends with status 2.
    // Other input continues at its next line with status 2.
    int abandon_input() const;
    // This child process runs one builtin and no other shell code.
    void note_builtin_child() {
        runs_one_builtin_ = true;
    }
    // Make commands run again after abandon_input. Return false if it did not stop them.
    bool resume_input();
    // True from abandon_input until resume_input. No command starts in this state.
    static bool input_abandoned();
    void clear_input_stop() {
        input_stop_depth = 0;
    }
    // A regular builtin can convert a nested shell error to its own command status.
    int recover_script_error(int status);
    void clear_line_error();
    // Count an input or a function call that starts. Code that runs outside an input, such as a
    // prompt hook or a trap at the prompt, can leave its line error. Discard it here, so that the
    // next code runs.
    void begin_evaluation() {
        if (evaluation_depth_++ == 0) {
            clear_line_error();
        }
    }
    int stop_failed_expansion(int status = 1);
    // Stop the commands that run now, also outside eval and sourced files. The input ends with
    // this status. Without a running command, only $? changes.
    void interrupt_evaluation(int status);
    const std::optional<int>& interrupt_status() const {
        return interrupt_status_;
    }
    // True after an error stopped the commands of the line.
    bool line_stopped() const {
        return list_abort_ || parameter_expansion_failed();
    }

    VariableManager& get_variable_manager();

   private:
    class LoopScope {
       public:
        explicit LoopScope(ShellScriptInterpreter& owner) : owner_(owner) {
            ++owner_.loop_depth;
        }
        ~LoopScope() {
            --owner_.loop_depth;
        }
        LoopScope(const LoopScope&) = delete;
        LoopScope& operator=(const LoopScope&) = delete;

       private:
        ShellScriptInterpreter& owner_;
    };

    struct ParamExpandContext {
        const std::string* element = nullptr;
        const std::function<std::string(const std::string&)>* operand_expander = nullptr;
        const std::function<std::string(const std::string&)>* pattern_expander = nullptr;
        std::optional<std::string>* operand_cache = nullptr;
        std::optional<std::string>* pattern_cache = nullptr;
        bool cache_operands = false;
    };

    struct ValidationScope {
        bool& mode;
        bool previous;
        ValidationScope(bool& mode, bool skip) : mode(mode), previous(mode) {
            mode = mode || skip;
        }
        ~ValidationScope() {
            mode = previous;
        }
    };

    struct TreeNode {
        const syntax::Command* command = nullptr;
        std::string_view source;
        size_t line = 0;
        size_t pipeline_size = 0;
        int empty_command_status = 0;
    };

    // Expand the body of a here-document. SOURCE is the text that holds the body, when the
    // body comes from a redirection.
    void expand_here_document(std::string& body, std::string_view source = {});
    bool variable_is_set(const std::string& var_name);
    int set_last_status(int code);
    int run_pipeline(const std::vector<Command>& cmds);

    function_evaluator::FunctionMap::const_iterator resolve_function(const std::string& name) const;
    int assign_array_values(const std::string& name,
                            const std::vector<VariableManager::ArrayElement>& elements, bool append,
                            bool external_prefix = false);
    int handle_env_assignment(const std::vector<std::string>& expanded_args, int default_status = 0,
                              bool external_prefix = false);
    int dispatch_arguments(Command command);
    int execute_nofork_substitution(const syntax::WordPart::Substitution& substitution,
                                    cjsh::FunctionRef<int()> run_list, std::string& value);
    int with_tree_command(size_t line, cjsh::FunctionRef<int()> action);
    std::optional<int> try_alias_pipeline(const syntax::Pipeline& pipeline, std::string_view source,
                                          std::string_view terminator, size_t line);
    // How the body of a substitution runs: as parsed, or from its text as new input. AliasText
    // is a text with an alias that applies now.
    enum class SubstitutionRead : std::uint8_t {
        Tree,
        Text,
        AliasText
    };
    static std::string_view substitution_text(const syntax::WordPart& part,
                                              std::string_view source);
    SubstitutionRead substitution_read(const syntax::List& body, std::string_view text);
    int run_substitution_body(SubstitutionRead read, const syntax::List& body,
                              std::string_view source, size_t begin, size_t line,
                              std::string_view text);
    int run_substitution_body(const syntax::List& body, std::string_view source, size_t begin,
                              size_t line, std::string_view text);
    int execute_expanded_pipeline(const syntax::Pipeline& pipeline, std::string_view source,
                                  std::string_view terminator, size_t pipeline_line);
    // The words of a simple command that expand_arguments expands.
    enum class ArgumentPhase : std::uint8_t {
        All,
        Words,
        Assignments
    };
    void expand_arguments(const syntax::Command& command, std::string_view source,
                          Command& prepared, ArgumentPhase phase = ArgumentPhase::All);
    ProcessSubstitution prepare_process_substitution(const syntax::WordPart& part,
                                                     std::string_view source);

    static void check_expansion_signals();
    // True after a fatal parameter expansion error. The script stops then.
    static bool parameter_expansion_failed();
    int execute_tree_list(const syntax::List& list, std::string_view source, size_t begin,
                          size_t line, bool source_command = false,
                          std::optional<config::ShellDialect>* checked_dialect = nullptr);
    // Run a compound command without its redirections. LINE counts the source
    // lines before the command.
    int execute_conditional(const std::vector<syntax::Word>& words, std::string_view source);
    // Run the DEBUG trap. False when extdebug is on and the trap failed.
    bool run_debug_trap();
    bool announce_pipeline(const syntax::Pipeline& pipeline, std::string_view source,
                           std::string_view terminator, size_t pipeline_line);
    // True after the shell read a text that names BASH_COMMAND. Other scripts do not pay for it.
    bool tracks_command_text_ = false;
    // eval and source restore BASH_COMMAND at the end.
    class BashCommandScope {
       public:
        explicit BashCommandScope(ShellScriptInterpreter& interpreter);
        ~BashCommandScope();
        BashCommandScope(const BashCommandScope&) = delete;
        BashCommandScope& operator=(const BashCommandScope&) = delete;

       private:
        ShellScriptInterpreter& interpreter_;
        std::string saved_;
    };
    int execute_compound(const syntax::Command& command, std::string_view source, size_t line);
    // text is the source of the subshell, for the message after a signal ends it.
    int execute_subshell_body(cjsh::FunctionRef<int()> body, bool job_child, std::string_view text);
    // Read $(< file) or $(< <(cmd)) directly in non-POSIX modes without an external cat.
    bool try_input_redirection_substitution(const syntax::List& body, std::string_view source,
                                            std::string& output, int& status);
    // Run a tiny $(echo ...) or $(printf ...) in this process instead of a forked child.
    // Returns false, having run nothing, unless the body is provably free of side effects.
    bool try_inline_substitution(const syntax::List& body, std::string_view source,
                                 std::string& output, int& status);
    // Spawn a simple external $(cmd ...) directly with posix_spawn and stdout capture.
    // Returns false without running the command when the forked shell path is required.
    bool try_spawn_substitution(const syntax::List& body, std::string_view source,
                                std::string& output, int& status);
    // Expand word parts after begin without field splitting or pathname expansion.
    // Return false when the tree does not support a part.
    std::string expand_match_word(const syntax::Word& word, std::string_view source, bool pattern,
                                  bool expand_tilde = false, bool escape_slash = false);
    // Expand the operand of a redirection to one word. Throw when it gives another count.
    std::string expand_redirection_target(const syntax::Word& target, std::string_view source,
                                          std::string_view op);
    // The parameter that ${!reference} selects.
    struct IndirectParameter {
        std::string name;       // empty when the reference has no value
        std::string label;      // "!reference", for messages
        bool is_value = false;  // a nameref gives the name of its target as the value
    };
    std::string expand_tree_parameter(
        const syntax::WordPart& part, std::string_view source, bool quoted,
        const std::function<void(const syntax::Word&, const std::optional<std::string>&)>&
            emit_default = {},
        std::vector<std::string>* elements = nullptr, const IndirectParameter* parameter = nullptr);
    std::optional<IndirectParameter> indirect_parameter(const syntax::WordPart& part,
                                                        std::string_view source,
                                                        std::string_view expr, size_t op);
    std::string expand_parameter_name(const syntax::WordPart& part, std::string_view source,
                                      syntax::Span subscript, std::string_view expr);
    std::optional<ArrayFields> parameter_array(const syntax::WordPart& part,
                                               std::string_view source, std::string_view text,
                                               std::optional<IndirectParameter>& indirect);
    std::optional<syntax::Span> apply_array_operation(const syntax::WordPart& part,
                                                      std::string_view source, bool quoted,
                                                      const ArrayFields& array,
                                                      const IndirectParameter* parameter,
                                                      std::vector<std::string>& values,
                                                      bool scalar = false);
    void transform_array_fields(const syntax::WordPart& part, std::string_view source, bool quoted,
                                const ArrayFields& array, const IndirectParameter* parameter,
                                std::vector<std::string>& values);
    std::string expand_split_quote(const syntax::WordPart& part, std::string_view source,
                                   bool quoted, size_t begin,
                                   const std::optional<std::vector<std::string>>& commands);
    [[noreturn]] void run_split_commands(const std::vector<std::string>& commands);
    std::string expand_parameter_operand(
        const syntax::WordPart& part, std::string_view source, bool quoted, syntax::Span span,
        const std::function<void(const syntax::Word&, const std::optional<std::string>&)>&
            emit_default,
        bool pattern = false, bool unescape_all_backslashes = false);
    bool expand_parameter_value(
        const syntax::WordPart& part, std::string_view source, bool quoted,
        const std::function<void(const syntax::Word&, const std::optional<std::string>&)>&
            emit_default,
        std::string& out);
    bool expand_assignment_target(const syntax::Word& target, std::string_view source,
                                  bool expand_tilde, std::string& out, bool key_only = false);
    bool expand_word_value(const syntax::Word& word, std::string_view source, size_t begin,
                           std::string& out);
    bool expand_arithmetic_text(const std::vector<syntax::WordPart>& parts, std::string_view source,
                                size_t begin, size_t end, std::string& out);
    bool evaluate_arithmetic_part(const syntax::WordPart& part, std::string_view source,
                                  long long& out, bool trace = false,
                                  std::string* decimal = nullptr);
    bool expand_value_part(const syntax::WordPart& part, std::string_view source, bool quoted,
                           std::string& out, bool escape_slash = false);
    std::optional<int> try_tree_assignments(
        const syntax::Command& command, std::string_view source, bool redirections_applied = false,
        int default_status = 0, VariableManager::ParameterScope* prefix_scope = nullptr);
    // Expand an argument of a command or a word of a for loop.
    void expand_command_word(const syntax::Word& word, std::string_view source,
                             std::vector<std::string>& out,
                             std::vector<ProcessSubstitution>* substitutions = nullptr);
    void expand_split_command_word(const syntax::Word& word, std::string_view source,
                                   std::vector<std::string>& out,
                                   std::vector<ProcessSubstitution>* substitutions);
    // How a field with an unquoted pattern becomes path names.
    enum class Pathnames : std::uint8_t {
        Off,           // The pattern stays as text.
        All,           // Each match becomes a field.
        ArrayElement,  // Zsh also expands assignment prefixes after colons.
        OneMatch,      // More than one match keeps the pattern as text.
    };
    void expand_word_fields(const syntax::Word& word, std::string_view source,
                            std::vector<std::string>& out,
                            std::vector<ProcessSubstitution>* substitutions = nullptr,
                            Pathnames pathnames = Pathnames::All);
    bool expand_single_part_word(const syntax::Word& word, std::string_view source,
                                 std::vector<std::string>& out, Pathnames pathnames);
    void expand_complex_word(const syntax::Word& word, std::string_view source,
                             std::vector<std::string>& out,
                             std::vector<ProcessSubstitution>* substitutions, Pathnames pathnames);
    // DECLARATION is true for the array operand of declare, local, and similar commands.
    // SPLITS_PAIRS expands a list of key and value words as for an indexed array.
    std::vector<VariableManager::ArrayElement> expand_array_assignment(
        const syntax::WordPart& array, std::string_view source, bool associative,
        bool declaration = false, bool splits_pairs = false);
    static void append_command_trace_array(
        std::string& line, const std::vector<VariableManager::ArrayElement>& elements);
    void trace_array_assignment(const std::string& target, const syntax::WordPart& array,
                                std::string_view source,
                                const std::vector<VariableManager::ArrayElement>& elements,
                                bool declaration = false) const;
    bool traces() const;
    static void trace_arithmetic_command(std::string_view expression);
    void assign_declaration_array(const std::string& utility,
                                  const std::vector<std::string>& options, std::string target,
                                  const syntax::WordPart& array, std::string_view source);
    int run_tree_node(const TreeNode& node);
    int stop_input(int status);

    Parser* parser = nullptr;
    ParameterExpansionEvaluator& parameter_evaluator();
    std::unique_ptr<ParameterExpansionEvaluator> param_evaluator_;
    ParamExpandContext* active_param_context_ = nullptr;
    // True where Bash splits no fields but separates the values of "${array[@]^}" with a space:
    // patterns, case words, [[ operands, here-documents, replacements, and subscripts.
    // Assignments and other operands use the first IFS character.
    bool space_joined_values_ = false;
    class ValueJoinScope {
       public:
        ValueJoinScope(ShellScriptInterpreter& interpreter, bool space)
            : flag_(interpreter.space_joined_values_), saved_(std::exchange(flag_, space)) {
        }
        ~ValueJoinScope() {
            flag_ = saved_;
        }
        ValueJoinScope(const ValueJoinScope&) = delete;
        ValueJoinScope& operator=(const ValueJoinScope&) = delete;

       private:
        bool& flag_;
        bool saved_;
    };
    size_t source_depth = 0;
    // expand_value_part writes nothing for this part, which an append already holds.
    const syntax::WordPart* skipped_part_ = nullptr;
    const char* expanded_alias_source = nullptr;
    size_t eval_execution_depth = 0;
    size_t sourced_file_depth = 0;
    size_t try_input_depth_ = 0;  // the eval and source levels that enclose a try list
    pid_t input_pid_ = 0;
    bool input_from_file_ = false;
    size_t input_line_ = 0;
    bool input_eof_ = false;
    bool runs_one_builtin_ = false;
    size_t substitution_depth = 0;
    size_t alias_text_depth_ = 0;  // the levels of bodies that run from a text with an alias
    std::string error_source;
    std::vector<CallFrame> call_stack_;
    LocalScope* local_scope_ = nullptr;
    size_t command_scope_depth_ = 0;
    size_t last_pipeline_line_ = 0;
    function_evaluator::FunctionMap functions;
    VariableManager variable_manager;
    int loop_depth = 0;
    // The depth of the last block that errexit or a syntax error ended. The tree
    // path stops the rest of its input only after a block that it called itself.
    int input_stop_depth = 0;
    int active_input_depth_ = 0;
    int evaluation_depth_ = 0;  // active inputs and function calls
    int arithmetic_recursion_depth_ = 0;
    std::optional<int> pending_assignment_exit_status;
    ControlFlowState control_flow;
    PatternMatcher pattern_matcher;
    bool match_pattern(const std::string& text, const std::string& pattern,
                       bool top_level_alternatives = false);
    // Set MATCH, match, and their offsets for the bytes from BEGIN to END of TEXT.
    void store_pattern_match(const PatternMatcher::Captures& captures, std::string_view text,
                             size_t begin, size_t end);
    bool skip_validation_mode = false;
    bool run_next_subshell_in_place_ = false;
    // Only a subshell can replace its process with an external command.
    enum class TailContext : std::uint8_t {
        None,
        Subshell,
        ZshCommand
    };
    TailContext tail_context_ = TailContext::None;
    // True after run_tree_node ran a compound command other than a subshell. Its
    // commands applied errexit and the ERR trap, so the status does not again.
    bool tree_status_exempt = false;
    bool zsh_err_handled_ = false;
    std::optional<bool> zsh_try_error_;
    std::optional<int> interrupt_status_;  // the status of interrupt_evaluation
    bool compound_header_failed_ = false;
    bool list_abort_ = false;
    bool arithmetic_abort_ = false;  // an arithmetic error set list_abort_
    static int block_depth();
};

#endif  // CJSH_CORE_SRC_INTERPRETER_INTERPRETER_H
