/*
  tree_parameter_expansion.cpp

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

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstddef>
#include <cstdlib>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

#include "arithmetic_evaluator.h"
#include "dialect_expansion.h"
#include "dialect_syntax.h"
#include "expansion_engine.h"
#include "flags.h"
#include "grammar_rules.h"
#include "interpreter.h"
#include "interpreter_error.h"
#include "parameter_expansion_evaluator.h"
#include "parameter_utils.h"
#include "parser_utils.h"
#include "pattern_matcher.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"
#include "string_utils.h"
#include "syntax_parser.h"
#include "syntax_tree.h"
#include "tree_executor_internal.h"
#include "variable_manager.h"

using namespace cjsh::tree_detail;

namespace {
bool has_parameter_modifier(std::string_view operation) {
    const auto* expansion = config::active_profile().expansion;
    return expansion && expansion->is_modifier(operation);
}

std::string_view search_flags(std::string_view key) {
    const auto* expansion = config::active_profile().expansion;
    return expansion ? expansion->search_flags(key) : std::string_view{};
}

std::vector<std::string> search_values(const VariableManager& variables,
                                       const PatternMatcher& matcher,
                                       const ShellScriptInterpreter::ArrayFields& array,
                                       std::string_view key,
                                       std::optional<size_t>* position = nullptr,
                                       const std::vector<std::string>* nested = nullptr,
                                       bool nested_array = false) {
    return config::active_profile().expansion->search(variables, matcher, array, key, position,
                                                      nested, nested_array);
}

// True when the text ends at POS or an operation of a native ${parameter} starts there.
bool parameter_operation_at(std::string_view expr, size_t pos) {
    if (pos == expr.size()) {
        return true;
    }
    if (expr[pos] == '@') {
        return config::dialect_policy().expansion.parameter_transforms && pos + 2 == expr.size() &&
               std::string_view("UuLQEPAKak").find(expr[pos + 1]) != std::string_view::npos;
    }
    if (expr[pos] == ':') {
        return pos + 1 < expr.size();
    }
    if (config::active_profile().expansion &&
        std::string_view("^,~").find(expr[pos]) != std::string_view::npos) {
        return false;
    }
    return std::string_view("#%/^,~-=?+").find(expr[pos]) != std::string_view::npos;
}

// The end of the parameter in the text of a native ${expression}. SUBSCRIPT_END is the
// offset after a subscript, or npos without a valid one. Throws when the text is not a
// parameter with an optional prefix and an optional operation.
size_t parameter_end(std::string_view expr, size_t subscript_end) {
    // Returns BEGIN when no parameter starts there.
    const auto name_end = [&](size_t begin, std::string_view special) {
        size_t end = begin;
        if (end < expr.size() && is_valid_identifier_start(expr[end])) {
            while (end < expr.size() && is_valid_identifier_char(expr[end])) {
                ++end;
            }
            if (end < expr.size() && expr[end] == '[') {
                return subscript_end;
            }
            return end;
        }
        while (end < expr.size() && std::isdigit(static_cast<unsigned char>(expr[end])) != 0) {
            ++end;
        }
        const bool symbol =
            end == begin && end < expr.size() && special.find(expr[end]) != std::string_view::npos;
        return symbol ? end + 1 : end;
    };
    size_t end = 0;
    if (expr.size() > 1 && expr.front() == '#') {
        // ${#name} is a length. ${#%word} applies an operation to $#.
        if (name_end(1, "@*#?$!-") == expr.size()) {
            return expr.size();
        }
        const bool no_operand =
            expr.size() == 2 && std::string_view("%=+/").find(expr[1]) != std::string_view::npos;
        end = no_operand ? std::string_view::npos : 1;
    } else if (expr.size() > 1 && expr.front() == '!') {
        // ${!name} is indirect, and ${!name*} lists names. ${!-word} applies an operation to $!.
        end = name_end(1, "@*#?");
        if (end + 1 == expr.size() && (expr[end] == '*' || expr[end] == '@') &&
            is_valid_identifier(expr.substr(1, end - 1))) {
            return end;
        }
    } else {
        end = name_end(0, "@*#?$!-");
    }
    if (end == 0 || end == std::string_view::npos || !parameter_operation_at(expr, end)) {
        if (config::active_profile().expansion) {
            throw InterpreterError("${" + std::string(expr) + "}: bad substitution",
                                   InterpreterError::Kind::InputAbort);
        }
        // Bash also ends the shell for an unknown transformation.
        const bool transformation = end < expr.size() && end > 0 && expr[end] == '@';
        throw InterpreterError(
            (transformation ? "parameter expansion error: ${" : "${") + std::string(expr) +
                "}: bad substitution",
            transformation ? InterpreterError::Kind::Parameter : InterpreterError::Kind::ListAbort);
    }
    return end;
}

std::optional<ArrayFields> array_fields(std::string_view text) {
    if (parameter_open_brace(text) == std::string_view::npos && !config::uses_one_based_arrays()) {
        return std::nullopt;
    }
    std::string_view expr = parameter_name(text);
    if (config::active_profile().expansion && !expr.empty() && expr.front() == '!') {
        return std::nullopt;
    }
    // POSIX mode has no arrays. It applies only a pattern removal to each positional
    // parameter, as Bash and yash do.
    const bool posix = config::is_posix_mode();
    if (expr.size() > 1 && (expr.front() == '@' || expr.front() == '*') &&
        parameter_operation_at(expr, 1) && (!posix || expr[1] == '%' || expr[1] == '#')) {
        return ArrayFields{std::string(expr.substr(0, 1)), false, expr.front() == '*',
                           expr.substr(1), false};
    }
    if (posix) {
        return std::nullopt;
    }
    if (expr.size() >= 3 && expr.front() == '!' && (expr.back() == '@' || expr.back() == '*') &&
        expr.find('[') == std::string_view::npos) {
        const std::string_view prefix = expr.substr(1, expr.size() - 2);
        if (is_valid_identifier(prefix)) {
            return ArrayFields{std::string(prefix), false, expr.back() == '*', {}, true};
        }
    }
    const bool keys = !expr.empty() && expr.front() == '!';
    if (keys) {
        expr.remove_prefix(1);
    }
    const size_t bracket = expr.find('[');
    if (bracket == std::string_view::npos ||
        (expr.substr(bracket, 3) != "[@]" && expr.substr(bracket, 3) != "[*]")) {
        return std::nullopt;
    }
    const auto operation = expr.substr(bracket + 3);

    if (!operation.empty() && (keys || !parameter_operation_at(operation, 0))) {
        return std::nullopt;
    }
    const std::string name(expr.substr(0, bracket));
    if (!is_valid_identifier(name)) {
        return std::nullopt;
    }
    return ArrayFields{name, keys, expr[bracket + 1] == '*', operation, false};
}

// The array for a parameter name that a variable holds: @, *, name[@], or name[*].
std::optional<ArrayFields> named_array_fields(const std::string& name, std::string_view operation) {
    if (name == "@" || name == "*") {
        return ArrayFields{name, false, name == "*", operation, false};
    }
    if (name.size() < 4) {
        return std::nullopt;
    }
    const std::string_view tail = std::string_view(name).substr(name.size() - 3);
    const std::string base = name.substr(0, name.size() - 3);
    if ((tail != "[@]" && tail != "[*]") || !is_valid_identifier(base)) {
        return std::nullopt;
    }
    return ArrayFields{base, false, tail[1] == '*', operation, false};
}

size_t arithmetic_slice_separator(std::string_view source) {
    int depth = 0;
    int conditions = 0;
    for (size_t i = 0; i < source.size(); ++i) {
        switch (source[i]) {
            case '(':
                ++depth;
                break;
            case ')':
                --depth;
                break;
            case '?':
                if (depth == 0) {
                    ++conditions;
                }
                break;
            case ':':
                if (depth == 0 && conditions-- == 0) {
                    return i;
                }
                break;
        }
    }
    return std::string_view::npos;
}

std::string parameter_slice_suffix(ShellScriptInterpreter& interpreter, std::string_view numbers) {
    const size_t colon = arithmetic_slice_separator(numbers);
    std::string suffix =
        ": " + std::to_string(interpreter.evaluate_arithmetic_expression(numbers.substr(0, colon)));
    if (colon != std::string::npos) {
        suffix += ":" + std::to_string(
                            interpreter.evaluate_arithmetic_expression(numbers.substr(colon + 1)));
    }
    return suffix;
}

std::optional<syntax::Span> subscript_span(const syntax::WordPart& part, std::string_view source,
                                           size_t begin) {
    const auto& children = part.parts();
    auto child = std::find_if(children.begin(), children.end(),
                              [begin](const auto& item) { return item.span.begin >= begin; });
    int depth = 1;
    for (size_t pos = begin; pos < part.span.end; ++pos) {
        if (child != children.end() && pos == child->span.begin) {
            pos = child->span.end - 1;
            ++child;
        } else if (source[pos] == '\\') {
            ++pos;
        } else if (source[pos] == '[') {
            ++depth;
        } else if (source[pos] == ']' && --depth == 0) {
            return syntax::Span{begin, pos};
        }
    }
    return std::nullopt;
}

// Locate the subscript before evaluating it. Its value can contain operator characters.
std::optional<syntax::Span> parameter_subscript(const syntax::WordPart& part,
                                                std::string_view source) {
    const auto text = source.substr(part.span.begin, part.span.end - part.span.begin);
    const bool braced = parameter_open_brace(text) != std::string_view::npos;
    if (config::is_posix_mode() || (!braced && !config::active_profile().expansion)) {
        return std::nullopt;
    }
    auto expr = parameter_name(text);
    if (!expr.empty() && !(config::active_profile().expansion && expr.substr(1, 1) == "[") &&
        (expr.front() == '#' || expr.front() == '!' ||
         (config::active_profile().expansion && expr.front() == '+'))) {
        expr.remove_prefix(1);
    }
    if (config::active_profile().expansion) {
        if (!syntax::parameter_flags(expr).empty() &&
            (expr.substr(0, 1) == "#" || expr.substr(0, 1) == "+")) {
            expr.remove_prefix(1);
        }
        expr.remove_prefix(syntax::parameter_prefix(expr).size);
    }
    const bool nested =
        config::active_profile().expansion && !part.parts().empty() && expr.substr(0, 1) == "$" &&
        part.parts().front().span.begin == static_cast<size_t>(expr.data() - source.data());
    if (nested) {
        const auto& inner = part.parts().front().span;
        expr.remove_prefix(inner.end - inner.begin);
    }
    const size_t open = expr.find('[');
    const auto name = expr.substr(0, open);
    const bool zsh_parameter = (config::active_profile().expansion != nullptr) &&
                               (name == "@" || is_plain_parameter(name));
    if (open == std::string_view::npos ||
        (!zsh_parameter && (!nested || open != 0) && !is_valid_identifier(name))) {
        return std::nullopt;
    }
    const size_t begin = static_cast<size_t>(expr.data() - source.data()) + open + 1;
    return subscript_span(part, source, begin);
}

// The offset in the text of a ${expression} where its operation starts. TEXT is the source
// of the part without line continuations.
size_t operation_offset(const syntax::WordPart& part, std::string_view source,
                        std::string_view text) {
    if (config::is_posix_mode()) {
        return posix_parameter_name_end(parameter_name(text));
    }
    size_t subscript_end = std::string_view::npos;
    // An empty subscript is not valid.
    if (const auto index = parameter_subscript(part, source); index && index->begin < index->end) {
        subscript_end = index->end + 1 - part.span.begin;
        const auto raw = source.substr(part.span.begin, part.span.end - part.span.begin);
        if (const auto joined = joined_parameter_source(raw)) {
            const auto& offsets = joined->raw_offsets;
            subscript_end = static_cast<size_t>(
                std::lower_bound(offsets.begin(), offsets.end(), subscript_end) - offsets.begin());
        }
        const auto brace = parameter_open_brace(text);
        subscript_end -= brace == std::string_view::npos ? 1 : brace + 1;
    }
    const auto expr = parameter_name(text);
    const size_t prefix =
        (config::active_profile().expansion != nullptr) ? syntax::parameter_prefix(expr).size : 0;
    return parameter_end(expr.substr(prefix), subscript_end == std::string_view::npos
                                                  ? subscript_end
                                                  : subscript_end - prefix);
}

// The span of the last SIZE characters of the text in ${expression}. SIZE does not count a
// line continuation.
syntax::Span operand_span(const syntax::WordPart& part, std::string_view source, size_t size) {
    const auto text = source.substr(part.span.begin, part.span.end - part.span.begin);
    const auto joined = joined_parameter_source(text);
    const size_t offset = (joined ? joined->text.size() : text.size()) - 1 - size;
    return {part.span.begin + (joined ? joined->raw_offset(offset) : offset), part.span.end - 1};
}

// Zsh accepts modifiers after either slice bound. Keep them out of arithmetic evaluation.
std::string_view zsh_slice_modifiers(std::string_view operation) {
    if (!config::active_profile().expansion || operation.empty() || operation.front() != ':' ||
        !is_array_transform(operation) || has_parameter_modifier(operation)) {
        return {};
    }
    for (int field = 0; field < 2; ++field) {
        operation.remove_prefix(1);
        const size_t separator = arithmetic_slice_separator(operation);
        if (separator == std::string_view::npos) {
            return {};
        }
        operation.remove_prefix(separator);
        if (has_parameter_modifier(operation)) {
            return operation;
        }
    }
    return {};
}

syntax::Span slice_span(const syntax::WordPart& part, std::string_view source,
                        std::string_view operation) {
    auto span = operand_span(part, source, operation.size() - 1);
    if (const auto modifiers = zsh_slice_modifiers(operation); !modifiers.empty()) {
        span.end = operand_span(part, source, modifiers.size()).begin;
    }
    return span;
}

// The parsed form of name[subscript] from the value of a variable.
struct ElementReference {
    std::string source;
    syntax::Word word;
    syntax::Span subscript;

    const syntax::WordPart& part() const {
        return word.parts.front();
    }
};

// Returns std::nullopt for text that is not a name with one complete subscript.
std::optional<ElementReference> parse_element_reference(std::string_view text) {
    if (!is_valid_identifier(text.substr(0, text.find('[')))) {
        return std::nullopt;
    }
    ElementReference reference;
    reference.source = "${" + std::string(text) + "}";
    try {
        syntax::Parser reader(reference.source,
                              syntax::with_runtime_extensions(syntax::current_grammar_rules()));
        reference.word = reader.here_document_word();
    } catch (const syntax::SyntaxError&) {
        return std::nullopt;
    }
    if (reference.word.parts.size() != 1 ||
        reference.part().kind != syntax::WordPartKind::Parameter) {
        return std::nullopt;
    }
    const auto index = parameter_subscript(reference.part(), reference.source);
    if (!index || index->begin == index->end || index->end + 2 != reference.source.size()) {
        return std::nullopt;
    }
    reference.subscript = *index;
    return reference;
}

bool contains_command(const syntax::WordPart& part) {
    return part.kind == syntax::WordPartKind::CommandSubstitution ||
           part.kind == syntax::WordPartKind::Backquote ||
           part.kind == syntax::WordPartKind::ProcessSubstitution ||
           std::any_of(part.parts().begin(), part.parts().end(), contains_command);
}

bool is_plain_ascii_literal_pattern(std::string_view text) {
    if (syntax::may_have_extended_pattern(text)) {
        return false;
    }
    return std::all_of(text.begin(), text.end(), [](char ch) {
        const unsigned char uc = static_cast<unsigned char>(ch);
        return uc != 0 && uc < 128 && ch != '*' && ch != '?' && ch != '[' && ch != '\\' &&
               ch != '"' && ch != '\'' && ch != '(' && ch != ')' && ch != '|' && ch != '$' &&
               ch != '`' && ch != '~';
    });
}

bool is_ascii_byte_safe(std::string_view text) {
    if (MB_CUR_MAX == 1) {
        return true;
    }
    return std::all_of(text.begin(), text.end(),
                       [](char ch) { return ch != '\0' && static_cast<unsigned char>(ch) < 128; });
}

}  // namespace

namespace cjsh::tree_detail {

syntax::ParameterPrefix expansion_prefix(std::string_view name) {
    (void)syntax::parameter_flags(name);
    return syntax::parameter_prefix(name);
}

std::optional<JoinedParameterSource> joined_parameter_source(std::string_view text) {
    if (text.find("\\\n") == std::string_view::npos) {
        return std::nullopt;
    }
    JoinedParameterSource joined;
    joined.text.reserve(text.size());
    joined.raw_offsets.reserve(text.size() + 1);
    char quote = '\0';
    bool removed = false;
    for (size_t i = 0; i < text.size(); ++i) {
        const char ch = text[i];
        if (ch == '\\' && i + 1 < text.size()) {
            if (text[i + 1] == '\n' && quote != '\'') {
                ++i;
                removed = true;
                continue;
            }
            if (quote != '\'' && (quote != '"' || std::string_view("$`\\\"").find(text[i + 1]) !=
                                                      std::string_view::npos)) {
                joined.raw_offsets.push_back(i);
                joined.text += text[i];
                joined.raw_offsets.push_back(i + 1);
                joined.text += text[i + 1];
                ++i;
                continue;
            }
        }
        if (quote == '\0' && (ch == '\'' || ch == '"')) {
            quote = ch;
        } else if (quote == ch) {
            quote = '\0';
        }
        joined.raw_offsets.push_back(i);
        joined.text += ch;
    }
    if (!removed) {
        return std::nullopt;
    }
    joined.raw_offsets.push_back(text.size());
    return joined;
}

std::optional<ArrayFields> nameref_array_fields(const VariableManager& variables,
                                                std::string_view name) {
    if (!variables.has_any_nameref() || !is_valid_identifier(name)) {
        return std::nullopt;
    }
    const std::string name_str(name);
    if (!variables.is_nameref(name_str)) {
        return std::nullopt;
    }
    const std::string target = variables.resolve_nameref_reference(name_str);
    return target.size() < 4 ? std::nullopt : named_array_fields(target, {});
}

// POSIX mode expands a test of $@ or $*, such as ${@-word}, as one text. That text cannot
// give one field for each of two or more positional parameters, as Bash does.
std::optional<ArrayFields> posix_positional_test_fields(std::string_view text) {
    const size_t minimum = config::dialect_policy().expansion.split_positional_separately ? 1 : 2;
    if (!config::is_posix_mode() || flags::get_positional_parameter_count() < minimum ||
        parameter_open_brace(text) == std::string_view::npos) {
        return std::nullopt;
    }
    const std::string_view expr = parameter_name(text);
    if (expr.size() < 2 || (expr.front() != '@' && expr.front() != '*') ||
        is_array_transform(expr.substr(1))) {
        return std::nullopt;
    }
    return ArrayFields{std::string(expr.substr(0, 1)), false, expr.front() == '*', expr.substr(1),
                       false};
}

// A slice whose offset and length cannot assign a variable or run a command. Such a
// slice reads only the elements that it selects, so its callers skip array_values.
// Other slices copy the values first and evaluate the offset and length after that.
bool is_array_slice(std::string_view operation) {
    if (config::active_profile().expansion && operation.substr(0, 2) == ":#") {
        return false;
    }
    if (!is_array_transform(operation) || operation.front() != ':' ||
        has_parameter_modifier(operation)) {
        return false;
    }
    for (size_t i = 0; i < operation.size(); ++i) {
        const char ch = operation[i];
        const char next = i + 1 < operation.size() ? operation[i + 1] : '\0';
        if (ch == '=' || ch == '`' || ((ch == '+' || ch == '-') && next == ch) ||
            (ch == '$' && next == '(' && operation.substr(i, 3) != "$((")) {
            return false;
        }
    }
    return true;
}

bool parameter_is_set(std::string_view name) {
    if (name == "@" || name == "*" ||
        name.size() == 1 &&
            std::string_view("?#$-0").find(name.front()) != std::string_view::npos) {
        return true;
    }
    bool set = false;
    if (name == "!") {
        set = !parameter_utils::get_special_parameter_value("!", shell.get()).empty();
    } else if (std::all_of(name.begin(), name.end(), [](char ch) {
                   return std::isdigit(static_cast<unsigned char>(ch)) != 0;
               })) {
        // an index too large to parse is unset, and so is ${00}, which expands to nothing.
        size_t index = 0;
        const auto parsed = std::from_chars(name.data(), name.data() + name.size(), index);
        set = parsed.ec == std::errc() && index >= 1 &&
              index <= flags::get_positional_parameter_count();
    } else {
        set = cjsh_env::shell_variable_is_set(std::string(name));
    }
    // The variable manager knows if PPID, OPTIND, or LINENO is set.
    return set ||
           (name != "PPID" && name != "OPTIND" && name != "LINENO" && is_dynamic_parameter(name));
}

// With set -u, an unset parameter is an error that ends a non-interactive shell.
void check_parameter_set(std::string_view name) {
    if (shell->get_shell_option(ShellOption::Nounset) && !parameter_is_set(name)) {
        throw InterpreterError(std::string(name) + ": parameter not set",
                               InterpreterError::Kind::Nounset);
    }
}

}  // namespace cjsh::tree_detail

std::string ShellScriptInterpreter::expand_tree_parameter(
    const syntax::WordPart& part, std::string_view source, bool quoted,
    const std::function<void(const syntax::Word&, const std::optional<std::string>&)>& emit_default,
    std::vector<std::string>* elements, const IndirectParameter* parameter) {
    const auto text = source.substr(part.span.begin, part.span.end - part.span.begin);
    const auto joined = joined_parameter_source(text);
    const std::string_view logical_text = joined ? std::string_view(joined->text) : text;
    const size_t brace = parameter_open_brace(logical_text);
    auto expr = parameter_name(logical_text);
    const size_t split_prefix =
        (config::active_profile().expansion != nullptr) ? syntax::parameter_prefix(expr).size : 0;
    expr.remove_prefix(split_prefix);
    const size_t expression_begin =
        (brace == std::string_view::npos ? 1 : brace + 1) + split_prefix;
    const auto raw_offset = [&](size_t logical_offset) {
        return part.span.begin + (joined ? joined->raw_offset(logical_offset) : logical_offset);
    };

    if (const auto* terminal = std::get_if<syntax::WordPart::TerminalParameter>(&part.payload)) {
        const auto name = terminal->name;
        auto value = expand_parameter_expression(
            std::string(source.substr(name.begin, name.end - name.begin)));
        value += expand_parameter_operand(part, source, quoted, terminal->operand, {});
        return value;
    }

    if (config::active_profile().expansion && !expr.empty()) {
        if (expr.front() == '+' && expr.size() > 1) {
            const auto target = expr.substr(1);
            const auto open = target.find('[');
            const std::string name(target.substr(0, open));
            const bool array = variable_manager.is_indexed_array(name) ||
                               variable_manager.is_associative_array(name);
            if (open == std::string_view::npos) {
                const auto end = target.find_first_of(":-+=?");
                if (end != std::string_view::npos && is_valid_identifier(target.substr(0, end))) {
                    return expand_parameter_expression(
                        name,
                        [&](const std::string& operand) {
                            return expand_parameter_operand(
                                part, source, quoted, operand_span(part, source, operand.size()),
                                emit_default);
                        },
                        end);
                }
                if (!is_valid_identifier(name) &&
                    name.find_first_not_of("0123456789") != std::string::npos) {
                    throw InterpreterError("bad substitution", InterpreterError::Kind::Parameter);
                }
                return array || variable_manager.variable_is_set(name) ? "1" : "0";
            }
            const auto subscript = parameter_subscript(part, source);
            if (subscript && !name.empty() &&
                name.find_first_not_of("0123456789") == std::string::npos) {
                return variable_manager.variable_is_set(name) ? "1" : "0";
            }
            if (!subscript || !is_valid_identifier(name) || target.back() != ']') {
                throw InterpreterError("bad substitution", InterpreterError::Kind::Parameter);
            }
            auto key = expand_parameter_operand(part, source, true, *subscript, {});
            const auto raw_key = source.substr(subscript->begin, subscript->end - subscript->begin);
            if (variable_manager.is_associative_array(name)) {
                key = config::active_profile().expansion->key(raw_key, std::move(key));
            }
            if (key == "@" || key == "*") {
                return array || variable_manager.variable_is_set(name) ? "1" : "0";
            }
            if (!search_flags(raw_key).empty() && !search_flags(key).empty()) {
                return search_values(variable_manager, pattern_matcher,
                                     {name, false, false, {}, false}, key)
                               .empty()
                           ? "0"
                           : "1";
            }
            if (!array || variable_manager.is_associative_array(name)) {
                return variable_manager.variable_is_set(name + "[" + key + "]") ? "1" : "0";
            }
            if (key.find(',') != std::string::npos) {
                return "1";
            }
            const auto index = evaluate_subscript(key);
            const bool zero_based =
                !config::uses_one_based_arrays() ||
                (index == 0 && shell->get_shell_option(ShellOption::KshZeroSubscript));
            const auto size =
                static_cast<long long>(variable_manager.get_array_length(name + "[@]").value_or(0));
            const auto offset = index < 0 ? size + index : index - (zero_based ? 0 : 1);
            return offset >= 0 && offset < size ? "1" : "0";
        }
        auto indirect = expr;
        if (syntax::parameter_flags(indirect) == "P") {
            const auto op = indirect.find_first_of(":-+=?");
            const auto target = indirect.substr(0, op);
            if (is_valid_identifier(target)) {
                check_parameter_set(target);
                const auto name = variable_manager.get_variable_value(std::string(target));
                if (op == std::string_view::npos) {
                    return name.empty() ? std::string{} : variable_manager.get_variable_value(name);
                }
                if (!is_valid_identifier(name)) {
                    throw InterpreterError("invalid indirect parameter name",
                                           InterpreterError::Kind::Parameter);
                }
                return expand_parameter_expression(
                    name + std::string(indirect.substr(op)),
                    [&](const std::string& operand) {
                        return expand_parameter_operand(
                            part, source, quoted, operand_span(part, source, operand.size()), {});
                    },
                    name.size());
            }
        }
        if (expr.front() == '#' && is_valid_identifier(expr.substr(1))) {
            const std::string name(expr.substr(1));
            if (variable_manager.is_indexed_array(name) ||
                variable_manager.is_associative_array(name)) {
                if (shell->get_shell_option(ShellOption::KshArrays)) {
                    const auto value = variable_manager.get_variable_value(name);
                    return std::to_string(string_utils::character_offsets(value).size() - 1);
                }
                return std::to_string(variable_manager.get_array_length(name + "[@]").value_or(0));
            }
        }
        const auto open = expr.find('[');
        if (open != std::string_view::npos && brace == std::string_view::npos &&
            shell->get_shell_option(ShellOption::KshArrays) &&
            is_valid_identifier(expr.substr(0, open))) {
            const std::string name(expr.substr(0, open));
            check_parameter_set(name);
            return variable_manager.get_variable_value(name) + std::string(expr.substr(open));
        }
        const auto colon = expr.find(':');
        if (colon != std::string_view::npos && colon != 0 &&
            (is_valid_identifier(expr.substr(0, colon)) ||
             expr.substr(0, colon).find_first_not_of("0123456789") == std::string_view::npos) &&
            has_parameter_modifier(expr.substr(colon))) {
            const std::string name(expr.substr(0, colon));
            check_parameter_set(name);
            return ExpansionEngine::apply_modifiers(variable_manager.get_variable_value(name),
                                                    expr.substr(colon));
        }
    }
    // Fast path for ${#identifier}: read scalar length without evaluator setup.
    // No fast path calls EMIT_DEFAULT, because no operation here selects its operand.
    if (elements == nullptr &&
        (brace != std::string_view::npos || config::active_profile().expansion) &&
        part.parts().empty() && expr.size() > 1 && expr[0] == '#' &&
        is_valid_identifier(expr.substr(1))) {
        const std::string name(expr.substr(1));
        // Each other name goes to the general expansion. A name reference can name an array.
        if (const auto lookup = variable_manager.find_plain_scalar_ptr(name); lookup.resolved) {
            if (lookup.value == nullptr) {
                if (shell && shell->get_shell_option(ShellOption::Nounset)) {
                    throw InterpreterError(name + ": parameter not set",
                                           InterpreterError::Kind::Nounset);
                }
                return "0";
            }
            const size_t length = config::dialect_policy().expansion.byte_strings
                                      ? lookup.value->size()
                                      : string_utils::character_count(*lookup.value);
            char buffer[32];
            const auto [ptr, ec] = std::to_chars(buffer, buffer + sizeof(buffer), length);
            return ec == std::errc{} ? std::string(buffer, static_cast<size_t>(ptr - buffer))
                                     : std::to_string(length);
        }
    }
    // A missing parameter can suppress both the pattern and its split region.
    if (config::dialect_policy().expansion.skip_unset_patterns && elements == nullptr &&
        brace != std::string_view::npos) {
        const auto end = operation_offset(part, source, logical_text);
        if (end < expr.size() && (expr[end] == '#' || expr[end] == '%') &&
            !parameter_is_set(expr.substr(0, end))) {
            check_parameter_set(expr.substr(0, end));
            if (!quoted && emit_default) {
                emit_default({}, std::nullopt);
            }
            return {};
        }
    }
    // Fast path for simple prefix/suffix strip and literal global/first substitution
    // without allocating std::function wrappers or copying the variable value.
    if (elements == nullptr && !joined && brace != std::string_view::npos && !expr.empty() &&
        is_valid_identifier_start(expr[0])) {
        size_t id_end = 1;
        while (id_end < expr.size() && is_valid_identifier_char(expr[id_end])) {
            ++id_end;
        }
        const std::string_view var_view = expr.substr(0, id_end);
        if (id_end < expr.size() && !is_dynamic_parameter(var_view)) {
            const char op0 = expr[id_end];
            const char op1 = (id_end + 1 < expr.size()) ? expr[id_end + 1] : '\0';
            if ((op0 == '#' || op0 == '%') && part.parts().empty()) {
                const bool longest = (op1 == op0);
                const std::string_view pat = expr.substr(id_end + (longest ? 2 : 1));
                const bool simple_lit = !pat.empty() && is_plain_ascii_literal_pattern(pat);
                const bool star_prefix = op0 == '#' && pat.size() > 1 && pat.front() == '*' &&
                                         is_plain_ascii_literal_pattern(pat.substr(1));
                const bool star_suffix =
                    op0 == '%' && pat.size() > 1 && pat.back() == '*' &&
                    is_plain_ascii_literal_pattern(pat.substr(0, pat.size() - 1));
                if (simple_lit || star_prefix || star_suffix) {
                    const std::string name(var_view);
                    const auto lookup = variable_manager.find_plain_scalar_ptr(name);
                    if (lookup.resolved) {
                        if (lookup.value == nullptr) {
                            if (shell && shell->get_shell_option(ShellOption::Nounset)) {
                                throw InterpreterError(
                                    "parameter expansion error: " + name + ": parameter not set",
                                    InterpreterError::Kind::Nounset);
                            }
                            return {};
                        }
                        const std::string& val = *lookup.value;
                        if (val.empty()) {
                            return {};
                        }
                        if (is_ascii_byte_safe(val)) {
                            if (op0 == '#') {
                                if (simple_lit) {
                                    return val.compare(0, pat.size(), pat) == 0
                                               ? val.substr(pat.size())
                                               : val;
                                }
                                const std::string_view tail = pat.substr(1);
                                const size_t hit = longest ? val.rfind(tail) : val.find(tail);
                                return hit == std::string::npos ? val
                                                                : val.substr(hit + tail.size());
                            }
                            if (simple_lit) {
                                return (pat.size() <= val.size() &&
                                        val.compare(val.size() - pat.size(), pat.size(), pat) == 0)
                                           ? val.substr(0, val.size() - pat.size())
                                           : val;
                            }
                            const std::string_view head = pat.substr(0, pat.size() - 1);
                            const size_t hit = longest ? val.find(head) : val.rfind(head);
                            return hit == std::string::npos ? val : val.substr(0, hit);
                        }
                    }
                }
            } else if (op0 == '/' && !config::is_posix_mode() &&
                       !config::active_profile().expansion &&
                       !(shell && shell->get_shell_option(ShellOption::Nocasematch))) {
                // The general expansion handles the nocasematch option and & in a replacement.
                const bool global = (op1 == '/');
                const std::string_view rest = expr.substr(id_end + (global ? 2 : 1));
                if (part.parts().empty() && !rest.empty() &&
                    (global || (rest[0] != '#' && rest[0] != '%'))) {
                    // Handle plain literal or single escaped slash (e.g. ${s//\//_}).
                    std::string pat_buf;
                    std::string_view pat_view;
                    std::string_view rep_view;
                    bool handled = false;
                    if (rest.size() >= 3 && rest[0] == '\\' && rest[1] == '/' && rest[2] == '/') {
                        pat_view = "/";
                        rep_view = rest.substr(3);
                        handled = is_plain_ascii_literal_pattern(rep_view);
                    } else if (const size_t slash = rest.find('/');
                               slash != std::string_view::npos && slash > 0) {
                        pat_view = rest.substr(0, slash);
                        rep_view = rest.substr(slash + 1);
                        handled = is_plain_ascii_literal_pattern(pat_view) &&
                                  is_plain_ascii_literal_pattern(rep_view);
                    }
                    if (handled && rep_view.find('&') == std::string_view::npos) {
                        const std::string name(var_view);
                        const auto lookup = variable_manager.find_plain_scalar_ptr(name);
                        if (lookup.resolved) {
                            if (lookup.value == nullptr) {
                                if (shell && shell->get_shell_option(ShellOption::Nounset)) {
                                    throw InterpreterError("parameter expansion error: " + name +
                                                               ": parameter not set",
                                                           InterpreterError::Kind::Nounset);
                                }
                                return {};
                            }
                            if (lookup.value->empty()) {
                                return {};
                            }
                            const std::string& val = *lookup.value;
                            if (global && pat_view.size() == 1 && rep_view.size() <= 1) {
                                const char target = pat_view[0];
                                const size_t first = val.find(target);
                                if (first == std::string::npos) {
                                    return val;
                                }
                                if (rep_view.empty()) {
                                    std::string filtered;
                                    filtered.reserve(val.size());
                                    filtered.append(val, 0, first);
                                    for (size_t i = first + 1; i < val.size(); ++i) {
                                        if (val[i] != target) {
                                            filtered.push_back(val[i]);
                                        }
                                    }
                                    return filtered;
                                }
                                std::string replaced = val;
                                const char rep_ch = rep_view[0];
                                for (size_t i = first; i < replaced.size(); ++i) {
                                    if (replaced[i] == target) {
                                        replaced[i] = rep_ch;
                                    }
                                }
                                return replaced;
                            }
                            size_t hit = val.find(pat_view);
                            if (hit == std::string::npos) {
                                return val;
                            }
                            std::string out_val;
                            out_val.reserve(val.size() + rep_view.size());
                            size_t cursor = 0;
                            do {
                                out_val.append(val, cursor, hit - cursor);
                                out_val.append(rep_view);
                                cursor = hit + pat_view.size();
                                if (!global) {
                                    break;
                                }
                                hit = val.find(pat_view, cursor);
                            } while (hit != std::string::npos);
                            out_val.append(val, cursor, std::string::npos);
                            return out_val;
                        }
                    }
                } else if (global && part.parts().size() == 1 && rest.size() >= 3 &&
                           rest.front() == '$' && rest.back() == '/') {
                    // Fast path for ${var//$pat/} where pat is a plain scalar (e.g.
                    // vampire_numbers).
                    const std::string_view pat_var = rest.substr(1, rest.size() - 2);
                    if (is_valid_identifier(pat_var) && !is_dynamic_parameter(pat_var)) {
                        const std::string pat_name(pat_var);
                        const auto pat_lookup = variable_manager.find_plain_scalar_ptr(pat_name);
                        if (pat_lookup.resolved && pat_lookup.value != nullptr &&
                            pat_lookup.value->size() == 1 &&
                            is_plain_ascii_literal_pattern(*pat_lookup.value)) {
                            const std::string name(var_view);
                            const auto val_lookup = variable_manager.find_plain_scalar_ptr(name);
                            if (val_lookup.resolved) {
                                if (val_lookup.value == nullptr) {
                                    if (shell && shell->get_shell_option(ShellOption::Nounset)) {
                                        throw InterpreterError("parameter expansion error: " +
                                                                   name + ": parameter not set",
                                                               InterpreterError::Kind::Nounset);
                                    }
                                    return {};
                                }
                                if (val_lookup.value->empty()) {
                                    return {};
                                }
                                const std::string& val = *val_lookup.value;
                                const char target = (*pat_lookup.value)[0];
                                const size_t first = val.find(target);
                                if (first == std::string::npos) {
                                    return val;
                                }
                                std::string filtered;
                                filtered.reserve(val.size());
                                filtered.append(val, 0, first);
                                for (size_t i = first + 1; i < val.size(); ++i) {
                                    if (val[i] != target) {
                                        filtered.push_back(val[i]);
                                    }
                                }
                                return filtered;
                            }
                        }
                    }
                }
            }
        }
    }
    const auto index = parameter_subscript(part, source);
    const size_t op = operation_offset(part, source, logical_text);
    const size_t symbol = op < expr.size() && expr[op] == ':' ? op + 1 : op;
    const bool alternate = symbol < expr.size() && (expr[symbol] == '+' || expr[symbol] == '-');
    const auto expand_operand = [&](const std::string& operand) {
        const size_t end = part.span.end - 1;
        const size_t operand_offset = logical_text.size() - 1 - operand.size();
        const bool is_replacement = op < expr.size() && expr[op] == '/';
        return expand_parameter_operand(part, source, quoted, {raw_offset(operand_offset), end},
                                        alternate ? emit_default : nullptr, false, is_replacement);
    };
    const auto expand_pattern = [&](const std::string& pattern) {
        if (op >= expr.size()) {
            return pattern;
        }
        const bool doubled = op + 1 < expr.size() && expr[op] == expr[op + 1];
        const size_t begin = expression_begin + op + (doubled ? 2 : 1);
        return expand_parameter_operand(
            part, source, false, {raw_offset(begin), raw_offset(begin + pattern.size())}, {}, true);
    };
    const bool slice = !config::is_posix_mode() && op < expr.size() && expr[op] == ':' &&
                       !(config::active_profile().expansion && expr.substr(op, 3) == "::=") &&
                       (symbol == expr.size() ||
                        std::string_view("-+=?").find(expr[symbol]) == std::string_view::npos);
    const auto slice_modifiers = slice ? zsh_slice_modifiers(expr.substr(op)) : std::string_view{};
    const auto slice_suffix = [&] {
        const auto numbers = expand_parameter_operand(
            part, source, true, slice_span(part, source, expr.substr(op)), {});
        return parameter_slice_suffix(*this, numbers);
    };
    const auto expand_resolved = [&](std::string resolved) {
        const size_t name_end = resolved.size();
        resolved += slice ? slice_suffix() : std::string(expr.substr(op));
        return ExpansionEngine::apply_modifiers(
            expand_parameter_expression(resolved, expand_operand, name_end, expand_pattern,
                                        elements),
            slice_modifiers);
    };
    std::optional<IndirectParameter> indirect;
    if (parameter == nullptr) {
        indirect = indirect_parameter(part, source, expr, op);
        parameter = indirect ? &*indirect : nullptr;
    }
    if (parameter != nullptr) {
        if (parameter->is_value) {
            const IndirectParameter target{parameter->name, parameter->label, false};
            std::vector<std::string> value{parameter->name};
            (void)expand_tree_parameter(part, source, quoted, {}, &value, &target);
            return std::move(value.front());
        }
        if (symbol < expr.size() && expr[symbol] == '=') {
            if (parameter->name.empty()) {
                throw InterpreterError(parameter->label + ": invalid indirect expansion",
                                       InterpreterError::Kind::ListAbort);
            }
            if (!is_valid_identifier(parameter->name)) {
                // Only an assignment needs a name. A present value stays.
                const auto value = variable_manager.get_variable_if_set(parameter->name);
                if (!value || (symbol != op && value->empty())) {
                    throw InterpreterError(parameter->name + ": invalid variable name",
                                           InterpreterError::Kind::ListAbort);
                }
            }
            return expand_resolved(parameter->name);
        }
        if (elements != nullptr) {
            return expand_resolved(parameter->name);
        }
        // A message about a missing value names the reference.
        const auto value = variable_manager.get_variable_if_set(parameter->name);
        const std::string_view operation = expr.substr(op);
        const bool attributes =  // an array without elements has attributes, too
            (operation == "@a" || operation == "@A") && !parameter->name.empty();
        const bool missing = (!value && !attributes) || (symbol != op && symbol < expr.size() &&
                                                         expr[symbol] == '?' && value->empty());
        return expand_resolved(missing ? parameter->label : parameter->name);
    }
    if (index) {
        return expand_resolved(expand_parameter_name(part, source, *index, expr));
    }
    if (slice) {
        return ExpansionEngine::apply_modifiers(
            expand_parameter_expression(std::string(expr.substr(0, op)) + slice_suffix()),
            slice_modifiers);
    }
    return expand_parameter_expression(std::string(expr), expand_operand, 1, expand_pattern,
                                       elements);
}

// The name of a parameter with its subscript expanded. EXPR can start with # or !.
std::string ShellScriptInterpreter::expand_parameter_name(const syntax::WordPart& part,
                                                          std::string_view source,
                                                          syntax::Span subscript,
                                                          std::string_view expr) {
    std::string resolved(expr.substr(0, expr.find('[') + 1));
    std::string key(source.substr(subscript.begin, subscript.end - subscript.begin));
    if (key != "@" && key != "*") {
        const size_t name_begin = resolved.front() == '#' || resolved.front() == '!' ? 1 : 0;
        const bool associative = variable_manager.is_associative_array(
            resolved.substr(name_begin, resolved.size() - name_begin - 1));
        // The subscript of an indexed array is arithmetic text, as in double quotes.
        key = expand_parameter_operand(part, source, !associative, subscript, {});
        if (associative) {
            if (config::active_profile().expansion) {
                const std::string_view raw_key =
                    source.substr(subscript.begin, subscript.end - subscript.begin);
                key = config::active_profile().expansion->key(raw_key, std::move(key));
            } else {
                key = cjsh_env::quote_shell_value(key);
            }
        } else if (key.empty() || key.find_first_not_of("0123456789") != std::string::npos) {
            // Evaluate the subscript one time, and report its errors here.
            const long long index = evaluate_subscript(key);
            key = std::to_string(index);
            if (index < 0 && resolved.front() == '#') {
                const auto entries =
                    variable_manager.get_array_entries(resolved.substr(1, resolved.size() - 2));
                if (entries.empty() || std::stoll(entries.back().first) + index < -1) {
                    throw InterpreterError("[" + key + "]: bad array subscript",
                                           InterpreterError::Kind::ListAbort);
                }
            }
        }
    }
    resolved += key;
    resolved += ']';
    return resolved;
}

// Expand the subscript of a name that comes from a value, as in printf -v 'a[$i]'. QUOTED
// is true for arithmetic text and false for the key of an associative array. The value is
// data, so a command substitution in it does not run.
std::string ShellScriptInterpreter::expand_subscript(std::string_view text, bool quoted) {
    const auto reference = parse_element_reference("a[" + std::string(text) + "]");
    if (!reference) {
        // A key can hold any text, such as one quote character.
        if (!quoted) {
            return std::string(text);
        }
        throw InterpreterError("[" + std::string(text) + "]: bad array subscript",
                               InterpreterError::Kind::ListAbort);
    }
    if (contains_command(reference->part())) {
        throw InterpreterError(
            std::string(text) + ": a subscript from a value cannot run a command",
            InterpreterError::Kind::ListAbort);
    }
    return expand_parameter_operand(reference->part(), reference->source, quoted,
                                    reference->subscript, {});
}

// The parameter that ${!reference} selects. OP is the offset of the operation in EXPR. Returns
// std::nullopt for another expansion, such as ${!prefix*} and ${!array[@]}. Throws for a
// reference that Bash does not accept.
std::optional<ShellScriptInterpreter::IndirectParameter> ShellScriptInterpreter::indirect_parameter(
    const syntax::WordPart& part, std::string_view source, std::string_view expr, size_t op) {
    if (config::is_posix_mode() || op < 2 || op > expr.size() || expr.front() != '!') {
        return std::nullopt;
    }
    if (config::active_profile().expansion) {
        throw InterpreterError("bad substitution", InterpreterError::Kind::InputAbort);
    }
    std::string reference(expr.substr(1, op - 1));
    IndirectParameter result{{}, '!' + reference, false};
    if (const auto index = parameter_subscript(part, source)) {
        const auto key = source.substr(index->begin, index->end - index->begin);
        if (op == expr.size() && (key == "@" || key == "*")) {
            return std::nullopt;
        }
        reference = expand_parameter_name(part, source, *index, expr).substr(1);
    } else if (op + 1 == expr.size() && (expr[op] == '*' || expr[op] == '@')) {
        return std::nullopt;
    }
    if (is_valid_identifier(reference)) {
        if (variable_manager.is_nameref(reference)) {
            result.name = variable_manager.get_indirect_value(reference);
            result.is_value = !result.name.empty();
            if (result.is_value) {
                return result;
            }
        }
        if (!variable_manager.variable_is_set(reference) &&
            !variable_manager.is_declared_unset(reference) &&
            !variable_manager.is_indexed_array(reference) &&
            !variable_manager.is_associative_array(reference)) {
            const auto exported = cjsh_env::exported_variable_names();
            if (!std::binary_search(exported.begin(), exported.end(), reference)) {
                throw InterpreterError(reference + ": invalid indirect expansion",
                                       InterpreterError::Kind::ListAbort);
            }
        }
    }
    auto name = variable_manager.get_variable_if_set(reference);
    if (!name) {
        const std::string array = reference.substr(0, reference.find('['));
        const bool all = !variable_manager.is_indexed_array(array) &&
                         !variable_manager.is_associative_array(array) && reference.size() > 3 &&
                         (reference.compare(reference.size() - 3, 3, "[@]") == 0 ||
                          reference.compare(reference.size() - 3, 3, "[*]") == 0);
        if (all) {
            throw InterpreterError(reference + ": invalid indirect expansion",
                                   InterpreterError::Kind::ListAbort);
        }
        return result;
    }
    result.name = std::move(*name);
    const bool number =
        !result.name.empty() && result.name.find_first_not_of("0123456789") == std::string::npos;
    const bool special =
        result.name.size() == 1 &&
        std::string_view("@*#?$!-").find(result.name.front()) != std::string_view::npos;
    if (number || special || is_valid_identifier(result.name)) {
        return result;
    }
    const auto target = parse_element_reference(result.name);
    if (!target) {
        throw InterpreterError(result.name + ": invalid variable name",
                               InterpreterError::Kind::ListAbort);
    }
    if (contains_command(target->part())) {
        // Bash runs the command. The value is data, so this shell does not.
        throw InterpreterError(result.name + ": a subscript from a value cannot run a command",
                               InterpreterError::Kind::ListAbort);
    }
    result.name =
        expand_parameter_name(target->part(), target->source, target->subscript, result.name);
    return result;
}

// The array that a parameter expands to, when it expands to separate values. INDIRECT
// receives the result for ${!reference}.
std::optional<ArrayFields> ShellScriptInterpreter::parameter_array(
    const syntax::WordPart& part, std::string_view source, std::string_view text,
    std::optional<IndirectParameter>& indirect) {
    const auto expr = parameter_name(text);
    if (expr == "@" || expr == "*") {
        return ArrayFields{std::string(expr), false, expr == "*", {}, false};
    }

    if (config::active_profile().expansion && !expr.empty()) {
        const bool zero_based = shell->get_shell_option(ShellOption::KshArrays);
        auto target = expr;
        bool dereference = false;
        const auto flag = syntax::parameter_flags(target, &dereference);
        const bool presence = dereference && target.size() > 1 && target.front() == '+';
        const bool hash = target.size() > 1 && target.front() == '#';
        const bool symbol_length =
            hash && std::string_view("@*?-").find(target[1]) != std::string_view::npos;
        if ((symbol_length && !parameter_operation_at(target, 2) && target[2] != '[') ||
            (hash && target[1] == '!')) {
            throw InterpreterError("bad substitution", InterpreterError::Kind::InputAbort);
        }
        const bool length = hash && (is_valid_identifier_char(target[1]) || symbol_length ||
                                     target[1] == '$' || target.substr(1, 2) == ":-");
        // After a length prefix, Zsh also accepts a literal default such as ${#:-abc}.
        // Other operators apply directly to the positional parameter count.
        if (hash && !length && target != "##" && parameter_operation_at(target, 1)) {
            ArrayFields count{"#", false, true, target.substr(1), false};
            config::active_profile().expansion->set_flags(count, flag, false);
            return count;
        }
        if (length || presence) {
            target.remove_prefix(1);
        }
        const auto prefix = syntax::parameter_prefix(target);
        target.remove_prefix(prefix.size);
        if (!length && flag.empty() && (target == "@" || target == "*")) {
            return ArrayFields{std::string(target), false, target == "*", {}, false};
        }
        if (target.substr(0, 2) == ":-" || target.substr(0, 2) == ":+") {
            ArrayFields array{"", false, true, target, false};
            array.measure = length;
            config::active_profile().expansion->set_flags(array, flag, false);
            return array;
        }
        const bool dollar = target.size() > 1 && target.front() == '$';
        const bool nested =
            dollar && std::string_view("{[(").find(target[1]) != std::string_view::npos;
        if (dollar && !nested && !parameter_operation_at(target, 1)) {
            throw InterpreterError("bad substitution", InterpreterError::Kind::InputAbort);
        }
        if (nested && !part.parts().empty()) {
            const auto& child = part.parts().front();
            const size_t size = child.span.end - child.span.begin;
            if (target.substr(0, size) == source.substr(child.span.begin, size)) {
                ArrayFields array{"", false, true, target.substr(size), false};
                array.nested = true;
                array.star = array.operation.substr(0, 3) != "[@]";
                array.measure = length;
                array.presence = presence;
                config::active_profile().expansion->set_flags(array, flag, false);
                return array;
            }
        }
        if (dereference) {
            const auto base = target.substr(0, target.find_first_of("[:+-=?#%/"));
            if (!is_valid_identifier(base)) {
                return std::nullopt;
            }
            const std::string ref(base);
            auto operation = target.substr(base.size());
            if (operation == "[@]" || operation == "[*]") {
                operation = {};
            }
            // The subscript in ${(P)ref[n]} selects the name before indirection.
            std::string name;
            if (operation.substr(0, 1) == "[") {
                const auto subscript = parameter_subscript(part, source);
                if (!subscript) {
                    throw SubscriptError("invalid subscript");
                }
                const auto key = expand_parameter_operand(part, source, true, *subscript, {});
                if (!search_flags(key).empty()) {
                    const auto match = search_values(variable_manager, pattern_matcher,
                                                     {ref, false, false, {}, false}, key);
                    if (!match.empty()) {
                        name = match.front();
                    }
                } else {
                    name = variable_manager.get_variable_value(ref + "[" + key + "]");
                }
                operation.remove_prefix(subscript->end - subscript->begin + 2);
            } else if (variable_manager.is_indexed_array(ref)) {
                name = variable_manager.get_variable_value(ref + (zero_based ? "[0]" : "[1]"));
            } else {
                name = variable_manager.get_variable_value(ref);
            }
            if (operation.substr(0, 2) == ":=" || operation.substr(0, 3) == "::=" ||
                operation.substr(0, 1) == "=") {
                return std::nullopt;
            }
            ArrayFields array{name, false, true, operation, false};
            array.measure = length;
            array.presence = presence;
            config::active_profile().expansion->set_flags(
                array, flag, variable_manager.is_associative_array(name));
            return array;
        }
        if (flag == "t" && (target == "#" || target == "?")) {
            ArrayFields info{std::string(target), false, true, {}, false};
            info.parameter_type = true;
            return info;
        }
        const bool symbol = !target.empty() && std::string_view("@*#?$!-").find(target.front()) !=
                                                   std::string_view::npos;
        const auto base = target.substr(0, symbol ? 1 : target.find_first_of("[:+-=?#%/"));
        const bool indexed_form = target.substr(base.size(), 1) == "[";
        const bool positional =
            (length || !flag.empty() || indexed_form || dollar) && !base.empty() &&
            (symbol || base.find_first_not_of("0123456789") == std::string_view::npos);
        if ((is_valid_identifier(base) || positional) &&
            (!zero_based || parameter_open_brace(text) != std::string_view::npos)) {
            const bool arguments = indexed_form && (base == "@" || base == "*");
            const std::string name(arguments ? "argv" : base);
            const bool indexed = variable_manager.is_indexed_array(name);
            const bool associative = variable_manager.is_associative_array(name);
            const auto operation = target.substr(base.size());
            const auto first = indexed_form ? parameter_subscript(part, source) : std::nullopt;
            const bool chained =
                first && first->end + 1 < part.span.end && source[first->end + 1] == '[';
            const auto close = indexed_form ? operation.rfind(']') : std::string_view::npos;
            const auto modifier = indexed_form ? operation.substr(close + 1) : operation;
            const auto subscript =
                indexed_form ? operation.substr(0, close + 1) : std::string_view{};
            const bool all = subscript == "[@]" || subscript == "[*]";
            const bool slice = indexed_form && !all && !associative &&
                               (!indexed || subscript.find(',') != std::string_view::npos);
            const bool whole_array = !indexed_form && !zero_based && (indexed || associative);
            const bool search = !subscript.empty() && !search_flags(subscript.substr(1)).empty();
            const bool filter = modifier.substr(0, 2) == ":#";
            const bool pattern =
                !modifier.empty() &&
                std::string_view("#%/").find(modifier.front()) != std::string_view::npos;
            const bool transform = !flag.empty() || filter || search || (all && prefix.size != 0) ||
                                   (indexed_form && !modifier.empty());
            const size_t test_operator = !modifier.empty() && modifier.front() == ':' ? 1 : 0;
            const bool parameter_test =
                test_operator < modifier.size() &&
                std::string_view("-+=?").find(modifier[test_operator]) != std::string_view::npos;
            const bool measure =
                length && (!modifier.empty() || !flag.empty() || search || positional || chained);
            if (measure || chained || (positional && indexed_form) || (dollar && !nested) ||
                ((slice || whole_array) && is_array_slice(modifier)) ||
                ((modifier.empty() || has_parameter_modifier(modifier) || filter || pattern ||
                  (parameter_test && (transform || !indexed_form || search || slice || all)) ||
                  (!flag.empty() && is_array_slice(modifier))) &&
                 (slice || (!length && (whole_array || transform))))) {
                const bool join = !measure && base != "@" && subscript != "[@]" &&
                                  (!chained || subscript.find("[@]") == std::string_view::npos);
                ArrayFields array{name, false, join, all ? modifier : operation, false};
                array.measure = measure;
                config::active_profile().expansion->set_flags(array, flag, associative);
                array.implicit_element = zero_based && !indexed_form && (indexed || associative);
                return array;
            }
        }
    }
    if (auto array = array_fields(text)) {
        return array;
    }
    if (config::is_posix_mode()) {
        return std::nullopt;
    }
    if (auto array = nameref_array_fields(variable_manager, expr)) {
        return array;
    }
    if (expr.size() < 2 || expr.front() != '!') {
        return std::nullopt;
    }
    const size_t op = operation_offset(part, source, text);
    indirect = indirect_parameter(part, source, expr, op);
    return indirect && !indirect->is_value ? named_array_fields(indirect->name, expr.substr(op))
                                           : std::nullopt;
}

// Apply the operation of an array to its values. Returns the span of the operand when the
// operation selects it in place of the values, as ${array[@]-word} does.
std::optional<syntax::Span> ShellScriptInterpreter::apply_array_operation(
    const syntax::WordPart& part, std::string_view source, bool quoted, const ArrayFields& array,
    const IndirectParameter* parameter, std::vector<std::string>& values, bool scalar) {
    auto operation = array.operation;
    bool array_element = false;
    bool nested_array = false;
    std::string selected;
    if (array.name.empty() && !array.prefix_names && !array.nested) {
        if (operation.substr(0, 2) == ":-") {
            const auto operand = operand_span(part, source, operation.size() - 2);
            values.push_back(expand_parameter_operand(part, source, quoted, operand, {}));
        }
        operation = {};
    }
    if (array.nested) {
        const auto& child = part.parts().front();
        const auto text = source.substr(child.span.begin, child.span.end - child.span.begin);
        std::optional<IndirectParameter> inner_indirect;
        auto inner = child.kind == syntax::WordPartKind::Parameter
                         ? parameter_array(child, source, text, inner_indirect)
                         : std::nullopt;
        if (inner) {
            // A subscript selects elements before quotes join the indirect array.
            if (!inner->indirect_flags.empty() && operation.substr(0, 1) == "[") {
                inner->join_quoted = false;
            }
            nested_array = !inner->measure && !inner->join &&
                           (inner->name == "@" || inner->name == "*" || inner->split_enabled ||
                            inner->lex || variable_manager.is_indexed_array(inner->name) ||
                            variable_manager.is_associative_array(inner->name));
            values = array_values(variable_manager, *inner);
            if (const auto span =
                    apply_array_operation(child, source, quoted, *inner,
                                          inner_indirect ? &*inner_indirect : nullptr, values)) {
                nested_array = false;
                values.assign(1, expand_parameter_operand(child, source, quoted, *span, {}));
            }
        } else {
            values.emplace_back();
            (void)expand_value_part(child, source, quoted, values.back());
        }
        if (quoted && inner && inner->star && inner->indirect_flags.empty() &&
            operation.substr(0, 1) == "[") {
            values.assign(1, join_array(values, *inner, true));
            nested_array = false;
        }
        if (array.measure && child.kind == syntax::WordPartKind::Parameter) {
            if (expansion_prefix(parameter_name(text)).split == true) {
                values = split_expansion(join_array(values, array, true),
                                         cjsh_env::get_ifs_delimiters());
                nested_array = values.size() != 1;
            } else if (inner && (inner->split_enabled || inner->lex)) {
                nested_array = values.size() != 1 ||
                               (inner->lex && variable_manager.is_indexed_array(inner->name));
            }
        } else if (array.measure && !quoted &&
                   (child.kind == syntax::WordPartKind::CommandSubstitution ||
                    child.kind == syntax::WordPartKind::Backquote)) {
            values = split_expansion(values.front(), cjsh_env::get_ifs_delimiters());
            nested_array = true;
        }
        if (!array.indirect_flags.empty()) {
            const auto name = join_array(values, array, true);
            ArrayFields target{name, false, true, operation, false};
            target.measure = array.measure;
            target.presence = array.presence;
            config::active_profile().expansion->set_flags(
                target, array.indirect_flags, variable_manager.is_associative_array(name));
            values = array_values(variable_manager, target);
            return apply_array_operation(part, source, quoted, target, parameter, values);
        }
    }
    if (array.presence) {
        const bool present =
            !array.name.empty() && (variable_manager.variable_is_set(array.name) ||
                                    variable_manager.is_indexed_array(array.name) ||
                                    variable_manager.is_associative_array(array.name));
        values.assign(1, present ? "1" : "0");
        return std::nullopt;
    }
    size_t next_subscript = 0;
    while (!operation.empty() && operation.front() == '[') {
        const bool chained = next_subscript != 0;
        const auto subscript = chained ? subscript_span(part, source, next_subscript)
                                       : parameter_subscript(part, source);
        if (!subscript) {
            throw SubscriptError("invalid subscript");
        }
        auto key = expand_parameter_operand(part, source, true, *subscript, {});
        const bool associative = !chained && variable_manager.is_associative_array(array.name);
        if (config::active_profile().expansion && associative) {
            const std::string_view source_key =
                source.substr(subscript->begin, subscript->end - subscript->begin);
            key = config::active_profile().expansion->key(source_key, std::move(key));
        }
        const auto text = source.substr(part.span.begin, part.span.end - part.span.begin);
        const auto source_subscript =
            source.substr(subscript->begin, subscript->end - subscript->begin);
        const bool positional_scalar = !chained && !array.name.empty() &&
                                       !is_valid_identifier(array.name) &&
                                       is_plain_parameter(array.name);
        const bool computed = chained || array.nested || positional_scalar;
        const bool indexed =
            computed ? nested_array : variable_manager.is_indexed_array(array.name);
        const bool all = key == "@" || key == "*";
        const bool search = !search_flags(source_subscript).empty() && !search_flags(key).empty();
        const bool range = !search && key.find(',') != std::string::npos;
        array_element = !all && (associative || !indexed || !range);
        const bool length = !array.measure && parameter_name(text).front() == '#';
        if (array.measure || array.flagged) {
            selected = array.name + "[" + key + "]";
        }
        if (positional_scalar) {
            if (auto value = variable_manager.get_variable_if_set(array.name)) {
                values.push_back(std::move(*value));
            }
        }
        if (all) {
            if (!computed) {
                values = array_values(variable_manager, {array.name, false, false, {}, false});
            }
        } else if (!chained && array.parameter_type) {
            const auto type = variable_manager.parameter_type(array.name);
            const auto size = static_cast<long long>(type.size());
            const auto [begin, end] = subscript_range(key, size, {}, type).bounds;
            const auto first = std::max(0LL, begin);
            const auto last = std::min(end, size - 1);
            if (first <= last) {
                values.push_back(
                    type.substr(static_cast<size_t>(first), static_cast<size_t>(last - first + 1)));
            }
        } else if (search) {
            values = search_values(variable_manager, pattern_matcher, array, key, nullptr,
                                   computed ? &values : nullptr, nested_array);
            if (quoted && !array.star && values.empty() && key[1] == 'r' && array.name == "argv") {
                values.emplace_back();
            }
        } else if (computed && !nested_array) {
            if (!values.empty()) {
                auto& value = values.front();
                const auto offsets = string_utils::character_offsets(value);
                const auto size = static_cast<long long>(offsets.size() - 1);
                const auto [begin, end] = subscript_range(key, size, {}, value).bounds;
                const auto first = std::max(0LL, begin);
                const auto last = std::min(end, size - 1);
                if (first <= last) {
                    const auto pos = offsets[static_cast<size_t>(first)];
                    value = value.substr(pos, offsets[static_cast<size_t>(last + 1)] - pos);
                } else {
                    value.clear();
                }
            }
        } else if (associative || (indexed && !range && !computed && array.name != "argv")) {
            if (auto value = variable_manager.get_variable_if_set(array.name + "[" + key + "]")) {
                values.push_back(std::move(*value));
            }
        } else if (indexed) {
            const auto size =
                nested_array ? values.size()
                             : variable_manager.get_array_length(array.name + "[@]").value_or(0);
            if (size > static_cast<size_t>(std::numeric_limits<long long>::max())) {
                throw SubscriptError(array.name + ": array index overflow");
            }
            const auto selection = subscript_range(key, static_cast<long long>(size));
            const auto [first, end] = selection.bounds;
            const auto last = std::min(end, static_cast<long long>(size) - 1);
            const auto count = first < 0 || first > last ? 0LL : last - first + 1;
            // A range beyond the array can select one empty element.
            const bool empty_element =
                range ? (first < 0 && first <= end) ||
                            (first >= static_cast<long long>(size) && end > first)
                      : quoted && selection.present && count == 0;
            if (nested_array) {
                if (count == 0) {
                    values.clear();
                } else {
                    values.resize(static_cast<size_t>(last + 1));
                    values.erase(values.begin(), values.begin() + first);
                }
            } else if (length) {
                values.push_back(std::to_string(empty_element ? 1 : count));
            } else if (empty_element) {
                values.emplace_back();
            } else if (count != 0) {
                if (auto slice =
                        variable_manager.get_indexed_array_slice(array.name, first, count)) {
                    values = std::move(*slice);
                } else {
                    // Dynamic arrays, such as pipestatus, have no stored elements.
                    values = array_values(variable_manager, {array.name, false, false, {}, false});
                    values.resize(std::min(values.size(), static_cast<size_t>(last + 1)));
                    values.erase(
                        values.begin(),
                        values.begin() + std::min(first, static_cast<long long>(values.size())));
                }
            }
        } else {
            auto value = variable_manager.get_variable_if_set(array.name + "[" + key + "]");
            if (length) {
                values.push_back(std::to_string(value ? string_utils::character_count(*value) : 0));
            } else if (value) {
                values.push_back(std::move(*value));
            }
        }
        const auto consumed = subscript->end - subscript->begin + 2;
        if (consumed > operation.size()) {
            throw SubscriptError("invalid subscript");
        }
        operation.remove_prefix(consumed);
        next_subscript = subscript->end + 2;
        nested_array = !array_element;
    }
    if (config::active_profile().expansion) {
        if (operation.substr(0, 2) == ":#") {
            if (quoted && array.star) {
                values.assign(1, join_array(values, array, true));
            }
            const auto span = operand_span(part, source, operation.size() - 2);
            const auto pattern = expand_parameter_operand(part, source, false, span, {}, true);
            values.erase(std::remove_if(values.begin(), values.end(),
                                        [&](const auto& value) {
                                            return pattern_matcher.matches_pattern(
                                                       value, pattern) != array.match.has('M');
                                        }),
                         values.end());
            operation = {};
        }
        if (!operation.empty() &&
            std::string_view("#%/").find(operation.front()) != std::string_view::npos) {
            if (quoted && array.star) {
                values.assign(1, array.join ? string_utils::join_strings(values, *array.join)
                                            : join_array(values, array, true));
            }
            const auto expand_operand = [&](const std::string& operand) {
                return expand_parameter_operand(part, source, quoted,
                                                operand_span(part, source, operand.size()), {},
                                                false, operation.front() == '/');
            };
            const auto expand_pattern = [&](const std::string& pattern) {
                const bool doubled = operation.size() > 1 && operation.front() == operation[1];
                auto span = operand_span(part, source, operation.size() - (doubled ? 2 : 1));
                span.end = span.begin + pattern.size();
                return expand_parameter_operand(part, source, false, span, {}, true);
            };
            const std::string name = array.name.empty() || array.name == "#" ? "@" : array.name;
            auto match = array.match;
            if (!array.occurrence.empty()) {
                std::string occurrence(array.occurrence);
                expand_here_document(occurrence, source);
                match.occurrence =
                    static_cast<size_t>(std::max(1LL, evaluate_subscript(occurrence)));
            }
            (void)expand_parameter_expression(name + std::string(operation), expand_operand,
                                              name.size(), expand_pattern, &values, &match);
            operation = {};
        }
        if ((next_subscript || array.name == "#") && operation.substr(0, 1) == ":" &&
            is_array_transform(operation) && !has_parameter_modifier(operation)) {
            const auto modifiers = zsh_slice_modifiers(operation);
            if (array_element || array.name == "#") {
                if (array.name == "#") {
                    values.assign(1, variable_manager.get_variable_value("#"));
                }
                const auto suffix = parameter_slice_suffix(
                    *this, expand_parameter_operand(part, source, true,
                                                    slice_span(part, source, operation), {}));
                (void)expand_parameter_expression("@" + suffix, {}, 1, {}, &values);
                operation = modifiers;
            } else {
                ArrayFields slice{array.name == "argv" ? "@" : "", false, false, operation, false};
                slice.materialized = true;
                transform_array_fields(part, source, quoted, slice, parameter, values);
                operation = array.star ? std::string_view{} : modifiers;
            }
        }
        if (!array.indirect_flags.empty() && operation.substr(0, 1) == ":" &&
            is_array_transform(operation) && !has_parameter_modifier(operation) &&
            !variable_manager.is_indexed_array(array.name) &&
            !variable_manager.is_associative_array(array.name)) {
            const auto suffix = parameter_slice_suffix(
                *this,
                expand_parameter_operand(part, source, true,
                                         operand_span(part, source, operation.size() - 1), {}));
            values.assign(1,
                          expand_parameter_expression(array.name + suffix, {}, array.name.size()));
            operation = {};
        }
        if (has_parameter_modifier(operation)) {
            if (!array.measure && quoted && array.star) {
                values.assign(1, array.join ? string_utils::join_strings(values, *array.join)
                                            : join_array(values, array, true));
            }
            for (auto& value : values) {
                value = ExpansionEngine::apply_modifiers(std::move(value), operation);
            }
            operation = {};
        }
        if (array.measure || (array.flagged && !operation.empty())) {
            bool count_elements =
                nested_array || array.name == "@" || array.name == "*" ||
                (!array_element && (variable_manager.is_indexed_array(array.name) ||
                                    variable_manager.is_associative_array(array.name)));
            if (!operation.empty() && count_elements) {
                ArrayFields input{array.name, false, false, operation, false};
                if (const auto span =
                        apply_array_operation(part, source, quoted, input, parameter, values)) {
                    values.assign(1, expand_parameter_operand(part, source, quoted, *span, {}));
                    count_elements = false;
                }
            } else if (!operation.empty()) {
                const auto& name = selected.empty() ? array.name : selected;
                const auto expand = [&](const std::string& word) {
                    return expand_parameter_operand(part, source, quoted,
                                                    operand_span(part, source, word.size()), {});
                };
                const bool slice = operation.front() == ':' && operation.substr(0, 3) != "::=" &&
                                   is_array_transform(operation);
                const auto suffix =
                    slice ? parameter_slice_suffix(
                                *this, expand_parameter_operand(
                                           part, source, true,
                                           operand_span(part, source, operation.size() - 1), {}))
                          : std::string(operation);
                values.assign(1, expand_parameter_expression(name + suffix, expand, name.size()));
            }
            if (array.measure) {
                const auto size =
                    array.words      ? config::active_profile().expansion->word_count(array, values)
                    : count_elements ? values.size()
                    : values.empty() ? 0
                                     : string_utils::character_count(values.front());
                values.assign(1, std::to_string(size));
            }
            operation = {};
        }
        if (const auto* expansion = config::active_profile().expansion) {
            expansion->apply_flags(array, values, quoted);
        }
    }
    if (operation.empty()) {
        return std::nullopt;
    }
    if (is_array_transform(operation)) {
        if (const auto trim = config::active_profile().trim_positional;
            trim && (array.name == "@" || array.name == "*") &&
            (operation.front() == '#' || operation.front() == '%')) {
            const bool separate = config::dialect_policy().expansion.split_positional_separately;
            if (separate &&
                (scalar || (quoted ? array.star : !cjsh_env::shell_variable_is_set("IFS")))) {
                values.assign(1, join_array(values, array, true));
            }
            const bool prefix = operation.front() == '#';
            const bool longest = operation.size() > 1 && operation[0] == operation[1];
            const auto span = operand_span(part, source, operation.size() - (longest ? 2 : 1));
            const auto pattern = expand_parameter_operand(part, source, false, span, {}, true);
            auto& evaluator = parameter_evaluator();
            const auto trim_field = [&](const std::string& field) -> std::optional<std::string> {
                auto rest = evaluator.remove_pattern(field, pattern, prefix, longest);
                if (rest.size() == field.size() && !match_pattern("", pattern)) {
                    return std::nullopt;
                }
                return rest;
            };
            trim(values, {part, pattern_matcher, pattern, quoted, prefix, longest, trim_field});
            return std::nullopt;
        }
        ArrayFields transformed_array = array;
        transformed_array.operation = operation;
        transform_array_fields(part, source, quoted, transformed_array, parameter, values);
        if (const auto modifiers = zsh_slice_modifiers(operation);
            !array.star && !modifiers.empty()) {
            for (auto& value : values) {
                value = ExpansionEngine::apply_modifiers(std::move(value), modifiers);
            }
        }
        return std::nullopt;
    }
    const bool check_null = operation.front() == ':';
    const char symbol = operation[check_null ? 1 : 0];
    const auto operand = operand_span(part, source, operation.size() - (check_null ? 2 : 1));
    const bool positional = array.name == "@" || array.name == "*";
    const bool zsh_array = (config::active_profile().expansion != nullptr) && !array_element &&
                           (positional || variable_manager.is_indexed_array(array.name) ||
                            variable_manager.is_associative_array(array.name));
    const bool test_joined =
        (quoted && array.star) || (positional && symbol == '+' && !scalar &&
                                   config::dialect_policy().expansion.joined_positional_length);
    const bool null =
        zsh_array
            ? (values.empty() || (quoted && array.star && join_array(values, array, true).empty()))
        : test_joined ? join_array(values, array, quoted).empty()
                      : values.size() == 1 && values.front().empty();
    const bool present = (zsh_array || !values.empty()) && !(check_null && null);
    if (symbol == '+') {
        if (present) {
            return operand;
        }
        // "${array[@]:+word}" gives one empty field when the array has a null value.
        values.assign(values.empty() ? 0 : 1, {});
        return std::nullopt;
    }
    if (present) {
        return std::nullopt;
    }
    if (symbol == '-') {
        return operand;
    }
    std::string name = positional ? array.name : array.name + (array.star ? "[*]" : "[@]");
    if (symbol == '=') {
        if (parameter != nullptr) {
            throw InterpreterError(name + ": invalid variable name",
                                   InterpreterError::Kind::ListAbort);
        }
        throw InterpreterError(positional ? "$" + name + ": cannot assign in this way"
                                          : name + ": bad array subscript",
                               InterpreterError::Kind::ListAbort);
    }
    if (parameter != nullptr) {
        name = parameter->label;
    }
    std::string message = expand_parameter_operand(part, source, quoted, operand, {});
    if (message.empty()) {
        message = check_null ? "parameter null or not set" : "parameter not set";
    }
    throw InterpreterError("parameter expansion error: " + name + ": " + message,
                           InterpreterError::Kind::Parameter);
}

void ShellScriptInterpreter::transform_array_fields(const syntax::WordPart& part,
                                                    std::string_view source, bool quoted,
                                                    const ArrayFields& array,
                                                    const IndirectParameter* parameter,
                                                    std::vector<std::string>& values) {
    const std::string& name = array.name;
    const std::string_view operation = array.operation;
    if (operation.front() != ':') {
        const bool positional = name == "@" || name == "*";

        if (positional && operation == "@A" && !values.empty()) {
            std::transform(values.begin(), values.end(), values.begin(),
                           cjsh_env::quote_single_value);
            values.insert(values.begin(), {"set", "--"});
            return;
        }
        if (operation.size() == 2 && operation.front() == '@' && !positional) {
            const char transform = operation[1];
            const auto attribute_field = [&] {
                std::vector<std::string> fields(1);
                (void)expand_parameter_expression(name + "@a", {}, name.size(), {}, &fields);
                return fields;
            };
            if (transform == 'a' && values.empty()) {
                // An array that never had a value has one field for its attributes.
                if ((variable_manager.get_variable_attributes(name) &
                     VariableManager::AttrUnassigned) != 0) {
                    values = attribute_field();
                }
                return;
            }
            const bool is_indexed = variable_manager.is_indexed_array(name);
            const bool is_assoc = variable_manager.is_associative_array(name);
            if ((is_indexed || is_assoc) &&
                (transform == 'A' || transform == 'K' || transform == 'k')) {
                const auto entries = variable_manager.get_array_entries(name);
                if (transform == 'A') {
                    values = {"declare -" + attribute_field().front() + " " + name};
                    if (!entries.empty() || (variable_manager.get_variable_attributes(name) &
                                             VariableManager::AttrUnassigned) == 0) {
                        values.front() +=
                            "=" + cjsh_env::format_array_assignment(entries, is_assoc);
                    }
                    return;
                }
                if (transform == 'K') {
                    // The text of the array assignment without the brackets and the
                    // equals signs.
                    std::string joined_kv;
                    for (const auto& [key, val] : entries) {
                        if (!is_assoc && !joined_kv.empty()) {
                            joined_kv.push_back(' ');
                        }
                        const std::string assignment =
                            cjsh_env::format_array_assignment({{key, val}}, is_assoc);
                        const size_t key_end = assignment.find("]=");
                        joined_kv.append(assignment, 2, key_end - 2);
                        joined_kv.push_back(' ');
                        joined_kv.append(assignment, key_end + 2, assignment.size() - key_end - 3);
                    }
                    values.clear();
                    values.push_back(std::move(joined_kv));
                    return;
                }
                values.clear();
                values.reserve(entries.size() * 2);
                for (const auto& [key, val] : entries) {
                    values.push_back(key);
                    values.push_back(val);
                }
                return;
            }
        }
        (void)expand_tree_parameter(part, source, quoted, {}, &values, parameter);
        return;
    }
    const bool positional_values = name == "@" || name == "*";
    const std::string range =
        expand_parameter_operand(part, source, true, slice_span(part, source, operation), {});
    const size_t separator = arithmetic_slice_separator(range);
    const auto negative_length = [](long long size, long long begin, long long length) {
        const auto end = size + length;
        if (end < begin) {
            throw ArithmeticError("substring expression: " + std::to_string(end) + " < " +
                                  std::to_string(begin));
        }
        return end - begin;
    };
    const auto evaluate_length = [&] {
        long long length = std::numeric_limits<long long>::max();
        if (separator != std::string::npos) {
            length = evaluate_arithmetic_expression(range.substr(separator + 1));
            if (length < 0 && !config::active_profile().expansion) {
                throw ArithmeticError(std::to_string(length) + ": substring expression < 0");
            }
        }
        return length;
    };
    long long start = evaluate_arithmetic_expression(range.substr(0, separator));
    std::optional<long long> length;
    if (!array.materialized && is_array_slice(operation)) {
        // The caller did not copy the values. Copy only the selected elements of the
        // positional parameters or of a stored indexed array.
        length = evaluate_length();
        if (*length < 0) {
            const auto count = static_cast<long long>(
                positional_values ? flags::get_positional_parameter_count()
                                  : variable_manager.get_array_length(name + "[@]").value_or(0));
            const auto begin =
                start < 0 ? std::max(0LL, count + start) : start - (positional_values ? 1 : 0);
            *length = negative_length(count, begin, *length);
        }
        if (positional_values) {
            values.clear();
            const auto count = static_cast<long long>(flags::get_positional_parameter_count());
            long long remaining = *length;
            if (start == 0) {
                if (remaining > 0) {
                    values.push_back(variable_manager.get_variable_value("0"));
                    --remaining;
                }
                start = 0;
            } else {
                start += start > 0 ? -1 : count;
                if (start < 0 && config::active_profile().expansion) {
                    start = 0;
                }
            }
            for (; start >= 0 && start < count && remaining > 0; ++start, --remaining) {
                values.push_back(flags::get_positional_parameter(static_cast<size_t>(start)));
            }
            return;
        }
        if (!array.keys && !array.prefix_names && variable_manager.is_indexed_array(name)) {
            if (auto selected = variable_manager.get_indexed_array_slice(name, start, *length)) {
                values = std::move(*selected);
                return;
            }
        }
        values = array_values(variable_manager, array);
    }
    if (positional_values && start == 0) {
        values.insert(values.begin(), variable_manager.get_variable_value("0"));
    } else if (start > 0 && (positional_values || variable_manager.is_associative_array(name))) {
        // Like Bash, the elements of an associative array count from 1, too.
        --start;
    }
    const auto size = static_cast<long long>(values.size());
    if (!positional_values && variable_manager.is_indexed_array(name)) {
        const auto entries = variable_manager.get_array_entries(name);
        if (start < 0 && !entries.empty()) {
            start = std::stoll(entries.back().first) + (start + 1);
        }
        if (start >= 0) {
            const auto entry = std::lower_bound(
                entries.begin(), entries.end(), start,
                [](const auto& item, long long index) { return std::stoll(item.first) < index; });
            start = static_cast<long long>(entry - entries.begin());
        }
    } else if (start < 0) {
        start += size;
    }
    if (start < 0 && config::active_profile().expansion) {
        start = 0;
    }
    if (!length) {
        length = evaluate_length();
    }
    if (*length < 0) {
        *length = negative_length(size, start, *length);
    }
    if (start < 0 || start >= size) {
        values.clear();
    } else {
        values.erase(values.begin(), values.begin() + start);
        if (*length < static_cast<long long>(values.size())) {
            values.resize(static_cast<size_t>(*length));
        }
    }
}
