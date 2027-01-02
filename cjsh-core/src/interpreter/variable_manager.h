/*
  variable_manager.h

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

#ifndef CJSH_CORE_SRC_INTERPRETER_VARIABLE_MANAGER_H
#define CJSH_CORE_SRC_INTERPRETER_VARIABLE_MANAGER_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "associative_array.h"
#include "shell_dialect.h"

struct DialectArrayWriter;

class VariableManager {
   public:
    using VariableMap = std::unordered_map<std::string, std::optional<std::string>>;
    using VariableStack = std::vector<VariableMap>;
    using IndexedArray = std::map<long long, std::string>;
    using ArrayMap = std::unordered_map<std::string, IndexedArray>;
    using ArrayStack = std::vector<ArrayMap>;
    using AssociativeArray = ::AssociativeArray;
    using AssociativeArrayMap = std::unordered_map<std::string, AssociativeArray>;
    using AssociativeArrayStack = std::vector<AssociativeArrayMap>;
    using NamerefMap = std::unordered_map<std::string, std::string>;
    using NamerefStack = std::vector<NamerefMap>;
    using ExportedLocalsStack = std::vector<std::vector<std::string>>;
    using AttributeMap = std::unordered_map<std::string, std::uint16_t>;
    using AttributeStack = std::vector<AttributeMap>;
    struct DisplayState {
        int precision = 10;
        std::optional<double> number;
        size_t width = 0;
        int base = 0;
    };
    using DisplayMap = std::unordered_map<std::string, DisplayState>;
    using DisplayStack = std::vector<DisplayMap>;

    enum VariableAttr : std::uint16_t {
        AttrNone = 0,
        AttrInteger = 1U << 0U,
        AttrLowercase = 1U << 1U,
        AttrUppercase = 1U << 2U,
        AttrUnassigned = 1U << 3U,  // an array that a declaration made and nothing assigned
        AttrCapitalize = 1U << 4U,
        AttrFloat = 1U << 5U,
        AttrExponent = 1U << 6U,
        AttrUnique = 1U << 7U,
        AttrHideValue = 1U << 8U,
        AttrTied = 1U << 9U,  // The named side of a Zsh command prefix can survive alone.
        AttrLeft = 1U << 10U,
        AttrRight = 1U << 11U,
        AttrZeros = 1U << 12U,
        AttrTag = 1U << 13U,
        AttrHide = 1U << 14U,
        // A local can hide a special parameter for longer than it retains -h.
        AttrOrdinary = 1U << 15U,
        AttrJustify = AttrLeft | AttrRight | AttrZeros,
    };

    // One element of an array literal. The key is the expanded text of [key]= or [key]+=.
    struct ArrayElement {
        std::string value;
        std::optional<std::string> key;
        bool append = false;
    };

    VariableManager() = default;

    VariableManager(const VariableManager&) = delete;
    VariableManager& operator=(const VariableManager&) = delete;
    VariableManager(VariableManager&&) = default;
    VariableManager& operator=(VariableManager&&) = default;

    // Record that the current process is a new subshell.
    void enter_subshell();
    void push_scope();
    void pop_scope();
    void save_local_options(bool include_posix_mode);
    // Run a restoration in reverse declaration order with saved shell options.
    void restore_at_scope_exit(std::function<void()> restore);
    // Apply the effect of the local variable NAME now, and the outer one at the end of the scope.
    void apply_local_effect(const std::string& name);

    void set_local_variable(const std::string& name, const std::string& value);
    // Declare a local scalar slot without assigning a value, keeping any current-frame value.
    void declare_local_unset(const std::string& name, bool hide_special = false);
    // Declare a global scalar slot without assigning a value, keeping any existing value.
    void declare_global_unset(const std::string& name);
    struct ParameterTie {
        std::string scalar;
        std::string array;
        size_t depth;
        char separator;
        bool special = false;
        bool scalar_local = false;
        bool array_local = false;
        bool global_special() const {
            return special && depth == 0;
        }
    };
    bool readonly_attribute(const std::string& name) const;
    bool hides_special_parameter(std::string_view name) const;
    bool parameter_local(const std::string& name) const;
    bool declare_special_parameter(const std::string& name);
    std::optional<ParameterTie> parameter_tie(const std::string& name) const;
    struct TiedPrefix {
        ParameterTie tie;
        IndexedArray elements;
        bool exported;
        bool scalar = false;
        bool array = false;
    };
    void assign_tied_prefix(const ParameterTie& tie, const std::string& name,
                            const std::string& value, std::vector<TiedPrefix>& backups);
    void restore_tied_prefix(TiedPrefix& backup);
    bool tie_parameters(const std::string& scalar, const std::string& array, char separator,
                        bool local, const std::optional<std::string>& value, bool array_value);
    bool has_parameter_binding(const std::string& name) const;
    std::string parameter_type(const std::string& name) const;
    static std::string_view prompt_peer(std::string_view name);
    bool is_declared_unset(const std::string& name, bool force_global = false) const;
    void set_variable_attribute(const std::string& name, std::uint16_t mask, bool enable,
                                bool local_scope, bool force_global);
    // As in Bash, give OPTIND the integer attribute when the shell starts. Modes with other rules
    // for OPTIND ignore this attribute, also after a switch. They obey an explicit declare -i.
    void initialize_optind();
    std::uint16_t get_variable_attributes(const std::string& name) const;
    void set_float_precision(const std::string& name, int precision, bool local_scope,
                             bool force_global);
    DisplayState display_state(const std::string& name) const;
    void set_display_format(const std::string& name, bool local, std::optional<size_t> width,
                            std::optional<int> base);
    std::string export_value(const std::string& name) const;
    // VALUE as an assignment to NAME stores it, with the integer and case attributes.
    std::string assigned_value(const std::string& name, const std::string& value) const {
        return transform_assigned_value(name, find_local_frame(name), {}, value, false);
    }
    // The value of TEXT for a variable with the integer attribute.
    static long long evaluate_integer(const std::string& text, int* base = nullptr);
    // Replace the expressions in ELEMENTS with their values: each value of an integer array, and
    // each subscript of an indexed array.
    static void evaluate_elements(std::vector<ArrayElement>& elements, bool integer, bool indexed);
    std::optional<double> get_float_value(const std::string& name) const;
    bool is_global_indexed_array(const std::string& name) const;
    bool is_global_associative_array(const std::string& name) const;
    bool has_global_value(const std::string& name) const;
    struct TempScalarSnapshot {
        std::string name;
        size_t local_frame = static_cast<size_t>(-1);
        bool had_local_scalar = false;
        bool had_value = false;
        std::string old_value;
        bool mirror_export = true;
        bool had_process_env = false;
        std::string old_process_env;
    };
    // The bindings that hide the global scalar of a name: locals and arrays.
    struct HidingBinding {
        // The frame of a global binding. More functions can be active when it returns.
        static constexpr size_t kGlobalFrame = static_cast<size_t>(-1);
        bool is_global() const {
            return frame == kGlobalFrame;
        }
        size_t frame = 0;
        std::optional<std::optional<std::string>> scalar;
        std::optional<IndexedArray> indexed;
        std::optional<AssociativeArray> associative;
        // The variable was a name reference without a target.
        bool empty_nameref = false;
        std::optional<std::uint16_t> attributes;
        std::optional<DisplayState> display;
        bool exported = false;
    };
    // Take the hiding bindings out, so that a command can see its prefix assignment. With
    // ATTRIBUTES, also take the attributes, because a prefix variable has none of its own.
    std::vector<HidingBinding> take_hiding_bindings(const std::string& name, bool attributes);
    // The attributes of the variable that a prefix assignment hides.
    std::uint16_t attributes_behind(const std::string& name,
                                    const std::vector<HidingBinding>& bindings) const;
    void restore_hiding_bindings(const std::string& name, std::vector<HidingBinding> bindings);
    // If the visible variable was a reference without a target, show the references again. They and
    // the other variables also get their attributes back. Return false if nothing changed.
    bool show_empty_namerefs(const std::string& name, std::vector<HidingBinding>& bindings);
    // Remove the global array that a command gave to a temporary scalar.
    void discard_global_arrays(const std::string& name);
    // Take out the array that a command gave to a prefix variable.
    std::vector<HidingBinding> take_global_array(const std::string& name);
    // Remove the attributes that a command gave to a prefix variable, and return them.
    std::uint16_t take_global_attributes(const std::string& name);
    // Give the visible variable more attributes.
    void add_attributes(const std::string& name, std::uint16_t attributes);
    bool has_binding_in_frame(const std::string& name, size_t frame) const;
    // The function scope that owns the visible local NAME. The global has no frame.
    std::optional<size_t> local_frame(const std::string& name) const;
    void mark_local_as_exported(const std::string& name, size_t frame);
    // Remove a local that the end of a command ends, such as a local in A=1 eval "local A". The
    // caller restores the process environment. EXPORTED is the export attribute of the local that
    // returns.
    void discard_local(const std::string& name, size_t frame, bool exported);
    // Give the process environment the value of an exported local.
    void refresh_local_export(const std::string& name, size_t frame);
    // The text of a scalar variable. An array or a variable without a value has none.
    std::optional<std::string> local_scalar(const std::string& name, size_t frame) const;
    TempScalarSnapshot bind_temporary_scalar(const std::string& name, const std::string& value,
                                             bool mirror_export = true);
    void restore_temporary_scalar(const TempScalarSnapshot& snapshot);
    void set_environment_variable(const std::string& name, const std::string& value);
    void set_pipeline_status_array(const std::vector<int>& statuses);
    struct DialectBinding {
        std::optional<std::string> scalar;
        std::optional<IndexedArray> indexed;
        std::optional<AssociativeArray> associative;
        std::optional<std::string> nameref;
        std::optional<std::uint16_t> attributes;
        std::optional<DisplayState> display;
        bool declared_unset = false;
        bool declared_readonly = false;
        bool from_executor = true;
        bool exported = false;
        std::optional<std::string> process_value;
    };
    // A builtin can change the type, scope or export of a temporary Zsh parameter.
    class ParameterScope {
       public:
        enum class Mode : std::uint8_t {
            Temporary,
            External,
            Persistent
        };
        ParameterScope(VariableManager& owner, Mode mode) : variables(owner), mode(mode) {
        }
        ~ParameterScope();
        ParameterScope(const ParameterScope&) = delete;
        ParameterScope& operator=(const ParameterScope&) = delete;
        void save(const std::string& target);
        void export_parameters();
        bool is_external() const {
            return mode == Mode::External;
        }
        std::string trace;

       private:
        struct Binding {
            std::string name;
            size_t frame;
            DialectBinding value;
            bool had_scalar = false;
            bool saved_environment = false;
            bool restore = true;
        };
        VariableManager& variables;
        Mode mode;
        std::vector<Binding> bindings;
        std::vector<TiedPrefix> ties;
    };
    // Exchange the global variable NAME with BINDING. The export and readonly states stay.
    void swap_global_variable(const std::string& name, DialectBinding& binding);
    // Copy the parts of the global variable NAME that a prefix assignment does not replace.
    DialectBinding copy_global_declaration(const std::string& name) const;
    struct SavedExport {
        size_t frame;
        size_t index;
        std::optional<std::string> value;
    };
    // Take out the environment values of NAME that locals saved after a prefix assignment. The
    // prefix had DEPTH scopes, and the last of them had FIRST saved values.
    std::vector<SavedExport> take_saved_exports(const std::string& name, size_t depth,
                                                size_t first);
    void restore_saved_exports(const std::string& name, std::vector<SavedExport> exports);
    // Show the locals without a value from BINDINGS, which let a child process see the global.
    // Return their scopes, for hide_bare_locals.
    std::vector<size_t> show_bare_locals(const std::string& name,
                                         const std::vector<HidingBinding>& bindings);
    void hide_bare_locals(const std::string& name, const std::vector<size_t>& frames);
    static bool global_exported(const std::string& name);
    // Give a new environment value to a global, also where locals save it.
    void update_global_export(const std::string& name, const std::string* value);
    void sync_computed_export(const std::string& name);
    static void swap_dialect_binding(const std::string& name, DialectBinding& binding,
                                     bool restore_caller = false);
    bool pipestatus_from_executor() const {
        return pipestatus_from_executor_;
    }
    void set_pipestatus_from_executor(bool value) {
        pipestatus_from_executor_ = value;
    }
    config::StickyDialectPtr get_prompt_variable_dialect(std::string_view name) const;
    void set_prompt_variable_dialect(std::string_view name, config::StickyDialectPtr dialect);
    void clear_prompt_variable_dialect(std::string_view name);
    bool assign_variable(const std::string& target, const std::string& value, bool append = false,
                         bool expand_subscript = true);
    // The value that the variable would have after name+=suffix.
    std::string appended_value(const std::string& name, const std::string& suffix) const;
    bool assign_global_variable(const std::string& target, const std::string& value,
                                bool append = false, bool expand_subscript = true);
    // Assign the elements of name=( ... ). An associative array keeps its type.
    bool assign_array_literal(const std::string& name, const std::vector<ArrayElement>& elements,
                              bool append, bool force_global = false, bool initializing = false);
    // Assign elements 0..N-1 as an indexed array.
    bool set_indexed_array_elements(const std::string& name,
                                    const std::vector<std::string>& elements,
                                    bool force_global = false);
    // Declare an indexed or associative array attribute without erasing matching existing elements.
    bool declare_array_attribute(const std::string& name, bool associative, bool local_scope,
                                 bool force_global);
    bool set_nameref(const std::string& name, const std::string& target, bool force_global = false);
    // The target or value of NAME that declare -n makes a target. With GLOBAL, skip the locals.
    std::string nameref_source(const std::string& name, bool global) const;
    static std::string apply_case(std::string text, std::uint16_t attrs);
    // True if NAME is a reference without a target. GLOBAL ignores locals.
    bool is_empty_nameref(const std::string& name, bool global = false) const;
    bool is_valid_nameref_target(const std::string& name, const std::string& value) const;
    // Report an assignment to an element of a reference without a target, as Bash does. Return
    // false if the failed assignment to TARGET has another cause.
    bool report_element_of_nameref(const std::string& target, bool stops_line) const;
    // An array takes the place of a reference, as in Bash. The name stays in the same scope.
    void replace_nameref_with_array(const std::string& name, bool force_global,
                                    bool new_type = false);
    // Give the reference NAME its first target and export it.
    bool set_first_target(const std::string& name, const std::string& target);
    // False if a declaration assigns VALUE to a reference without a target, and VALUE cannot be a
    // target. A value that the declaration EVALUATES is a number. A global reference also ends.
    bool accepts_first_target(const std::string& name, const std::string& value, bool global,
                              bool evaluates);
    // Remove the nameref attribute while keeping its target string as a plain scalar value.
    bool clear_nameref_attribute(const std::string& name, bool force_global = false);
    // Mark a variable readonly. A local variable stays readonly until its function scope ends.
    void mark_readonly(const std::string& name);
    // Mark the variable that the operand NAME selects, after nameref resolution.
    void mark_target_readonly(const std::string& name);
    void shadow_readonly(const std::string& name);
    // True if a new local NAME hides the readonly local of a caller. It cannot hide a readonly
    // global. POSIX mode and Zsh have other rules.
    bool hides_caller_readonly(const std::string& name) const;
    // True if each new local gets the value and the attributes of the variable that it hides.
    static bool inherits_locals();
    // Removes the readonly attribute of the variable of a caller while a declaration creates the
    // local that hides it. If the declaration fails first, the attribute returns.
    class CallerReadonly {
       public:
        CallerReadonly(VariableManager& variables, std::string name);
        ~CallerReadonly();
        CallerReadonly(const CallerReadonly&) = delete;
        CallerReadonly& operator=(const CallerReadonly&) = delete;
        bool hidden() const {
            return hidden_;
        }

       private:
        VariableManager& variables_;
        std::string name_;
        bool hidden_;
    };
    // Make the global variable readonly. If a local hides it, the attribute applies when the oldest
    // local ends.
    void set_global_readonly(const std::string& name);
    // Remove the readonly attribute of a global that a local hides. Return false if it has none.
    bool take_hidden_readonly(const std::string& name);
    // Applies the readonly attribute of the global variable while declare -g changes it. A local of
    // the same name keeps its own attribute.
    class GlobalReadonly {
       public:
        GlobalReadonly(VariableManager& variables, const std::string& name);
        ~GlobalReadonly();
        GlobalReadonly(const GlobalReadonly&) = delete;
        GlobalReadonly& operator=(const GlobalReadonly&) = delete;

       private:
        VariableManager& variables_;
        const std::string name_;
        bool hidden_ = false;
        bool visible_ = false;
    };
    void change_scalar_type(const std::string& name);
    // the variable that a write to target changes, after nameref resolution.
    std::string write_target_name(const std::string& target, bool global = false) const;
    // The variable or element that a declaration changes. It follows a nameref only if it does not
    // make a new local that hides the nameref. With GLOBAL, only global namerefs apply.
    std::string declaration_target(const std::string& target, bool global) const;
    // A write through the circular reference NAME changes the global variable. An array takes the
    // place of a global reference. Return false for a scalar, which cannot do that.
    bool prepare_circular_write(const std::string& name, bool array);
    bool writable(const std::string& name, const char* command_name = "assignment") const;
    // Give an existing name reference a new target, as a for loop does with its variable.
    bool retarget_nameref(const std::string& name, const std::string& target);
    bool is_nameref(const std::string& name) const;
    // True if NAME is a reference that leads back to a reference that it already used. As in Bash,
    // NAME then selects the global variable with its own name. This prints the warning.
    bool is_circular_nameref(const std::string& name) const;
    // Export the variable that the circular reference NAME selects, or end its export.
    void export_circular_target(const std::string& name, bool enable);
    std::string get_nameref_target(const std::string& name) const;
    // With GLOBAL, follow only global namerefs.
    std::string resolve_nameref_reference(const std::string& reference, bool* circular = nullptr,
                                          bool global = false) const;
    // Resolve the name that declare -g uses. Local namerefs do not apply, as in Bash.
    std::string resolve_global_reference(const std::string& reference,
                                         bool* circular = nullptr) const;
    bool unset_nameref(const std::string& name);
    bool is_indexed_array(const std::string& name) const;
    bool is_associative_array(const std::string& name) const;
    const AssociativeArray* get_associative_array(const std::string& name) const;
    bool has_any_nameref() const;
    static std::optional<long long> parse_decimal_index(std::string_view text);
    std::string quote_associative_subscript(std::string reference) const;
    std::vector<std::pair<std::string, std::string>> get_array_entries(
        const std::string& name) const;
    // Return up to count values of the stored indexed array name, from the first index at
    // or after start. A negative start counts back from the highest index plus one.
    // Return nullopt when name does not resolve to a stored indexed array.
    std::optional<std::vector<std::string>> get_indexed_array_slice(const std::string& name,
                                                                    long long start,
                                                                    long long count) const;
    bool is_local_variable(const std::string& name) const;
    bool is_current_local_variable(const std::string& name) const;
    // The sorted names of all variables of the current function scope.
    std::vector<std::string> get_current_local_names() const;
    // Make a variable in the current function scope. With INHERIT, it gets the value and
    // attributes that the name has in the previous scope.
    void declare_local(const std::string& name, bool inherit);
    // Inherit the visible scalar without inheriting array storage or formatting attributes.
    void declare_local_value(const std::string& name);
    bool unset_local_variable(const std::string& name);
    // Remove the global variable also when it is readonly or when a local variable hides it.
    bool unset_global_binding(const std::string& name);
    bool unset_variable(const std::string& target, bool* invalid_subscript = nullptr,
                        bool expand_subscript = true);
    void mark_local_as_exported(const std::string& name);
    void export_shadowed_global(const std::string& name);
    // The number of environment values that the current function scope restores at its end.
    size_t saved_export_count() const;
    // A local that an exporting builtin made from its own prefix saved the prefix value.
    // Replace that saved value with PREVIOUS and export the local.
    void correct_saved_export(const std::string& name, size_t first,
                              const std::optional<std::string>& previous);
    bool is_exported(const std::string& name) const;
    void clear_export(const std::string& name, bool force_global = false);
    bool in_function_scope() const;
    size_t function_scope_depth() const {
        return local_variable_stack.size();
    }

    struct ScalarLookupView {
        const std::string* value = nullptr;
        bool resolved = false;
    };

    // Return a pointer into the stored scalar when a plain identifier resolves directly.
    ScalarLookupView find_plain_scalar_ptr(const std::string& name) const;
    // Update a scalar or array element with an integer value, reusing existing storage.
    bool assign_numeric_variable(const std::string& name, long long value);

    std::string get_variable_value(const std::string& var_name) const;
    std::string get_declared_value(const std::string& name) const;
    // The value, or nullopt when the variable is unset. One lookup does both checks.
    std::optional<std::string> get_variable_if_set(const std::string& var_name) const;
    std::string get_indirect_value(const std::string& var_name) const;
    bool variable_is_set(const std::string& var_name) const;
    std::optional<size_t> get_array_length(const std::string& var_name) const;
    std::string get_array_keys(const std::string& var_name) const;
    std::vector<std::string> get_variable_names() const;

    // The variables that the shell computes for each read.
    static const std::vector<std::string_view>& dynamic_names();
    std::string get_global_scalar_value(const std::string& name) const;
    long long subshell_level() const {
        return subshell_level_;
    }
    // True for a dynamic scalar that an assignment changes and that unset removes.
    bool is_assignable_dynamic_scalar(std::string_view name) const;
    bool dynamic_parameter_unset(std::string_view name) const {
        return unset_dynamic_scalars_.count(name) != 0;
    }
    // A prefix assignment gives a computed variable, such as RANDOM, a plain value for the command.
    // Return false if NAME is not such a variable, or if an outer prefix already did that.
    bool hide_dynamic_parameter(const std::string& name);
    void show_dynamic_parameter(const std::string& name) {
        (void)plain_dynamic_parameters_.erase(name);
    }
    const std::string& command_text() const {
        return command_text_;
    }
    void set_command_text(std::string text) {
        command_text_ = std::move(text);
    }

   private:
    // Depth zero denotes the global scope. Local ties stay with their declaring function.
    bool module_association(const std::string& name) const;
    const AssociativeArray* module_table(const std::string& name) const;
    std::optional<std::string> module_table_value(const std::string& name,
                                                  const std::string& key) const;
    bool write_module_table(const std::string& name, const std::string& key,
                            const std::optional<std::string>& value, bool append = false) const;
    std::vector<ParameterTie> parameter_ties_;
    struct SpecialArray {
        IndexedArray values;
        std::optional<std::string> origin;
        bool detached = false;
    };
    mutable std::unordered_map<std::string, SpecialArray> special_arrays_;
    std::optional<ParameterTie> parameter_tie(const std::string& name, size_t frame) const;
    IndexedArray* special_array(const std::string& name, bool writing = false) const;
    bool unset_binding(const std::string& name, size_t frame);
    void save_tied_prefix(const ParameterTie& tie, const std::string& name,
                          std::vector<TiedPrefix>& backups);
    void remove_parameter_tie(const ParameterTie& tie);
    void export_shadowed_tie(const ParameterTie& tie, size_t frame,
                             const IndexedArray& array) const;
    std::optional<std::string>* hidden_export(const std::string& name, size_t frame);
    void update_tied_scalar(const ParameterTie& tie, size_t frame, const IndexedArray& array);
    IndexedArray positional_array() const;
    void finish_indexed_assignment(const std::string& name, size_t frame, IndexedArray& array);
    void assign_parameter_tie(const ParameterTie& tie, size_t frame, const std::string& name,
                              const std::string& value, bool append);
    struct VariableLookup {
        std::string value;
        bool is_set = false;
    };
    struct ArrayLookup {
        const IndexedArray* indexed = nullptr;
        const AssociativeArray* associative = nullptr;
        bool has_scalar = false;
    };
    VariableLookup lookup_variable(const std::string& name, bool include_value,
                                   bool format = true) const;
    void export_local_value(const std::string& name, size_t frame, const std::string& value) const;
    VariableLookup lookup_global_scalar(const std::string& name, bool include_value) const;
    ArrayLookup lookup_array_join(const std::string& reference) const;

    struct ParsedArrayReference {
        std::string name;
        std::string index;
        bool has_index = false;
    };

    VariableStack local_variable_stack;
    VariableMap recycled_local_scalars_;
    // The scope depth and name of each local variable that has an effect on the shell.
    std::vector<std::pair<size_t, std::string>> effective_locals_;
    struct LocalRestore {
        size_t depth;
        std::optional<size_t> option_depth;
        std::function<void()> apply;
    };
    std::vector<LocalRestore> local_restores_;
    struct LocalGetopts {
        size_t depth;
        config::ShellDialect dialect;
        std::optional<std::string> position;
    };
    std::vector<LocalGetopts> saved_getopts_pos_stack_;
    ArrayStack local_array_stack;
    ArrayMap global_array_variables;
    AssociativeArrayStack local_associative_array_stack;
    AssociativeArrayMap global_associative_array_variables;
    NamerefStack local_nameref_stack;
    AttributeStack local_attribute_stack;
    DisplayStack local_display_stack;
    AttributeMap global_variable_attributes;
    bool optind_has_initial_attribute_ = false;
    DisplayMap global_display;
    std::unordered_set<std::string> global_declared_unset;
    std::vector<std::vector<std::string>> local_readonly_stack;
    struct HiddenReadonly {
        // The function depth of the local that hides the variable.
        size_t depth;
        std::string name;
        // The hidden variable is a local of a caller, not the global.
        bool local;
    };
    std::vector<HiddenReadonly> hidden_readonly_;
    // The local in FRAME ended, so a readonly local of a caller is visible again.
    void show_caller_readonly(const std::string& name, size_t frame);
    mutable size_t lookup_depth_ = 0;
    // The namerefs whose subscript the shell expands now.
    mutable std::unordered_set<std::string> expanding_namerefs_;
    NamerefMap global_nameref_variables;
    ExportedLocalsStack exported_locals_stack;
    std::chrono::steady_clock::time_point seconds_origin_ = std::chrono::steady_clock::now();
    long long seconds_offset_ = 0;
    // The dynamic variables that lost their special meaning because of unset.
    std::set<std::string, std::less<>> unset_dynamic_scalars_;
    std::set<std::string, std::less<>> plain_dynamic_parameters_;
    long long subshell_level_ = 0;
    // State of the RANDOM generator. It has no value before the first use in each shell process.
    mutable std::optional<std::uint32_t> random_state_;
    std::string command_text_;
    mutable std::uint32_t last_random_ = 0;
    bool pipestatus_from_executor_ = true;
    struct SavedPrompt {
        size_t depth;
        std::string name;
        std::string value;
        config::StickyDialectPtr dialect;
    };
    std::vector<SavedPrompt> saved_prompt_peers_;
    void sync_prompt_peer(const std::string& name, const std::string& value, bool created = false);
    void write_prompt_peer(const std::string& name, const std::string& value,
                           config::StickyDialectPtr dialect);
    std::unordered_map<std::string, config::StickyDialectPtr> prompt_var_dialects_;

    void record_global_variable_write(std::string_view name);

    std::vector<std::vector<std::pair<std::string, std::optional<std::string>>>> saved_env_stack;

    bool parse_array_reference(const std::string& target, ParsedArrayReference& parsed) const;
    static bool parse_array_reference_view(std::string_view target, std::string_view& name,
                                           std::string_view& index, bool& has_index);
    std::optional<long long> evaluate_array_index_expression(std::string_view expr,
                                                             const IndexedArray* array = nullptr,
                                                             bool* out_of_bounds = nullptr) const;

    std::string join_array_values(const IndexedArray& array) const;
    std::string join_array_keys(const IndexedArray& array) const;
    std::string join_associative_values(const AssociativeArray& array) const;
    std::string join_associative_keys(const AssociativeArray& array) const;

    size_t find_local_frame(const std::string& name) const;
    size_t find_local_frame(const std::string& name, size_t limit) const;
    // The frame that holds the value of NAME, which is the result of a nameref resolution. A local
    // reference that remains is in a cycle, so the value is in the global variable.
    size_t find_value_frame(const std::string& name) const;
    // True if the result NAME of a resolution is a local reference in a cycle.
    bool selects_hidden_global(const std::string& name) const {
        return is_local_variable(name) && find_value_frame(name) == local_variable_stack.size();
    }
    std::uint16_t attributes_for_frame(const std::string& name, size_t frame) const;
    DisplayState display_state(const std::string& name, size_t frame) const;
    std::string transform_scalar(const std::string& name, size_t frame, const std::string& current,
                                 const std::string& value, bool append);
    std::string transform_assigned_value(const std::string& name, size_t frame,
                                         const std::string& current, const std::string& value,
                                         bool append, std::optional<double>* scalar = nullptr,
                                         int* literal_base = nullptr) const;
    bool remove_array_binding(const std::string& name, size_t frame);
    void reset_parameter_attributes(const std::string& name, size_t frame,
                                    bool keep_unique = false);
    std::string format_display_value(const std::string& name, size_t frame, std::string value,
                                     bool padding) const;
    void store_global_scalar(const std::string& name, const std::string& value,
                             bool append = false);
    bool is_dynamic_scalar(std::string_view name) const;
    // True for LINENO while the name has its special meaning.
    bool is_line_number(std::string_view name) const;
    std::uint32_t next_random() const;
    bool is_dynamic_array(std::string_view name) const;
    const DialectArrayWriter* dynamic_array_writer(std::string_view name) const;
    std::optional<std::string> read_dynamic_scalar(std::string_view name) const;
    std::vector<std::string> read_dynamic_array(std::string_view name) const;
    bool assign_scalar_in_frame(const std::string& name, const std::string& value, bool append,
                                size_t frame);

    IndexedArray* get_local_array(const std::string& name);
    const IndexedArray* get_local_array(const std::string& name) const;
    IndexedArray* get_global_array(const std::string& name);
    const IndexedArray* get_global_array(const std::string& name) const;
    AssociativeArray* get_local_associative_array(const std::string& name);
    const AssociativeArray* get_local_associative_array(const std::string& name) const;
    AssociativeArray* get_global_associative_array(const std::string& name);
    const AssociativeArray* get_global_associative_array(const std::string& name) const;

    // FRAME owns the reference. The frame after the last local frame selects the globals.
    bool set_nameref_in_frame(const std::string& name, const std::string& target, size_t frame);
    bool assign_scalar_value(const std::string& name, const std::string& value, bool append,
                             bool local_scope);
    IndexedArray& prepare_indexed_array(const std::string& name, bool local_scope,
                                        bool keep_existing_values);
    bool assign_array_element_value(const std::string& name, const std::string& index_expr,
                                    const std::string& value, bool append, bool local_scope,
                                    bool expand_subscript = true);
    bool assign_parameter_range(const std::string& name, std::string_view subscript,
                                const std::vector<ArrayElement>& elements, bool append,
                                bool local_scope, bool unset = false);
    void assign_indexed_elements(const std::string& name, size_t frame, IndexedArray& array,
                                 const std::vector<ArrayElement>& elements);
    void normalize_unique_indexed_array(const std::string& name, size_t frame,
                                        IndexedArray& array) const;
    void assign_associative_elements(const std::string& name, size_t frame, AssociativeArray& array,
                                     const AssociativeArray& old_map,
                                     const std::vector<ArrayElement>& elements);
    void set_unassigned_attribute(const std::string& name, size_t frame, bool enable);
    std::string normalize_associative_key(std::string_view key, bool expand = true) const;
    bool has_global_scalar_binding(const std::string& name) const;
    // A new local variable is exported when the variable that it hides is exported.
    void inherit_export(const std::string& name);
    void save_local_getopts_pos(const std::string& name);
    bool is_exported_local(const std::string& name, size_t frame) const;
    void record_array_write(const std::string& name, size_t frame);
    void unexport_local(const std::string& name, size_t frame);
    void remove_global_scalar_binding(const std::string& name);
    // An array keeps the export mark of the scalar that it replaces.
    void replace_global_scalar_with_array(const std::string& name);

    std::string get_special_variable(const std::string& var_name) const;
};

#endif  // CJSH_CORE_SRC_INTERPRETER_VARIABLE_MANAGER_H
