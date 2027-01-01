/*
  test_command.cpp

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

#include "test_command.h"
#include "double_bracket_command.h"
#include "error_out.h"
#include "shell_dialect.h"
#include "test_expression_utils.h"

#include <unistd.h>

#include <algorithm>
#include <charconv>
#include <climits>
#include <cstddef>
#include <cstring>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

namespace {

struct TestContext {
    const std::vector<std::string>& args;
    size_t pos;
    size_t end;
    const TestRules& rules;

    TestContext(const std::vector<std::string>& a, size_t begin, size_t stop,
                const TestRules& policy)
        : args(a), pos(begin), end(stop), rules(policy) {
    }

    bool has_more() const {
        return pos < end;
    }
    const std::string& current() const {
        return args[pos];
    }
    void advance() {
        if (pos < end) {
            pos++;
        }
    }
    size_t remaining() const {
        return end - pos;
    }
};

// a malformed expression or integer makes test return 2.
struct TestSyntaxError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// POSIX integers: optional blanks around an optional sign and digits, without overflow.
long long parse_required_integer(const std::string& text) {
    long long value = 0;
    if (!text.empty() && text[0] >= '0' && text[0] <= '9') {
        const char* data = text.data();
        const char* stop = data + text.size();
        const auto parsed = std::from_chars(data, stop, value);
        if (parsed.ec == std::errc() && parsed.ptr == stop) {
            return value;
        }
    }

    size_t begin = text.find_first_not_of(" \t\n\v\f\r");
    const size_t end = text.find_last_not_of(" \t\n\v\f\r");
    if (config::dialect_policy().builtin.strict_test_operands) {
        if (begin == std::string::npos || text.substr(begin) == "+" || text.substr(begin) == "-") {
            return 0;
        }
        if (end + 1 != text.size()) {
            throw TestSyntaxError(text + ": integer expression expected");
        }
    } else if (begin == std::string::npos) {
        throw TestSyntaxError(text + ": integer expression expected");
    }
    const bool negative = text[begin] == '-';
    size_t digits_begin = begin;
    if (negative || text[begin] == '+') {
        ++digits_begin;
    }
    const char* parse_start = text.data() + (negative ? begin : digits_begin);
    const char* parse_end = text.data() + end + 1;
    const bool valid = digits_begin <= end &&
                       std::all_of(text.begin() + static_cast<std::ptrdiff_t>(digits_begin),
                                   text.begin() + static_cast<std::ptrdiff_t>(end) + 1,
                                   [](char c) { return c >= '0' && c <= '9'; }) &&
                       std::from_chars(parse_start, parse_end, value).ec == std::errc();
    if (!valid) {
        throw TestSyntaxError(text + ": integer expression expected");
    }
    return value;
}

bool evaluate_expression(TestContext& ctx);
bool evaluate_or(TestContext& ctx);
bool evaluate_and(TestContext& ctx);
bool evaluate_term(TestContext& ctx);
bool evaluate_unary(TestContext& ctx);
bool evaluate_binary(TestContext& ctx);

bool evaluate_unary_op(const std::string& op, const std::string& arg) {
    if (op == "-t") {
        if (config::dialect_policy().builtin.strict_test_operands) {
            return test_expression_utils::evaluate_unary_operator(op, arg);
        }
        const long long fd = parse_required_integer(arg);
        if (fd < 0 || fd > INT_MAX) {
            return false;
        }
        return isatty(static_cast<int>(fd)) != 0;
    }
    if (!config::is_posix_mode()) {
        return evaluate_unary_condition(op, arg);
    }
    return test_expression_utils::evaluate_unary_operator(op, arg);
}

bool evaluate_unary(TestContext& ctx) {
    if (!ctx.has_more()) {
        return false;
    }

    const std::string& op = ctx.current();
    ctx.advance();

    if (!ctx.has_more()) {
        return false;
    }

    const std::string& arg = ctx.current();
    ctx.advance();

    return evaluate_unary_op(op, arg);
}

bool evaluate_binary_op(const std::string& left, const std::string& op, const std::string& right,
                        const TestRules& rules) {
    if (op == "==") {
        if (config::is_posix_mode()) {
            throw TestSyntaxError("'==' is disabled in POSIX mode; use '='");
        }
        return left == right;
    }
    if (op == "=") {
        return left == right;
    }
    if (op == "!=") {
        return left != right;
    }
    if (op == "<" || op == ">") {
        // POSIX requires the collation order of the locale. Outside POSIX mode, Bash uses
        // the byte order.
        const int order = config::is_posix_mode() ? std::strcoll(left.c_str(), right.c_str())
                                                  : left.compare(right);
        return op == "<" ? order < 0 : order > 0;
    }

    if (op.size() == 3 && op[0] == '-') {
        if (op == "-eq" || op == "-ne" || op == "-lt" || op == "-le" || op == "-gt" ||
            op == "-ge") {
            const long long lhs = parse_required_integer(left);
            const long long rhs = parse_required_integer(right);
            return test_expression_utils::evaluate_numeric_comparison(lhs, op, rhs);
        }
        if (auto file_result = test_expression_utils::evaluate_file_comparison(
                left, op, right, rules.require_both_files)) {
            return *file_result;
        }
    }

    return false;
}

bool evaluate_binary(TestContext& ctx) {
    if (ctx.remaining() < 3) {
        return false;
    }

    const std::string& left = ctx.current();
    ctx.advance();
    const std::string& op = ctx.current();
    ctx.advance();
    const std::string& right = ctx.current();
    ctx.advance();

    return evaluate_binary_op(left, op, right, ctx.rules);
}

bool is_unary_op(const std::string& s, const TestRules& rules) {
    if (s.size() == 2 && s[0] == '-' && rules.excluded_unary.find(s[1]) != std::string_view::npos) {
        return false;
    }
    if (config::dialect_policy().builtin.strict_test_operands &&
        (s == "-a" || s == "-o" || s == "-R")) {
        return false;
    }
    if (!config::is_posix_mode() && (s == "-v" || s == "-o" || s == "-R")) {
        return true;
    }
    return test_expression_utils::is_unary_operator(s);
}

bool evaluate_term(TestContext& ctx) {
    if (!ctx.has_more()) {
        return false;
    }

    bool negated = false;
    while (ctx.has_more() && ctx.current() == "!") {
        negated = !negated;
        ctx.advance();
    }

    if (!ctx.has_more()) {
        return !ctx.rules.by_argument_count && negated;
    }

    bool result;

    if (!ctx.rules.by_argument_count && ctx.remaining() == 1) {
        result = !ctx.current().empty();
        ctx.advance();
    } else if (ctx.current() == "(") {
        ctx.advance();
        const bool empty = !ctx.rules.by_argument_count && ctx.has_more() && ctx.current() == ")";
        result = !empty && evaluate_expression(ctx);
        if (!ctx.has_more() || ctx.current() != ")") {
            throw TestSyntaxError("missing ')'");
        }
        ctx.advance();
    }

    else if (ctx.remaining() >= 3 && is_test_binary_operator(ctx.args[ctx.pos + 1])) {
        result = evaluate_binary(ctx);
    }

    else if (!ctx.rules.by_argument_count && ctx.remaining() == 2 &&
             is_test_binary_operator(ctx.args[ctx.pos + 1]) &&
             !is_unary_op(ctx.current(), ctx.rules)) {
        throw TestSyntaxError(ctx.args[ctx.pos + 1] + ": argument expected");
    }

    else if (is_unary_op(ctx.current(), ctx.rules) &&
             (ctx.remaining() > 1 || !config::dialect_policy().builtin.strict_test_operands)) {
        result = evaluate_unary(ctx);
    }

    else {
        result = !ctx.current().empty();
        ctx.advance();
    }

    return negated ? !result : result;
}

bool evaluate_and(TestContext& ctx) {
    bool result = evaluate_term(ctx);

    while (ctx.has_more() && ctx.current() == "-a") {
        ctx.advance();
        // parse the right side even when the left decides the result.
        const bool right = evaluate_term(ctx);
        result = result && right;
    }

    return result;
}

bool evaluate_or(TestContext& ctx) {
    bool result = evaluate_and(ctx);

    while (ctx.has_more() && ctx.current() == "-o") {
        ctx.advance();
        const bool right = evaluate_and(ctx);
        result = result || right;
    }

    return result;
}

bool evaluate_expression(TestContext& ctx) {
    return evaluate_or(ctx);
}

// POSIX fixes the meaning of test with up to four arguments by their count.
// Longer expressions use the general parser.
bool evaluate_args(const std::vector<std::string>& a, size_t begin, size_t end,
                   const TestRules& rules) {
    const size_t count = end - begin;
    const auto at = [&](size_t i) -> const std::string& { return a[begin + i]; };
    if (rules.by_argument_count || count < 2 || (count == 2 && at(0) == "!") ||
        (count == 3 && is_test_binary_operator(at(1))) ||
        ((count == 3 || count == 4) && at(0) == "(" && at(count - 1) == ")")) {
        switch (count) {
            case 0:
                return false;
            case 1:
                if (at(0) == "-t" && config::dialect_policy().builtin.strict_test_operands) {
                    return isatty(STDOUT_FILENO) != 0;
                }
                return !at(0).empty();
            case 2:
                if (at(0) == "!") {
                    return !evaluate_args(a, begin + 1, end, rules);
                }
                if (is_unary_op(at(0), rules)) {
                    return evaluate_unary_op(at(0), at(1));
                }
                throw TestSyntaxError(at(0) + ": unary operator expected");
            case 3:
                if (is_test_binary_operator(at(1))) {
                    return evaluate_binary_op(at(0), at(1), at(2), rules);
                }

                if (at(1) == "-a" || at(1) == "-o") {
                    return at(1) == "-a" ? (!at(0).empty() && !at(2).empty())
                                         : (!at(0).empty() || !at(2).empty());
                }
                if (at(0) == "!") {
                    return !evaluate_args(a, begin + 1, end, rules);
                }
                if (at(0) == "(" && at(2) == ")") {
                    return evaluate_args(a, begin + 1, begin + 2, rules);
                }
                break;
            case 4:
                if (at(0) == "!") {
                    return !evaluate_args(a, begin + 1, end, rules);
                }
                if (at(0) == "(" && at(3) == ")") {
                    return evaluate_args(a, begin + 1, begin + 3, rules);
                }
                break;
            default:
                break;
        }
    }
    TestContext ctx(a, begin, end, rules);
    const bool result = evaluate_expression(ctx);
    if (ctx.has_more()) {
        if (!rules.by_argument_count && ctx.pos > begin) {
            const auto& previous = a[ctx.pos - 1];
            throw TestSyntaxError(previous.empty() ? "unexpected operator"
                                                   : previous + ": unexpected operator");
        }
        throw TestSyntaxError(ctx.current() + ": unexpected token");
    }
    return result;
}

}  // namespace

bool is_test_binary_operator(const std::string& s) {
    if (s.size() == 1) {
        return s[0] == '=' || s[0] == '<' || s[0] == '>';
    }
    if (s.size() == 2) {
        return (!config::is_posix_mode() && s == "==") || s == "!=";
    }
    if (s.size() == 3 && s[0] == '-') {
        return s == "-eq" || s == "-ne" || s == "-lt" || s == "-le" || s == "-gt" || s == "-ge" ||
               s == "-ef" || s == "-nt" || s == "-ot";
    }
    return false;
}

// test and [ take no options, so test --help is a one-argument test, as POSIX says.
int test_command(const std::vector<std::string>& args, const TestRules& rules) {
    const std::string& command_name = args.empty() ? "test" : args[0];
    if (!args.empty() && args[0] == "[" && (args.size() == 1 || args.back() != "]")) {
        print_error({ErrorType::UNKNOWN_ERROR, command_name, "missing closing ']'", {}});
        return 2;
    }

    const size_t begin = args.empty() ? 0 : 1;
    const size_t end = (!args.empty() && args[0] == "[") ? args.size() - 1 : args.size();

    if (rules.by_argument_count && config::is_posix_mode() && end - begin == 3 &&
        args[begin + 1] == "==") {
        print_error({ErrorType::UNKNOWN_ERROR,
                     command_name,
                     "'==' is disabled in POSIX mode; use '='",
                     {}});
        return 2;
    }

    try {
        const size_t prefix = rules.negation_prefix && begin < end
                                  ? rules.negation_prefix(&args[begin], end - begin)
                                  : 0;
        const bool result = evaluate_args(args, begin + std::min(prefix, end - begin), end, rules);
        return prefix == 0 ? !result : result;
    } catch (const TestSyntaxError& error) {
        print_error({ErrorType::UNKNOWN_ERROR, command_name, error.what(), {}});
        return 2;
    }
}
